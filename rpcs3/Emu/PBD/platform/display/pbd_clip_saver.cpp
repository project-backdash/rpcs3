#include "Emu/PBD/platform/display/pbd_clip_saver.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"

#include <utility>

namespace pbd::clips
{
	namespace
	{
		constexpr const char* save_error = "Couldn't save the clip. Check the Clips folder.";
	} // namespace

	clip_saver::clip_saver(std::function<std::unique_ptr<mp4>(const job&)> open, std::function<void()> saved)
		: m_open(std::move(open)), m_saved(std::move(saved)), m_thread([this]
																  {
																	  run();
																  })
	{
	}
	clip_saver::~clip_saver()
	{
		finish();
	}
	clip_saver::result clip_saver::write(const job& clip) const
	{
		try
		{
			const auto file = m_open(clip);
			bool all_packets = true;
			std::string failure;
			try
			{
				for (const auto& packet : clip.packets)
					file->append(packet);
			}
			catch (...)
			{
				// A failed packet can follow many complete pictures. Close and keep what reached the disk.
				all_packets = false;
				failure = pbd::current_exception_text();
			}
			const auto written = file->finish(all_packets);
			if (written.complete)
				return {env::to_utf8(written.path), {}, {}};
			return {{}, written.path.empty() ? save_error : "Couldn't finish the clip. The unfinished file is in the Clips folder.", std::move(failure)};
		}
		catch (...)
		{
			return {{}, save_error, pbd::current_exception_text()};
		}
	}
	void clip_saver::run()
	{
		while (true)
		{
			job clip;
			{
				std::unique_lock lock(m_mutex);
				m_wake.wait(lock, [&]
					{
						return m_stopping || !m_jobs.empty();
					});
				if (m_jobs.empty())
					return;
				clip = std::move(m_jobs.front());
				m_jobs.pop_front();
			}
			// Losing a completion notice must not strand the remaining jobs.
			pbd::try_optional([&]
				{
					auto finished = write(clip);
					{
						std::lock_guard lock(m_mutex);
						m_results.push_back(std::move(finished));
					}
					m_saved();
				});
		}
	}
	bool clip_saver::add(job clip)
	{
		std::lock_guard lock(m_mutex);
		if (m_stopping || m_jobs.size() >= 2)
			return false;
		m_jobs.push_back(std::move(clip));
		m_wake.notify_one();
		return true;
	}
	std::optional<clip_saver::result> clip_saver::take()
	{
		std::lock_guard lock(m_mutex);
		if (m_results.empty())
			return std::nullopt;
		auto next = std::move(m_results.front());
		m_results.pop_front();
		return next;
	}
	void clip_saver::finish()
	{
		if (!m_thread.joinable())
			return;
		{
			std::lock_guard lock(m_mutex);
			m_stopping = true;
		}
		m_wake.notify_one();
		m_thread.join();
	}
} // namespace pbd::clips
