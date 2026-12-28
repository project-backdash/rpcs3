#pragma once

// The name of a set of the dummy's recordings, entered letter by letter through the menu's option list.

#include "util/types.hpp"
#include "Emu/PBD/core/practice/pbd_practice_menu_model.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace pbd::practice
{
	// Name entry uses the same option list as the set chooser, including its pad and mouse controls.
	struct recording_name_editor
	{
		u32 character = 0, position = 0, group = 0, focus = 0;
		std::string text;
		inline static constexpr std::array<std::string_view, 7> letters{
			"ABCDEFGHIJ", "KLMNOPQRST", "UVWXYZ", "abcdefghij", "klmnopqrst", "uvwxyz", "0123456789"};
		enum class result
		{
			editing,
			save,
			cancel
		};
		std::string name() const;
		std::vector<menu_option> choices() const;
		result choose(u32 option);
		bool back();
	};
	static_assert(recording_name_editor::letters.size() + 5 <= max_options);
} // namespace pbd::practice
