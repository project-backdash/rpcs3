#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

#include "Emu/PBD/core/util/pbd_exception_text.h"

#include <algorithm>

namespace pbd::env
{
#ifdef _WIN32
#pragma warning(push)
#pragma warning(disable : 4996)
	const wchar_t* find_wide(std::string_view name) noexcept
	{
		wchar_t key[detail::key_capacity];
		return detail::spell(key, name) ? _wgetenv(key) : nullptr;
	}
#pragma warning(pop)
	static bool store_wide(std::string_view name, const wchar_t* value) noexcept
	{
		wchar_t key[detail::key_capacity];
		return name.starts_with(detail::prefix) && detail::spell(key, name) && !_wputenv_s(key, value);
	}
	bool set_wide(std::string_view name, const wchar_t* value) noexcept
	{
		if (!store_wide(name, value))
			return false;
		return try_optional([]
			{
				configuration::capture();
			});
	}
#endif

	std::optional<std::string> read_utf8(std::string_view name)
	{
		const auto* value = find_native(name);
		return value ? std::optional(to_utf8(std::filesystem::path(value))) : std::nullopt;
	}

	static bool valid_entry(std::string_view name, std::string_view value)
	{
		return name.starts_with(detail::prefix) && name.size() < detail::key_capacity &&
		       name.find('\0') == name.npos && name.find('=') == name.npos && value.find('\0') == value.npos;
	}

	// Changes the process environment only; the published snapshot stays as it is.
	static bool store_utf8(std::string_view name, std::string_view value)
	{
#ifdef _WIN32
		return store_wide(name, from_utf8(value).c_str());
#else
		const std::string key(name), text(value);
		return !(value.empty() ? unsetenv(key.c_str()) : setenv(key.c_str(), text.c_str(), 1));
#endif
	}

	bool set_utf8(std::string_view name, std::string_view value)
	{
		if (!valid_entry(name, value) || !store_utf8(name, value))
			return false;
		configuration::capture();
		return true;
	}

	bool set_utf8(const std::map<std::string, std::string>& values)
	{
		if (!std::ranges::all_of(values, [](const auto& entry)
				{
					return valid_entry(entry.first, entry.second);
				}))
			return false;
		// A later OS failure can still leave a prefix installed. Publish what the process actually has.
		const bool stored = std::ranges::all_of(values, [](const auto& entry)
			{
				return store_utf8(entry.first, entry.second);
			});
		configuration::capture();
		return stored;
	}
} // namespace pbd::env
