#pragma once

#include <cstddef>
#include <filesystem>
#include <iosfwd>
#include <optional>
#include <string>

// A file that another program writes, read whole.
namespace pbd::small_file
{
	struct contents
	{
		std::optional<std::string> value;
		const char* error = "";
	};

	// The bytes of `file`, or why not: "unavailable" when there is none, "file_too_large" when it holds more than `limit` bytes.
	// "read_failed" may pass: Windows refuses a file while its writer still has it open.
	contents read(const std::filesystem::path& file, std::size_t limit);
	// The stream is positioned at its measured end. Reject a short read or additional bytes.
	contents read_measured(std::istream& stream, std::size_t limit);
} // namespace pbd::small_file
