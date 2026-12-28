#include "Emu/PBD/core/replay/pbd_replay_checkpoint.h"

#include <zstd.h>

#include <new>
#include <utility>

namespace pbd::replay_checkpoint
{
	void block::compress() noexcept
	{
		raw_size = bytes.size();
		if (bytes.empty())
			return;
		try
		{
			std::vector<std::uint8_t> compressed(ZSTD_compressBound(bytes.size()));
			const auto size = ZSTD_compress(compressed.data(), compressed.size(), bytes.data(), bytes.size(), 1);
			if (ZSTD_isError(size) || size >= bytes.size())
				return;
			compressed.resize(size);
			compressed.shrink_to_fit();
			bytes = std::move(compressed);
			packed = true;
		}
		catch (const std::bad_alloc&)
		{
			// Compression is optional; retain the original bytes when allocating the packed form fails.
		}
	}

	bool block::expand(std::vector<std::uint8_t>& out) const noexcept
	{
		try
		{
			if (!packed)
			{
				out = bytes;
				return true;
			}
			out.resize(raw_size);
			const auto size = ZSTD_decompress(out.data(), out.size(), bytes.data(), bytes.size());
			return !ZSTD_isError(size) && size == raw_size;
		}
		catch (const std::bad_alloc&)
		{
			return false;
		}
	}

	compressor::compressor() : m_worker([this]
								   {
									   run();
								   })
	{
	}

	compressor::~compressor()
	{
		{
			std::lock_guard lock(m_mutex);
			m_stopping = true;
		}
		m_wake.notify_one();
		m_worker.join();
	}

	void compressor::run() noexcept
	{
		for (;;)
		{
			std::shared_ptr<image> next;
			{
				std::unique_lock lock(m_mutex);
				m_wake.wait(lock, [&]
					{
						return m_stopping || !m_queue.empty();
					});
				if (m_queue.empty())
					return;
				next = std::move(m_queue.front());
				m_queue.pop_front();
			}
			next->pages.compress();
			next->journal.compress();
			next->ready.store(true, std::memory_order_release);
			next->ready.notify_all();
			std::lock_guard lock(m_mutex);
			--m_pending;
		}
	}

	std::shared_ptr<image> compressor::submit(std::vector<std::uint8_t>& pages, std::vector<std::uint8_t>& journal) noexcept
	{
		try
		{
			std::lock_guard lock(m_mutex);
			if (m_stopping || m_pending == capacity)
				return {};
			auto next = std::make_shared<image>();
			m_queue.push_back(next);
			next->pages.bytes.swap(pages);
			next->journal.bytes.swap(journal);
			++m_pending;
			m_wake.notify_one();
			return next;
		}
		catch (...)
		{
			return {};
		}
	}
} // namespace pbd::replay_checkpoint
