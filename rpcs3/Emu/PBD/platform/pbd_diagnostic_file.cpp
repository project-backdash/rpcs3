#include "Emu/PBD/core/session/pbd_diagnostic_file.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_env_parse.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace pbd::diagnostics
{
	void cancel_write([[maybe_unused]] std::thread& writer) noexcept
	{
#ifdef _WIN32
		CancelSynchronousIo(writer.native_handle());
#endif
	}

	os_file::~os_file()
	{
		close();
	}

	void os_file::close() noexcept
	{
#ifdef _WIN32
		if (handle)
			CloseHandle(handle);
		handle = nullptr;
#else
		if (descriptor >= 0)
			::close(descriptor);
		descriptor = -1;
#endif
	}

	bool os_file::open(const std::string& path, bool replace)
	{
		close();
#ifdef PBD_DIAGNOSTIC_BUILD
		fault_after = ~std::uint64_t{0};
		written = 0;
		const auto* mode = pbd::configuration::current().find("PBD_DIAGNOSTIC_TEST_MODE");
		const auto* selected = pbd::configuration::current().find("PBD_DIAGNOSTIC_TEST_FAIL_FILE");
		const auto* text = pbd::configuration::current().find("PBD_DIAGNOSTIC_TEST_FAIL_AFTER_BYTES");
		// Match one exact diagnostic basename. Marker siblings and all other writers keep their real handles.
		if (mode && std::string_view(mode) == "1" && selected && text &&
			std::filesystem::path(path).filename().string() == selected)
		{
			std::uint64_t count = 0;
			if (pbd::env::parse_unsigned(std::string_view(text), count, UINT64_MAX, 10))
				fault_after = count;
		}
#endif
#ifdef _WIN32
		handle = CreateFileW(std::filesystem::path(std::u8string(path.begin(), path.end())).c_str(), GENERIC_WRITE,
			FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, replace ? CREATE_ALWAYS : CREATE_NEW,
			FILE_ATTRIBUTE_NORMAL, nullptr);
		if (handle == INVALID_HANDLE_VALUE)
			handle = nullptr;
		return handle != nullptr;
#else
		descriptor = ::open(path.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC | (replace ? O_TRUNC : O_EXCL), 0644);
		return descriptor >= 0;
#endif
	}

	bool os_file::clear_retained(const std::string& path) noexcept
	{
		try
		{
			for (const auto* suffix : {".tail.0", ".tail.1", ".stopped"})
			{
				std::error_code error;
				const auto name = path + suffix;
				std::filesystem::remove(std::filesystem::path(std::u8string(name.begin(), name.end())), error);
				if (error)
					return false;
			}
			return true;
		}
		catch (...)
		{
			return false;
		}
	}

	std::uint64_t os_file::seek(std::uint64_t offset) noexcept
	{
#ifdef _WIN32
		LARGE_INTEGER position;
		position.QuadPart = static_cast<LONGLONG>(offset);
		LARGE_INTEGER result;
		return SetFilePointerEx(handle, position, &result, FILE_BEGIN) ? static_cast<std::uint64_t>(result.QuadPart) : ~std::uint64_t{0};
#else
		const auto result = ::lseek(descriptor, static_cast<off_t>(offset), SEEK_SET);
		return result < 0 ? ~std::uint64_t{0} : static_cast<std::uint64_t>(result);
#endif
	}

	bool os_file::truncate() noexcept
	{
#ifdef _WIN32
		return SetEndOfFile(handle) != 0;
#else
		const auto at = ::lseek(descriptor, 0, SEEK_CUR);
		return at >= 0 && ::ftruncate(descriptor, at) == 0;
#endif
	}

#ifdef _WIN32
	void* os_file::get_handle() const noexcept
#else
	int os_file::get_handle() const noexcept
#endif
	{
#ifdef _WIN32
		return handle;
#else
		return descriptor;
#endif
	}

	bool os_file::sync() noexcept
	{
#ifdef _WIN32
		return FlushFileBuffers(handle) != 0;
#else
		return ::fsync(descriptor) == 0;
#endif
	}

	std::size_t os_file::write(const void* source, std::size_t size) noexcept
	{
#ifdef PBD_DIAGNOSTIC_BUILD
		// Closing this sink alone makes the following OS write return an actual invalid-handle error. It changes no
		// filesystem setting and no other handle.
		if (written >= fault_after)
			close();
		else if (size > fault_after - written)
			size = static_cast<std::size_t>(fault_after - written);
#endif
		const auto* bytes = static_cast<const char*>(source);
		std::size_t done = 0;
		while (done < size)
		{
#ifdef _WIN32
			DWORD wrote = 0;
			const auto chunk = static_cast<DWORD>(std::min<std::size_t>(size - done, std::size_t{1} << 30));
			if (!WriteFile(handle, bytes + done, chunk, &wrote, nullptr) || !wrote)
				break;
#else
			const auto wrote = ::write(descriptor, bytes + done, size - done);
			if (wrote < 0 && errno == EINTR)
				continue;
			if (wrote <= 0)
				break;
#endif
			done += static_cast<std::size_t>(wrote);
		}
#ifdef PBD_DIAGNOSTIC_BUILD
		written += done;
#endif
		return done;
	}
} // namespace pbd::diagnostics
