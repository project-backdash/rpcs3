#include "Emu/PBD/core/util/pbd_file_host.h"
#include "Emu/PBD/core/util/pbd_numbered_files.h"
#include <array>
#include <chrono>
#include <ctime>
#include <optional>
#include <system_error>
#include <thread>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>
#include <io.h>
#else
#include <unistd.h>
#endif
namespace pbd::file_host
{
	namespace
	{
		// What a publication does with files already there: another writer's temporary file and an existing destination stop it,
		// or both give way.
		enum class existing_files
		{
			kept,
			replaced
		};
		enum class publication_step
		{
			open,
			write,
			publish
		};
		struct publication
		{
			std::optional<publication_step> failed; // Nothing once the destination holds the text.
			bool denied = false;                    // Another program held a file; a moment later it may not.
			bool collision = false;                 // The destination was there already.
		};

		// Writes `text` to `temporary` and gives it the name `destination`, so a reader sees a whole file or none. When it fails,
		// the temporary file it made is removed again.
		publication write_and_publish(const std::filesystem::path& destination, const std::filesystem::path& temporary,
			std::string_view text, existing_files existing, kept_through through)
		{
			const bool replaces = existing == existing_files::replaced;
			// A storage flush must not block a fighting thread or playback, so only what the player saved waits for the disk.
			const bool flushes = through == kept_through::power_loss;
#ifdef _WIN32
			const auto failure = [](publication_step step, DWORD error) -> publication
			{
				return {step, error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION || error == ERROR_ACCESS_DENIED,
					step == publication_step::publish && (error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS)};
			};
			const HANDLE file =
				CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, replaces ? CREATE_ALWAYS : CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
			if (file == INVALID_HANDLE_VALUE)
				return failure(publication_step::open, GetLastError());
			DWORD written = 0;
			const bool wrote = WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) != 0 &&
			                   written == text.size() && (!flushes || FlushFileBuffers(file) != 0);
			const DWORD write_error = wrote ? ERROR_SUCCESS : GetLastError();
			const bool closed = CloseHandle(file) != 0;
			if (!wrote || !closed)
			{
				const DWORD error = !wrote ? write_error : GetLastError();
				DeleteFileW(temporary.c_str());
				return failure(publication_step::write, error);
			}
			const DWORD move = (replaces ? MOVEFILE_REPLACE_EXISTING : 0) | (flushes ? MOVEFILE_WRITE_THROUGH : 0);
			if (!MoveFileExW(temporary.c_str(), destination.c_str(), move))
			{
				const DWORD error = GetLastError();
				DeleteFileW(temporary.c_str());
				return failure(publication_step::publish, error);
			}
			return {};
#else
			auto* file = std::fopen(temporary.c_str(), replaces ? "wb" : "wbx");
			if (!file)
				return {publication_step::open};
			const bool wrote = std::fwrite(text.data(), 1, text.size(), file) == text.size() &&
			                   (!flushes || (std::fflush(file) == 0 && ::fsync(fileno(file)) == 0));
			if (std::fclose(file) != 0 || !wrote)
			{
				::unlink(temporary.c_str());
				return {publication_step::write};
			}
			std::error_code error;
			if (replaces)
				std::filesystem::rename(temporary, destination, error);
			else
				// A hard-link publication is atomic and refuses an existing destination on hosts whose rename would replace it.
				std::filesystem::create_hard_link(temporary, destination, error);
			if (error || !replaces)
				::unlink(temporary.c_str());
			if (error)
				return {publication_step::publish, false, error == std::errc::file_exists};
			return {};
#endif
		}
	} // namespace

	serial_publication publish_serial(const std::filesystem::path& destination, std::string_view text)
	{
		// The launcher consumes the final name immediately, even if the file is empty.
		auto temporary = destination;
		temporary += ".tmp";
		const auto result = write_and_publish(destination, temporary, text, existing_files::kept, kept_through::process_end);
		if (!result.failed)
			return serial_publication::published;
		return result.collision || *result.failed == publication_step::open ? serial_publication::next_serial : serial_publication::failed;
	}

	std::string utc_now()
	{
		const auto now = std::chrono::system_clock::now();
		const auto seconds = std::chrono::time_point_cast<std::chrono::seconds>(now);
		const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(now - seconds).count();
		const auto clock = std::chrono::system_clock::to_time_t(seconds);
		std::tm utc{};
#ifdef _WIN32
		const bool known = gmtime_s(&utc, &clock) == 0;
#else
		const bool known = gmtime_r(&clock, &utc) != nullptr;
#endif
		char date[32]{};
		char fraction[8]{};
		if (!known || !std::strftime(date, sizeof(date), "%Y-%m-%dT%H:%M:%S", &utc))
			return {};
		std::snprintf(fraction, sizeof(fraction), ".%03lldZ", static_cast<long long>(millis));
		return std::string(date) + fraction;
	}

	bool publish_replacing(const std::filesystem::path& destination, const std::filesystem::path& temporary, std::string_view text,
		kept_through through)
	{
		return !write_and_publish(destination, temporary, text, existing_files::replaced, through).failed;
	}

	numbered_files::publication_result publish_once(const std::filesystem::path& destination, const std::filesystem::path& temporary, const std::string& text)
	{
		using namespace pbd::numbered_files;
		return retry_publication([&]() -> publication_result
			{
				// No replacement: an existing published serial is never overwritten.
				const auto result = write_and_publish(destination, temporary, text, existing_files::kept, kept_through::process_end);
				if (!result.failed)
					return {true, false, nullptr};
				const char* reason = "event_publish_failed";
				if (*result.failed == publication_step::open)
					reason = "event_open_failed";
				else if (*result.failed == publication_step::write)
					reason = "event_write_failed";
				return {false, result.denied, reason};
			},
			[]
			{
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			},
			[]
			{
				return std::chrono::steady_clock::now();
			});
	}

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4996) // Retain the existing exclusive CRT open mode.
#endif
	FILE* open_new(const std::filesystem::path& path)
	{
#ifdef _WIN32
		return _wfopen(path.c_str(), L"wbx");
#else
		return std::fopen(path.c_str(), "wbx");
#endif
	}
#ifdef _MSC_VER
#pragma warning(pop)
#endif
	bool sync(FILE* file)
	{
#ifdef _WIN32
		return _commit(_fileno(file)) == 0;
#else
		return fsync(fileno(file)) == 0;
#endif
	}
	std::filesystem::path executable_path()
	{
#ifdef _WIN32
		std::array<wchar_t, 32768> path{};
		const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
		if (!length || length >= path.size())
			return {};
		return std::filesystem::path(path.data());
#elif defined(__linux__)
		std::array<char, 32768> path{};
		const auto length = ::readlink("/proc/self/exe", path.data(), path.size());
		return length > 0 && static_cast<std::size_t>(length) < path.size() ?
		           std::filesystem::path(std::string(path.data(), static_cast<std::size_t>(length))) :
		           std::filesystem::path{};
#else
		return {};
#endif
	}
} // namespace pbd::file_host
