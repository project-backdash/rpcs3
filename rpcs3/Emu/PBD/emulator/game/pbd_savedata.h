#pragma once

#include "Utilities/File.h"

#include "Emu/PBD/core/util/pbd_env.h"

#include <fstream>
#include <span>
#include <string>

namespace pbd::savedata
{
	// A partial walk must never become the source for a replacement save.
	template <typename Accept, typename Keep>
	bool preload(const std::string& path, const fs::dir& entries, Accept accept, Keep keep)
	{
		for (auto& entry : entries)
		{
			if (entry.is_directory || !accept(entry.name))
				continue;

			std::ifstream in(env::from_utf8(path + entry.name), std::ios::binary);
			if (!in)
				return false;
			std::vector<unsigned char> bytes(entry.size);
			if ((!bytes.empty() && !in.read(reinterpret_cast<char*>(bytes.data()), bytes.size())) ||
				in.peek() != std::char_traits<char>::eof() || in.bad())
				return false;

			keep(entry, std::move(bytes));
		}
		return !entries.incomplete();
	}

	template <typename File>
	bool write(File& file, std::span<const unsigned char> bytes)
	{
		return file && file.write_checked(bytes.data(), bytes.size()) == bytes.size() && file.sync_checked() && file.close_checked();
	}

	template <typename Entries, typename Remove>
	bool remove_selected(Entries& entries, int selected, Remove remove)
	{
		if (selected < 0 || static_cast<usz>(selected) >= entries.size() || !remove(entries[selected]))
			return false;
		entries.erase(entries.begin() + selected);
		return true;
	}

	// Only a confirmed live slot makes the backup disposable. A failed stat is not absence.
	template <typename IsDirectory>
	bool recover(const std::string& live, const std::string& work, IsDirectory directory)
	{
		if (directory(work))
			return fs::rename(work, live, false);
		return fs::g_tls_error == fs::error::noent && directory(live);
	}

	// A new empty directory would block startup recovery after both the switch and the restore failed. A directory that
	// cannot be looked up may be there.
	template <typename IsDirectory>
	bool create_slot(const std::string& live, const std::string& work, const std::string& backup, IsDirectory directory)
	{
		const auto may_exist = [&](const std::string& path)
		{
			return directory(path) || fs::g_tls_error != fs::error::noent;
		};
		if (may_exist(backup) && may_exist(work))
		{
			fs::g_tls_error = fs::error::exist;
			return false;
		}

		return fs::create_dir(live) || fs::g_tls_error == fs::error::exist;
	}

	enum class result
	{
		unchanged,
		failed,
		backup,
		saved,
	};

	// Startup treats a working directory beside a backup as a complete save. Never leave that pair for a partial write.
	template <typename Stage, typename Move>
	result publish(bool callbacks_ok, const std::string& live, const std::string& work, const std::string& backup, Stage stage, Move move)
	{
		if (!callbacks_ok)
			return result::unchanged;

		if (fs::is_dir(backup))
		{
			if (!fs::is_dir(live) || fs::is_dir(work) || !fs::remove_all(backup))
				return result::backup;
		}
		else if (fs::g_tls_error != fs::error::noent)
		{
			return result::failed;
		}

		if (!fs::create_dir(work) && (fs::g_tls_error != fs::error::exist || !fs::remove_all(work, false)))
			return result::failed;

		const auto discard = [&](fs::error error)
		{
			fs::remove_all(work);
			fs::g_tls_error = error;
			return result::failed;
		};

		if (!stage())
			return discard(fs::g_tls_error);

#ifndef _WIN32
		fs::sync(work);
		if (fs::g_tls_error != fs::error::ok)
			return discard(fs::g_tls_error);
#endif

		if (!move(live, backup))
			return discard(fs::g_tls_error);

		if (!move(work, live))
		{
			const auto error = fs::g_tls_error;
			if (!move(backup, live))
				return result::backup;

			return discard(error);
		}

		fs::remove_all(backup);
		return result::saved;
	}
} // namespace pbd::savedata
