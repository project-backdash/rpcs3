#include "Emu/PBD/core/util/pbd_file_host.h"
#include "Emu/PBD/core/match/pbd_set_channel_model.h"
#include <thread>
#include <cerrno>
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
	serial_publication publish_serial(const std::filesystem::path& destination, std::string_view text)
	{
		// The launcher consumes the final name immediately, even if the file is empty.
		auto temporary = destination;
		temporary += ".tmp";
#ifdef _WIN32
		const HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE)
			return serial_publication::next_serial;
		DWORD count = 0;
		const bool wrote = WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &count, nullptr) && count == text.size();
		const bool closed = CloseHandle(file) != 0;
		if (wrote && closed && MoveFileExW(temporary.c_str(), destination.c_str(), 0))
			return serial_publication::published;
		const DWORD error = GetLastError();
		DeleteFileW(temporary.c_str());
		if (wrote && closed && (error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS))
			return serial_publication::next_serial;
#else
		auto* file = std::fopen(temporary.c_str(), "wbx");
		if (!file)
			return serial_publication::next_serial;
		const bool wrote = std::fwrite(text.data(), 1, text.size(), file) == text.size();
		const bool closed = std::fclose(file) == 0;
		const bool published = wrote && closed && ::link(temporary.c_str(), destination.c_str()) == 0;
		const bool collision = wrote && closed && !published && errno == EEXIST;
		::unlink(temporary.c_str());
		if (published)
			return serial_publication::published;
		if (collision)
			return serial_publication::next_serial;
#endif
		return serial_publication::failed;
	}

	bool utc(std::time_t clock, std::tm& value) noexcept
	{
#ifdef _WIN32
		return gmtime_s(&value, &clock) == 0;
#else
		return gmtime_r(&clock, &value) != nullptr;
#endif
	}

	bool replace(const std::filesystem::path& temporary, const std::filesystem::path& destination)
	{
#ifdef _WIN32
		return MoveFileExW(temporary.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
		std::error_code error;
		std::filesystem::rename(temporary, destination, error);
		return !error;
#endif
	}

	set_channel::publication_result publish_set(const std::filesystem::path& destination, const std::filesystem::path& temporary, const std::string& text)
	{
		using namespace pbd::set_channel;
#ifdef _WIN32
		const auto result = retry_publication([&]() -> publication_result
			{
				const auto denied = [](DWORD error)
				{
					return error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION || error == ERROR_ACCESS_DENIED;
				};
				const HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
				if (file == INVALID_HANDLE_VALUE)
					return {false, denied(GetLastError()), "event_open_failed"};
				DWORD written = 0;
				const bool wrote = WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) != 0 && written == text.size();
				const DWORD write_error = wrote ? ERROR_SUCCESS : GetLastError();
				const bool closed = CloseHandle(file) != 0;
				if (!wrote || !closed)
				{
					const DWORD error = !wrote ? write_error : GetLastError();
					DeleteFileW(temporary.c_str());
					return {false, denied(error), "event_write_failed"};
				}
				// Closed bytes are visible to readers; a storage flush must not block a fighting thread.
			    // No replacement: an existing published serial is never overwritten.
				if (!MoveFileExW(temporary.c_str(), destination.c_str(), 0))
				{
					const DWORD error = GetLastError();
					DeleteFileW(temporary.c_str());
					return {false, denied(error), "event_publish_failed"};
				}
				return {true, false, nullptr};
			},
			[]
			{
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			},
			[]
			{
				return std::chrono::steady_clock::now();
			});
		return result;
#else
		std::ofstream file(temporary, std::ios::binary | std::ios::out);
		file.write(text.data(), static_cast<std::streamsize>(text.size()));
		file.flush();
		file.close();
		if (!file)
			return {false, false, "event_write_failed"};
		// A hard-link publication is atomic and refuses an existing destination on hosts whose rename would replace it.
		std::error_code ec;
		std::filesystem::create_hard_link(temporary, destination, ec);
		const bool published = !ec;
		std::filesystem::remove(temporary, ec);
		if (!published)
			return {false, false, "event_publish_failed"};
#endif
		return {true, false, nullptr};
	}

	bool publish_new(const std::filesystem::path& destination, const std::filesystem::path& temporary, const std::string& text)
	{
#ifdef _WIN32
		const HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (file == INVALID_HANDLE_VALUE)
			return false;
		DWORD written = 0;
		// This private channel is recreated after a crash; publish complete bytes without blocking playback on disk durability.
		const bool wrote = WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) && written == text.size();
		const bool closed = CloseHandle(file) != 0;
		if (!wrote || !closed || !MoveFileExW(temporary.c_str(), destination.c_str(), 0))
		{
			DeleteFileW(temporary.c_str());
			return false;
		}
		return true;
#else
		std::error_code ec;
		if (std::filesystem::exists(temporary, ec) || ec)
			return false;
		std::ofstream file(temporary, std::ios::binary | std::ios::out);
		file.write(text.data(), static_cast<std::streamsize>(text.size()));
		file.flush();
		file.close();
		if (!file)
			return false;
		std::filesystem::create_hard_link(temporary, destination, ec);
		const bool published = !ec;
		std::filesystem::remove(temporary, ec);
		return published;
#endif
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
