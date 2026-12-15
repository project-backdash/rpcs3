#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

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
	bool set_wide(std::string_view name, const wchar_t* value) noexcept
	{
		wchar_t key[detail::key_capacity];
		if (!name.starts_with(detail::prefix) || !detail::spell(key, name) || _wputenv_s(key, value))
			return false;
		configuration::capture();
		return true;
	}
#endif

	std::optional<std::string> read_utf8(std::string_view name)
	{
#ifdef _WIN32
		const auto* value = find_wide(name);
		return value ? std::optional(to_utf8(std::filesystem::path(value))) : std::nullopt;
#else
		const auto* value = find(name);
		return value ? std::optional(std::string(value)) : std::nullopt;
#endif
	}

	bool set_utf8(std::string_view name, std::string_view value)
	{
		if (!name.starts_with(detail::prefix) || name.size() >= detail::key_capacity ||
			name.find('\0') != std::string_view::npos || value.find('\0') != std::string_view::npos)
			return false;
#ifdef _WIN32
		return set_wide(name, from_utf8(value).c_str());
#else
		const std::string key(name), text(value);
		if (value.empty() ? unsetenv(key.c_str()) : setenv(key.c_str(), text.c_str(), 1))
			return false;
		configuration::capture();
		return true;
#endif
	}
} // namespace pbd::env
