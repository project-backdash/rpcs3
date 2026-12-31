#include "Emu/PBD/core/display/pbd_game_overlay_model.h"

namespace pbd::game_overlay
{
	bool hold_live(std::uint64_t now_ns, std::uint64_t polled_ns) noexcept
	{
		return polled_ns && now_ns >= polled_ns && now_ns - polled_ns <= 1'000'000'000ull;
	}

	countdown_view countdown_at(const countdown& value, std::uint64_t now_ms) noexcept
	{
		const std::uint64_t remaining = value.deadline_ms > now_ms ? value.deadline_ms - now_ms : 0;
		const std::uint64_t seconds = std::min<std::uint64_t>(99, remaining / 1000 + (remaining % 1000 != 0));
		const float share = value.total_ms ? std::clamp(static_cast<float>(remaining) / static_cast<float>(value.total_ms), 0.f, 1.f) : 0.f;
		return {static_cast<std::uint32_t>(seconds), share};
	}

	menu_draw choose_draw(const snapshot& panel, bool practice_menu, std::uint64_t practice_generation) noexcept
	{
		if (!panel.visible)
			return menu_draw::hidden;
		if (panel.practice)
			return practice_menu && practice_generation == panel.generation ? menu_draw::practice : menu_draw::hidden;
		return panel.generation ? menu_draw::lobby : menu_draw::hidden;
	}

	snapshot selection_card(const snapshot& base)
	{
		snapshot card;
		card.generation = base.generation ? base.generation : 1;
		card.command_serial = base.command_serial;
		card.confirm = base.confirm;
		card.back = base.back;
		card.practice = base.practice;
		card.kind = panel_kind::prompt;
		card.visible = true;
		card.selection_transition = true;
		card.close_on_action = false;
		return card;
	}

	claim_read read_claim(bool ignore_until_release, std::uint16_t pad, bool visible, bool selector_owns, bool settings_owns) noexcept
	{
		// A visible panel waits for a fresh edge after Settings. A hidden panel must not acquire its own
		// whole-controller hold from Settings, which already filters the closing buttons.
		ignore_until_release |= settings_owns && visible;
		const bool held = ignore_until_release && pad != 0;
		const bool panel = visible && !selector_owns;
		return {held, !selector_owns && (visible || held), panel && !ignore_until_release};
	}

	bool takes_controller(bool was_visible, bool visible, bool peer) noexcept
	{
		return visible || (peer && was_visible);
	}

	std::uint16_t hold_buttons(std::uint16_t buttons, std::uint16_t pad, const claim_read& read) noexcept
	{
		return read.claimed || read.ignore_until_release ? static_cast<std::uint16_t>(buttons | pad) : buttons;
	}

	input_result accept_local_sample(std::uint16_t sample, std::uint16_t physical, bool claimed, bool holding, bool selector_owns,
		std::uint16_t buttons) noexcept
	{
		if (!claimed && !holding)
			buttons = static_cast<std::uint16_t>(buttons & physical);
		if (selector_owns)
			return {sample, buttons};
		if (claimed)
			return {0, buttons};
		return {static_cast<std::uint16_t>(sample & ~buttons), buttons};
	}

	input_result accept_local_sample(std::uint16_t sample, std::uint16_t physical, bool claimed, bool holding, bool selector_owns,
		std::uint16_t buttons, bool menu) noexcept
	{
		// Only the panel accumulates holds here. Settings knows which buttons were down at close.
		return accept_local_sample(sample, physical, claimed || menu, holding, selector_owns, buttons);
	}

	bool continues(const snapshot& shown, const snapshot& next) noexcept
	{
		if (!shown.visible || !next.visible || shown.selection_transition || next.selection_transition)
			return false;
		if (shown.kind != next.kind || shown.row_count != next.row_count || shown.row_count > max_rows)
			return false;
		for (std::uint32_t i = 0; i < shown.row_count; i++)
			if (shown.rows[i].label != next.rows[i].label || shown.rows[i].enabled != next.rows[i].enabled)
				return false;
		return true;
	}

	std::uint32_t republished_highlight(const snapshot& shown, std::uint32_t shown_file_selected, const snapshot& next) noexcept
	{
		if (continues(shown, next) && next.selected == shown_file_selected && shown.selected < next.row_count && next.rows[shown.selected].enabled)
			return shown.selected;
		return next.selected;
	}

	bool blanks_executed_port(bool claimed, bool peer, bool local_only) noexcept
	{
		return claimed && local_only && !peer;
	}
} // namespace pbd::game_overlay
