#include "Emu/PBD/core/practice/pbd_practice_menu_model.h"

#include "Emu/PBD/core/input/pbd_pad_bits.h"

namespace pbd::practice
{
	void prompt_bar::add(std::string keys, std::string label, prompt_action action)
	{
		if (count < items.size())
			items[count++] = {std::move(keys), std::move(label), action};
	}

	bool prompt_bar::offers(prompt_action action) const noexcept
	{
		if (action == prompt_action::none)
			return false;
		for (std::uint32_t i = 0; i < count && i < items.size(); i++)
			if (items[i].action == action)
				return true;
		return false;
	}

	bool every_action_at_zero(const std::array<bool, slot_count>& playable, const std::array<std::uint32_t, slot_count>& frequencies) noexcept
	{
		bool any = false;
		for (std::size_t i = 0; i < playable.size(); ++i)
		{
			if (!playable[i])
				continue;
			if (frequencies[i])
				return false;
			any = true;
		}
		return any;
	}

	std::string wavedash_speed_text(std::uint32_t speed)
	{
		return std::to_string(pbd::practice::movement::clamp_wavedash_speed(speed)) + " per second";
	}

	std::string wavedash_speed_help(std::uint32_t speed)
	{
		const auto rhythm = pbd::practice::movement::wavedash_passes(speed);
		std::uint32_t shortest = rhythm.passes[0].cycle(), longest = shortest;
		for (std::size_t i = 1; i < rhythm.count; ++i)
		{
			shortest = (std::min)(shortest, rhythm.passes[i].cycle());
			longest = (std::max)(longest, rhythm.passes[i].cycle());
		}
		const std::string every = shortest == longest ? std::to_string(shortest) : std::to_string(shortest) + " or " + std::to_string(longest);
		const bool lightdash = pbd::practice::movement::clamp_wavedash_speed(speed) == pbd::practice::movement::max_wavedash_speed;
		return "One crouch dash every " + every + " frames" + (lightdash ? ", each input one frame: a lightdash." : ".");
	}

	std::string selection_help(bool characters, bool names_stop)
	{
		return std::string(names_stop ? "Stop the dummy's playback and pick " : "Pick ") +
		       (characters ? "new characters without leaving Practice." : "another stage with the same fighters.");
	}

	float dropdown_top(float row_top, std::uint32_t current, std::uint32_t count) noexcept
	{
		const float height = 30.f * static_cast<float>(count);
		const float wanted = row_top - 1.f - 30.f * static_cast<float>(current);
		return (std::max)(153.f, (std::min)(608.f - height, wanted));
	}

	std::uint32_t step_frequency(std::uint32_t value, bool up) noexcept
	{
		value = std::clamp(value, min_frequency, max_frequency);
		return up ? (std::min)(max_frequency, value + 1) : value > min_frequency ? value - 1 :
		                                                                           min_frequency;
	}

	std::uint32_t wrap_step(std::uint32_t value, std::uint32_t count, bool down) noexcept
	{
		if (!count)
			return 0;
		value %= count;
		return down ? (value + 1) % count : (value + count - 1) % count;
	}

	confirm_text confirm_message(confirm_kind kind, std::uint32_t page, training_mode mode, bool playback_stops)
	{
		switch (kind)
		{
		case confirm_kind::restore_defaults:
			if (page == categories::practice_settings && mode == training_mode::defense)
				return {"Restore the default Defense settings?", "Recorded actions are kept."};
			if (page == categories::practice_settings && mode == training_mode::offense)
				return {"Restore the default Offense settings?", {}};
			if (page == categories::restart_settings)
				return {"Restore the default Restart Settings?", "A remembered position is kept."};
			if (page == categories::display_settings)
				return {"Restore the default Display Settings?", {}};
			return {};
		case confirm_kind::character_selection: return {"Go to Character Selection?", playback_stops ? "The dummy's playback stops." : ""};
		case confirm_kind::stage_selection: return {"Load this stage?", playback_stops ? "The dummy's playback stops." : ""};
		case confirm_kind::exit_practice: return {"Exit Practice?", "You return to the launcher."};
		case confirm_kind::load_recordings: return {"Replace the current recordings?", "The current actions and playback settings have unsaved changes."};
		case confirm_kind::save_recordings: return {"Replace this saved recording set?", "Its name, actions and playback settings will be replaced."};
		case confirm_kind::none: break;
		}
		return {};
	}

	std::uint32_t pack_game_options(const std::array<std::uint32_t, game_option_count>& values) noexcept
	{
		std::uint32_t packed = values[0] & 0xfu;
		for (std::size_t i = 1; i < game_option_count; i++)
			packed |= (values[i] & 0x3u) << (4 + 2 * (i - 1));
		return packed;
	}

	std::array<std::uint32_t, game_option_count> unpack_game_options(std::uint32_t packed) noexcept
	{
		std::array<std::uint32_t, game_option_count> values{};
		values[0] = packed & 0xfu;
		for (std::size_t i = 1; i < game_option_count; i++)
			values[i] = (packed >> (4 + 2 * (i - 1))) & 0x3u;
		return values;
	}

	rail_action rail_step(column_focus& focus, std::uint16_t pressed, std::uint32_t pages, bool enterable) noexcept
	{
		if (!focus.rail)
			return rail_action::none;
		if (pressed & pad_bits::circle)
			return rail_action::resume;
		if (pressed & (pad_bits::up | pad_bits::down))
		{
			focus.page = wrap_step(focus.page, pages, (pressed & pad_bits::down) != 0);
			focus.row = 0;
			return rail_action::moved;
		}
		if (enterable && (pressed & (pad_bits::right | pad_bits::cross)))
		{
			focus.rail = false;
			return rail_action::entered;
		}
		return rail_action::none;
	}

	bool list_back(std::uint16_t pressed) noexcept
	{
		return (pressed & (pad_bits::circle | pad_bits::left)) != 0;
	}
} // namespace pbd::practice
