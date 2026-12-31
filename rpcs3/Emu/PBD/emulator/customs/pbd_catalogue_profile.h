#pragma once

#include "Emu/PBD/core/util/pbd_env.h"
#include "Utilities/File.h"

#include <filesystem>

namespace pbd::custom_catalogue
{
	// Only the launcher-owned profile location can be repaired. Generate and verify the
	// complete list before creating anything, then publish it in a single rename.
	template <typename Generate>
	bool repair_profile(const std::filesystem::path& path, Generate generate)
	{
		namespace files = std::filesystem;
		const auto directory = path.parent_path();
		const auto profile = directory.parent_path();
		if (!path.is_absolute() || path.filename() != "catalogue.bin" || directory.filename() != "custom-catalogue")
			return false;
		std::error_code ec;
		// The way to the profile may lead through a link of the player's system. The folder and the file may not be links.
		const auto wanted = files::canonical(profile, ec) / directory.filename();
		if (ec)
			return false;
		const auto folder = files::symlink_status(directory, ec);
		if (folder.type() != files::file_type::not_found &&
			(!files::is_directory(folder) || files::canonical(directory, ec) != wanted || ec))
			return false;
		const auto target = files::symlink_status(path, ec);
		if (target.type() != files::file_type::not_found && !files::is_regular_file(target))
			return false;
		const auto bytes = generate();
		files::create_directory(directory, ec);
		if (ec || files::canonical(directory, ec) != wanted || ec)
			return false;
		fs::pending_file out(env::to_utf8(path));
		return out.file && out.file.write_checked(bytes.data(), bytes.size()) == bytes.size() &&
		       out.commit(files::is_regular_file(target), true);
	}
} // namespace pbd::custom_catalogue
