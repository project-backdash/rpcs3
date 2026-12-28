#pragma once
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
namespace pbd::numbered_files
{
	struct publication_result;
}
namespace pbd::file_host
{
	enum class serial_publication
	{
		published,
		next_serial,
		failed
	};
	// What a file that was written must outlast.
	enum class kept_through
	{
		process_end, // A message for the launcher: another program reads it at once, and the disk may take it later.
		power_loss   // What the player saved: its bytes are on the disk before it takes the old file's place.
	};
	serial_publication publish_serial(const std::filesystem::path& destination, std::string_view text);
	// The time now in UTC, with milliseconds: "2026-10-01T00:00:00.000Z". Empty when the clock cannot be read.
	std::string utc_now();
	// Both write `text` to `temporary` first, so a reader sees a whole file or none, and leave no temporary file behind. The
	// first replaces an existing destination; the second refuses one, and tries again for a moment while another program holds
	// a file.
	bool publish_replacing(const std::filesystem::path& destination, const std::filesystem::path& temporary, std::string_view text,
		kept_through through);
	numbered_files::publication_result publish_once(const std::filesystem::path& destination, const std::filesystem::path& temporary, const std::string& text);
	FILE* open_new(const std::filesystem::path& path);
	bool sync(FILE* file);
	std::filesystem::path executable_path();
} // namespace pbd::file_host
