#pragma once

#include "Emu/PBD/core/practice/pbd_practice_store_codec.h"

#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace pbd::practice_store
{
	std::filesystem::path profile_path(const std::filesystem::path& root);
	std::filesystem::path recordings_path(const std::filesystem::path& root, u32 character);

	// Renames an unreadable file to <name>.unreadable-<ms>[-<n>].json beside it, so a fresh start never overwrites it.
	bool set_aside(const std::filesystem::path& file);
	using aside_function = std::function<bool(const std::filesystem::path&)>;

	// Both write the whole text beside the destination and rename it over, so a reader never sees half a file. commit_text is
	// for a message to the launcher; save_text is for what the player saved, and waits for the disk.
	bool commit_text(const std::filesystem::path& file, const std::string& text);
	bool save_text(const std::filesystem::path& file, const std::string& text);
	// A fault after Practice opened. The launcher needs the reason before the process can exit.
	bool commit_fault(const std::filesystem::path& channel, std::string_view reason) noexcept;

	enum class load_state
	{
		absent,
		loaded,
		set_aside,
		// Neither read nor moved aside, so the file is still at its path and must not be written over.
		left_in_place
	};
	template <typename T>
	struct loaded
	{
		load_state state = load_state::absent;
		T value{};
		std::string error;
	};

	// A missing file is a fresh start. Set aside invalid contents, but keep an inaccessible file safe from autosave.
	template <typename T, typename Parse, typename Read = decltype(&json::read_text)>
	loaded<T> load_file(const std::filesystem::path& file, Parse parse, T fresh, const aside_function& aside = set_aside, Read read = json::read_text)
	{
		std::error_code ec;
		if (!std::filesystem::exists(file, ec) && !ec)
			return {load_state::absent, std::move(fresh), {}};
		auto text = read(file, json::max_file_bytes);
		// A sharing denial says nothing about the contents, and it lasts longer than a second read at once. Wait at most 50 ms.
		for (int attempt = 0; !text.value && text.error == "read_failed" && attempt < 5; ++attempt)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
			text = read(file, json::max_file_bytes);
		}
		if (!text.value && text.error != "file_too_large")
			return {load_state::left_in_place, std::move(fresh), text.error};
		auto parsed = text.value ? parse(*text.value) : pbd::json::result<T>{{}, text.error};
		if (parsed.value)
			return {load_state::loaded, std::move(*parsed.value), {}};
		return {aside(file) ? load_state::set_aside : load_state::left_in_place, std::move(fresh), parsed.error};
	}
	loaded<profile> load_profile(const std::filesystem::path& root, const aside_function& aside = set_aside);
	loaded<recordings> load_recordings(const std::filesystem::path& root, u32 character, const aside_function& aside = set_aside);

	// A file that could not be read: its name below the store for the log, and whether it could be moved aside.
	struct refused_file
	{
		std::filesystem::path file;
		std::string name, error;
		bool set_aside = false;
	};

	// Every dummy's saved slots, read once when Practice starts, so a new dummy's slots are ready at its first fight without a
	// read on the emulation thread.
	struct library
	{
		std::map<u32, recordings> dummies;
		std::vector<refused_file> refused;
	};
	library load_library(const std::filesystem::path& root, const aside_function& aside = set_aside);

	// One background thread writes the store's files, so the emulation thread never waits on the disk. A file submitted again
	// before it was written keeps only its latest text; the text is made on this thread from a copy the caller hands over.
	class writer
	{
	public:
		using commit_function = std::function<bool(const std::filesystem::path&, const std::string&)>;

		explicit writer(commit_function commit = save_text);
		writer(const writer&) = delete;
		writer& operator=(const writer&) = delete;
		// Whatever is still pending is written before the thread ends.
		~writer();
		// The file keeps what it holds: from here on every text submitted for it fails without a write.
		void keep(std::filesystem::path file);
		// A status message may use commit_text. Player saves use the durable writer by default.
		std::future<bool> submit(std::filesystem::path file, std::function<std::string()> text, commit_function commit = {});
		// Waits until everything submitted so far is written.
		void wait_idle();

	private:
		struct pending_write
		{
			std::function<std::string()> text;
			std::shared_ptr<std::promise<bool>> done;
			commit_function commit;
		};
		void run();
		bool write_one(const std::filesystem::path& file, const pending_write& write) const;

		commit_function m_commit;
		mutable std::mutex m_mutex;
		std::condition_variable m_wake, m_idle;
		std::map<std::filesystem::path, pending_write> m_pending;
		std::set<std::filesystem::path> m_kept;
		bool m_stopping = false, m_busy = false;
		std::thread m_thread;
	};
} // namespace pbd::practice_store
