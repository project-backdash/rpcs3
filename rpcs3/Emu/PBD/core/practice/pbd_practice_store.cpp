#include "Emu/PBD/core/practice/pbd_practice_store.h"
#include "Emu/PBD/core/util/pbd_file_host.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"

#include <fstream>

namespace pbd::practice_store
{
	std::filesystem::path profile_path(const std::filesystem::path& root)
	{
		return root / "profile.json";
	}

	std::filesystem::path recordings_path(const std::filesystem::path& root, u32 character)
	{
		return root / "recordings" / std::to_string(character) / "autosave.json";
	}

	bool set_aside(const std::filesystem::path& file)
	{
		const auto ms = pbd::unix_ms();
		std::error_code ec;
		for (u32 attempt = 0; attempt < 100; ++attempt)
		{
			auto aside = file.parent_path() / file.stem();
			aside += ".unreadable-" + std::to_string(ms) + (attempt ? "-" + std::to_string(attempt) : std::string());
			aside += file.extension();
			if (std::filesystem::exists(aside, ec))
				continue;
			std::filesystem::rename(file, aside, ec);
			return !ec;
		}
		return false;
	}

	static bool replace_text(const std::filesystem::path& file, const std::string& text, pbd::file_host::kept_through through)
	{
		std::error_code ec;
		std::filesystem::create_directories(file.parent_path(), ec);
		auto temporary = file;
		temporary += ".tmp";
		return pbd::file_host::publish_replacing(file, temporary, text, through);
	}

	bool commit_text(const std::filesystem::path& file, const std::string& text)
	{
		return replace_text(file, text, pbd::file_host::kept_through::process_end);
	}

	bool commit_fault(const std::filesystem::path& channel, std::string_view reason) noexcept
	{
		if (!channel.is_absolute() || reason.empty())
			return false;
		try
		{
			return commit_text(channel / "practice-ended.json",
				json::object_writer{}.string("schema", "pbd-practice-ended-1").string("reason", reason).line());
		}
		catch (...)
		{
			return false;
		}
	}

	bool save_text(const std::filesystem::path& file, const std::string& text)
	{
		return replace_text(file, text, pbd::file_host::kept_through::power_loss);
	}

	loaded<profile> load_profile(const std::filesystem::path& root, const aside_function& aside)
	{
		return load_file<profile>(profile_path(root), parse_profile, profile{}, aside);
	}

	loaded<recordings> load_recordings(const std::filesystem::path& root, u32 character, const aside_function& aside)
	{
		return load_file<recordings>(recordings_path(root, character), [character](std::string_view text)
			{
				return parse_recordings(text, character);
			},
			empty_recordings(character), aside);
	}

	library load_library(const std::filesystem::path& root, const aside_function& aside)
	{
		library out;
		// Every dummy's own path is read: a listing that fails or stops halfway would pass saved recordings off as absent.
		for (u32 character = 0; character < character_count; ++character)
		{
			auto loaded = load_recordings(root, character, aside);
			if (loaded.state == load_state::loaded)
				out.dummies[character] = std::move(loaded.value);
			else if (loaded.state != load_state::absent)
				out.refused.push_back({recordings_path(root, character), "recordings/" + std::to_string(character) + "/autosave.json",
					loaded.error, loaded.state == load_state::set_aside});
		}
		return out;
	}

	writer::writer(commit_function commit)
		: m_commit(std::move(commit)), m_thread([this]
										   {
											   run();
										   })
	{
	}

	writer::~writer()
	{
		{
			std::lock_guard lock(m_mutex);
			m_stopping = true;
		}
		m_wake.notify_all();
		m_thread.join();
	}

	void writer::keep(std::filesystem::path file)
	{
		std::lock_guard lock(m_mutex);
		m_kept.insert(std::move(file));
	}

	std::future<bool> writer::submit(std::filesystem::path file, std::function<std::string()> text, commit_function commit)
	{
		auto done = std::make_shared<std::promise<bool>>();
		auto result = done->get_future();
		{
			std::lock_guard lock(m_mutex);
			if (m_kept.contains(file))
			{
				done->set_value(false);
				return result;
			}
			if (const auto old = m_pending.find(file); old != m_pending.end())
				old->second.done->set_value(false);
			m_pending[std::move(file)] = {std::move(text), std::move(done), std::move(commit)};
		}
		m_wake.notify_all();
		return result;
	}

	void writer::wait_idle()
	{
		std::unique_lock lock(m_mutex);
		m_idle.wait(lock, [this]
			{
				return m_pending.empty() && !m_busy;
			});
	}

	void writer::run()
	{
		std::unique_lock lock(m_mutex);
		for (;;)
		{
			m_wake.wait(lock, [this]
				{
					return m_stopping || !m_pending.empty();
				});
			if (m_pending.empty())
				return;
			auto next = m_pending.extract(m_pending.begin());
			m_busy = true;
			lock.unlock();
			const bool ok = write_one(next.key(), next.mapped());
			next.mapped().done->set_value(ok);
			lock.lock();
			m_busy = false;
			m_idle.notify_all();
		}
	}

	bool writer::write_one(const std::filesystem::path& file, const pending_write& write) const
	{
		try
		{
			return (write.commit ? write.commit : m_commit)(file, write.text());
		}
		catch (...)
		{
			return false;
		}
	}
} // namespace pbd::practice_store
