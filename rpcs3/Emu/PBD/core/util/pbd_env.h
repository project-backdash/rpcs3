#pragma once

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cwchar>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

// The emulator's switches: environment variables named PBD_*. Code reads them through pbd::configuration::current()
//; the lookups here fill that snapshot, and the setters refresh it.
namespace pbd::env
{
	namespace detail
	{
		inline constexpr std::string_view prefix = "PBD_";
		// Longer than any switch name, terminator included.
		inline constexpr std::size_t key_capacity = 96;

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4996) // getenv: callers use the value before the environment can change
#endif
		inline const char* read(const char* key) noexcept
		{
			return std::getenv(key);
		}
#ifdef _MSC_VER
#pragma warning(pop)
#endif

		// Writes `name` into `key` as a terminated name; false when it does not fit. A string_view need not be terminated,
		// so the lookups copy it before they call getenv.
		template <typename Char>
		constexpr bool spell(Char (&key)[key_capacity], std::string_view name) noexcept
		{
			if (name.size() >= key_capacity)
				return false;
			std::size_t at = 0;
			for (const char c : name)
				key[at++] = static_cast<Char>(c);
			key[at] = 0;
			return true;
		}

		template <typename Char>
		const Char* find(std::string_view name) noexcept
		{
			Char key[key_capacity];
			return spell(key, name) ? read(key) : nullptr;
		}
	} // namespace detail

	// The value of the switch `name`, or nullptr when it is not set. Like getenv's, the pointer is valid until the process
	// environment next changes.
	inline const char* find(std::string_view name) noexcept
	{
		return detail::find<char>(name);
	}

#ifdef _WIN32
	// Compatibility for existing wide parsers. The platform implementation owns the CRT calls.
	const wchar_t* find_wide(std::string_view name) noexcept;
	bool set_wide(std::string_view name, const wchar_t* value) noexcept;
#endif

	// Text and paths crossing a host boundary use UTF-8. An absent value stays distinct from an empty value.
	std::optional<std::string> read_utf8(std::string_view name);
	bool set_utf8(std::string_view name, std::string_view value);

	inline std::filesystem::path from_utf8(std::string_view value)
	{
		return std::filesystem::path(std::u8string(value.begin(), value.end()));
	}

	inline std::string to_utf8(const std::filesystem::path& value)
	{
		const auto text = value.u8string();
		return std::string(text.begin(), text.end());
	}

	using native_char = std::filesystem::path::value_type;
	using native_string = std::basic_string<native_char>;
	using native_string_view = std::basic_string_view<native_char>;

	// Windows text comes from the wide environment; POSIX text retains the inherited UTF-8 bytes.
	inline const native_char* find_native(std::string_view name) noexcept
	{
#ifdef _WIN32
		return find_wide(name);
#else
		return find(name);
#endif
	}

	inline bool is(native_string_view value, std::string_view ascii) noexcept
	{
		return std::equal(value.begin(), value.end(), ascii.begin(), ascii.end());
	}

	inline double to_double(const native_char* value, native_char** end) noexcept
	{
#ifdef _WIN32
		return std::wcstod(value, end);
#else
		return std::strtod(value, end);
#endif
	}

	inline unsigned long to_unsigned_long(const native_char* value, native_char** end, int base) noexcept
	{
#ifdef _WIN32
		return std::wcstoul(value, end, base);
#else
		// Session switches retain the Windows CRT's 32-bit unsigned range and sign handling.
		const auto parsed = std::strtoll(value, end, base);
		if (parsed < -std::int64_t{UINT32_MAX} || parsed > std::int64_t{UINT32_MAX})
		{
			errno = ERANGE;
			return UINT32_MAX;
		}
		return static_cast<std::uint32_t>(parsed);
#endif
	}

	// Paths retain the platform's complete native representation. On Windows the narrow lookup gives a player's folder in
	// the system code page: its letters become '?' or bytes that are not UTF-8, so path switches are read here instead.
	inline std::filesystem::path path(std::string_view name)
	{
#ifdef _WIN32
		// Preserve every native code unit for existing Windows path consumers.
		const auto* value = find_wide(name);
		return value ? std::filesystem::path(value) : std::filesystem::path{};
#else
		const auto value = read_utf8(name);
		return value ? from_utf8(*value) : std::filesystem::path{};
#endif
	}

	// A path switch naming a place on this PC: absolute and not a network share (\\server or //server); empty otherwise.
	inline std::filesystem::path local_path(std::string_view name)
	{
		auto value = path(name);
		const auto& text = value.native();
		const bool share = text.size() >= 2 && text[0] == text[1] && (text[0] == '\\' || text[0] == '/');
		return value.is_absolute() && !share ? value : std::filesystem::path{};
	}

	// A path switch as UTF-8 text, for code that keeps paths as UTF-8 strings; empty when it is not set.
	inline std::string utf8_path(std::string_view name)
	{
		const auto text = path(name).u8string();
		return std::string(text.begin(), text.end());
	}
} // namespace pbd::env
