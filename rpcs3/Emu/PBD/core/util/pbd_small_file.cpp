#include "Emu/PBD/core/util/pbd_small_file.h"

#include <fstream>
#include <system_error>
#include <utility>

namespace pbd::small_file
{
	contents read(const std::filesystem::path& file, std::size_t limit)
	{
		std::error_code ec;
		const auto size = std::filesystem::file_size(file, ec);
		if (ec)
			return {{}, ec == std::errc::no_such_file_or_directory ? "unavailable" : "read_failed"};
		if (size > limit)
			return {{}, "file_too_large"};
		std::ifstream stream(file, std::ios::binary);
		std::string text(static_cast<std::size_t>(size), '\0');
		if (!stream || (size && !stream.read(text.data(), static_cast<std::streamsize>(size))))
			return {{}, "read_failed"};
		return {std::move(text)};
	}
} // namespace pbd::small_file
