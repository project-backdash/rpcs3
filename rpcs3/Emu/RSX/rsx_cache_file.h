#pragma once

#include "Utilities/File.h"

namespace rsx::cache_file
{
	inline bool read(const fs::file& file, void* bytes, u64 size)
	{
		return size && file.read_checked(bytes, size) == size;
	}

	inline u32 program_size(const std::string& path)
	{
		fs::stat_t info{};
		if (!fs::get_stat(path, info) || info.size % 16 || info.size > u32{umax})
			return 0;
		return static_cast<u32>(info.size);
	}

	// Publish only complete entries. A cache miss is cheaper than a synchronous disk flush during play.
	inline bool publish(fs::file& file, const std::string& temporary, const std::string& target, const void* bytes, u64 size)
	{
		const bool complete = file.write_checked(bytes, size) == size;
		if (file.close_checked() && complete && fs::rename(temporary, target, true))
			return true;
		fs::remove_file(temporary);
		return false;
	}

	inline bool store(const std::string& path, const void* bytes, u64 size)
	{
		const auto temporary = fs::generate_neighboring_path(path, 0);
		fs::file file(temporary, fs::create + fs::write + fs::excl);
		return file && publish(file, temporary, path, bytes, size);
	}
}
