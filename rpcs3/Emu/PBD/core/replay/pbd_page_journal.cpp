#include "Emu/PBD/core/replay/pbd_page_journal.h"

namespace pbd::replay_checkpoint
{
	void page_journal::build_index()
	{
		if (present)
			return;
		present = std::make_unique<page_set>();
		for (const auto page : pages)
			(*present)[page / page_size] = true;
	}

	void page_journal::prepare()
	{
		pages.reserve(write_limit);
		bytes.reserve(write_limit * page_size);
		build_index();
	}

	void page_journal::clear() noexcept
	{
		pages.clear();
		bytes.clear();
		if (present)
			present->reset();
		overflow = false;
	}

	void page_journal::seal() noexcept
	{
		present.reset();
		if (bytes.empty())
			std::vector<std::uint8_t>{}.swap(bytes);
	}

	void page_journal::fold(const page_journal& newer)
	{
		if (overflow || newer.overflow || bytes.size() != pages.size() * page_size ||
			newer.bytes.size() != newer.pages.size() * page_size)
		{
			overflow = true;
			return;
		}
		build_index();
		for (std::size_t i = 0; i < newer.pages.size(); ++i)
		{
			const auto page = newer.pages[i];
			if ((*present)[page / page_size])
				continue;
			const auto* data = newer.bytes.data() + i * page_size;
			bytes.insert(bytes.end(), data, data + page_size);
			try
			{
				pages.push_back(page);
			}
			catch (...)
			{
				bytes.resize(bytes.size() - page_size);
				throw;
			}
			(*present)[page / page_size] = true;
		}
		seal();
		bytes.shrink_to_fit();
	}
} // namespace pbd::replay_checkpoint
