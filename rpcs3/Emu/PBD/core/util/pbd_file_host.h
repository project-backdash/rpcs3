#pragma once
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
namespace pbd::numbered_files
{
	struct publication_result;
}
namespace pbd::file_host
{
	template <typename Publish>
	auto replace_file(Publish publish)
	{
		// A sharing denial can clear as the previous reader closes. Repeat only that failure, without sleeping.
		const auto result = publish();
		return result.denied ? publish() : result;
	}

	template <typename Move>
	bool move_if_link_unsupported(std::error_code& error, Move move)
	{
		if (error != std::errc::operation_not_supported && error != std::errc::operation_not_permitted && error != std::errc::function_not_supported)
			return false;
		error = move();
		return !error;
	}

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

	template <typename Publish, typename Pause, typename Now>
	auto replace_file(Publish publish, kept_through through, Pause pause, Now now)
	{
		// Only the background save writer can wait. Count the writes and flushes against the same budget.
		if (through != kept_through::power_loss)
			return replace_file(publish);
		using namespace std::chrono_literals;
		const auto deadline = now() + 50ms;
		auto result = publish();
		while (result.denied)
		{
			const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now());
			if (left <= 0ms)
				break;
			pause(left < 10ms ? left : 10ms);
			if (now() > deadline)
				break;
			result = publish();
		}
		return result;
	}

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
