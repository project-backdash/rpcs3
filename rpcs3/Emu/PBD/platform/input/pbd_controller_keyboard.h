#pragma once

#include "Emu/PBD/core/input/pbd_controller_mapper.h"
#include "Emu/PBD/core/input/pbd_physical_key.h"

#include <utility>

#ifdef _WIN32
#include <memory>
namespace pbd::raw_keyboard
{
	class sink;
}
#endif

namespace pbd::platform
{
	using keyboard_bindings = std::array<std::vector<std::string>, controllers::count>;
	using saved_actions = std::array<bool, controllers::count>;

	// Windows polls the virtual key without the symbol's modifiers. Reserve positions first,
	// then keep the first saved action for each key ahead of any missing action's old default.
	inline void remove_key_aliases(keyboard_bindings& keys, const saved_actions& saved, auto code)
	{
		std::array<bool, 256> used{};
		for (const auto& bindings : keys)
			for (const auto& key : bindings)
				if (physical_key::scan(key))
					used[code(key)] = true;
		for (const bool explicit_key : {true, false})
			for (unsigned i = 0; i < keys.size(); ++i)
				if (saved[i] == explicit_key)
					std::erase_if(keys[i], [&](const std::string& key)
						{
							if (physical_key::scan(key))
								return false;
							const auto vk = code(key);
							return vk && std::exchange(used[vk], true);
						});
	}

	class controller_keyboard
	{
#ifdef _WIN32
		std::shared_ptr<raw_keyboard::sink> m_sink;
#endif
	public:
		controller_keyboard();
#ifdef _WIN32
		static void resolve_keys(keyboard_bindings& keys, const saved_actions& saved);
#endif
		bool pressed(std::string_view binding) const;
		bool menu_pressed() const noexcept;
		static bool up_arrow() noexcept;
	};

	template <typename Keyboard>
	controllers::state read_controller_keyboard(const keyboard_bindings& keys, bool focused, const Keyboard& device)
	{
		if (!focused)
			return {};
		auto value = controllers::sample_keyboard(keys, [&](std::string_view key)
			{
				return device.pressed(key);
			});
		// The platform may open the game's menu without adding a guest button.
		if (device.menu_pressed())
			value.buttons |= controllers::bit(controllers::home);
		return value;
	}
} // namespace pbd::platform
