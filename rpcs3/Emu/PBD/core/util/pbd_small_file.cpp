#include "Emu/PBD/core/util/pbd_small_file.h"

#include <cstdint>
#include <fstream>
#include <system_error>
#include <utility>

namespace pbd::small_file
{
	contents read(const std::filesystem::path& file, std::size_t limit)
	{
		std::error_code ec;
		if (!std::filesystem::is_regular_file(file, ec))
			return {{}, ec == std::errc::no_such_file_or_directory ? "unavailable" : "read_failed"};
		std::ifstream stream(file, std::ios::binary | std::ios::ate);
		return read_measured(stream, limit);
	}

	contents read_measured(std::istream& stream, std::size_t limit)
	{
		const std::streamoff size = stream.tellg();
		if (size < 0)
			return {{}, "read_failed"};
		if (static_cast<std::uintmax_t>(size) > limit)
			return {{}, "file_too_large"};
		std::string text(static_cast<std::size_t>(size), '\0');
		if (!stream.seekg(0) || (size && !stream.read(text.data(), static_cast<std::streamsize>(size))) ||
			stream.peek() != std::char_traits<char>::eof() || stream.bad())
			return {{}, "read_failed"};
		return {std::move(text)};
	}
} // namespace pbd::small_file
