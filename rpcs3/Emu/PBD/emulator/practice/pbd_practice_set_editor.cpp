#include "stdafx.h"
#include "Emu/PBD/emulator/practice/pbd_practice_set_editor.h"
#include "Emu/PBD/emulator/practice/pbd_practice_sets.h"

#include <utility>

namespace pbd::practice
{
	std::string recording_name_editor::name() const
	{
		const auto end = text.find_last_not_of(' ');
		return end == std::string::npos ? std::string{} : text.substr(0, end + 1);
	}

	std::vector<menu_option> recording_name_editor::choices() const
	{
		std::vector<menu_option> out;
		// Counted in bytes, as the limit is: every letter offered here takes one.
		const auto length = std::to_string(text.size()) + "/" + std::to_string(practice_store::max_set_name_bytes);
		const auto add = [&](std::string label, bool enabled = true)
		{
			menu_option option;
			option.text = std::move(label);
			option.help = "Name: " + text + " | " + length + " characters";
			option.enabled = enabled;
			out.push_back(std::move(option));
		};
		if (group)
		{
			add("Back to name");
			for (const char letter : letters[group - 1])
				add(std::string(1, letter), text.size() < practice_store::max_set_name_bytes);
			return out;
		}
		add("Save recording set", practice_store::valid_set_name(name()));
		for (const auto group_letters : letters)
			add(std::string(1, group_letters.front()) + " - " + group_letters.back());
		add("Space", !text.empty() && text.size() < practice_store::max_set_name_bytes);
		add("Delete last character", !text.empty());
		add("Clear name", !text.empty());
		add("Cancel");
		return out;
	}

	// The options that follow the letter groups, in the order choices() lists them; Cancel is the last.
	static constexpr u32 space_option = static_cast<u32>(recording_name_editor::letters.size()) + 1;
	static constexpr u32 delete_option = space_option + 1, clear_option = delete_option + 1;

	recording_name_editor::result recording_name_editor::choose(u32 option)
	{
		const auto offered = choices();
		if (option >= offered.size() || !offered[option].enabled)
			return result::editing;
		focus = option;
		if (group)
		{
			if (option == 0)
				back();
			else
				text += letters[group - 1][option - 1];
			return result::editing;
		}
		if (option == 0)
			return result::save;
		if (option <= letters.size())
		{
			group = option;
			focus = 1;
		}
		else if (option == space_option)
			text += ' ';
		else if (option == delete_option)
		{
			// Saved names may contain UTF-8 even though the option list inserts Latin letters and digits.
			auto last = text.size() - 1;
			while (last && (static_cast<unsigned char>(text[last]) & 0xc0) == 0x80)
				--last;
			text.erase(last);
		}
		else if (option == clear_option)
			text.clear();
		else
			return result::cancel;
		return result::editing;
	}

	bool recording_name_editor::back()
	{
		if (!group)
			return false;
		focus = std::exchange(group, 0);
		return true;
	}
} // namespace pbd::practice
