#pragma once

#include "Emu/PBD/core/display/pbd_game_overlay_model.h"
#include "Emu/PBD/core/match/pbd_set_channel.h"

#include <cstdint>
#include <optional>
#include <utility>

// The launcher's commands that wait: a menu command for the panel it names, and any command that arrives while a boundary
// is held.
namespace pbd::lobby_set
{
	using namespace pbd::set_channel;
	inline bool menu_applied(const command& value, std::uint64_t before, const pbd::game_overlay::snapshot& panel)
	{
		using pbd::game_overlay::panel_kind;
		if (panel.generation <= before || !value.serial || panel.command_serial != value.serial)
			return false;
		if (value.kind == command_kind::end_set)
			return !panel.visible && panel.kind == panel_kind::set_ended;
		if (!panel.visible || panel.close_on_action)
			return false;
		return (value.kind == command_kind::show_post_set && panel.kind == panel_kind::post_set) ||
		       (value.kind == command_kind::choice_rejected && panel.kind == panel_kind::choice_rejected);
	}
	// A panel can be read before the command file it names, because command files arrive on the reader thread's own
	// poll. Serials only grow, so a shown panel at or past the command's serial applies it; otherwise it waits.
	inline std::optional<command> take_menu_command(command value, const pbd::game_overlay::snapshot& shown, std::optional<command>& pending,
		std::uint64_t& before)
	{
		if (menu_applied(value, 0, shown))
			return value;
		before = shown.generation;
		pending = std::move(value);
		return std::nullopt;
	}
	// A newly applied panel: the pending command it applies, taken out of `pending`. Nothing waits once it has applied, so the
	// same panel written again is harmless.
	inline std::optional<command> menu_panel_applied(const pbd::game_overlay::snapshot& panel, std::optional<command>& pending,
		std::uint64_t before)
	{
		if (!pending || !menu_applied(*pending, before, panel))
			return std::nullopt;
		return std::exchange(pending, std::nullopt);
	}
	// Commands that end the session while this PC waits at the start with its window hidden, where no panel can be
	// drawn.
	inline bool ends_session_start(const command& value)
	{
		return value.kind == command_kind::end_set;
	}
	// A held boundary may apply display/stream commands and the authoritative ending, in serial order.
	// Menus and continuations retain their normal boundary requirements and must not be skipped to reach an ending.
	template <typename Apply, typename End, typename Fail>
	bool poll_wait_commands(channel& source, std::optional<command>& pending, Apply&& apply, End&& end, Fail&& fail)
	{
		if (pending)
		{
			if (!ends_session_start(*pending))
				return false;
			end(*std::exchange(pending, std::nullopt));
			return true;
		}
		for (;;)
		{
			auto next = source.next_command(source.identity().game_number);
			if (!next.value)
			{
				if (next.error == "unavailable")
					return false;
				fail(next.error);
				return true;
			}
			const auto& value = *next.value;
			if (ends_session_start(value))
			{
				end(value);
				return true;
			}
			if (value.kind != command_kind::chat_overlay && value.kind != command_kind::vs_cards &&
				value.kind != command_kind::rank_stakes && value.kind != command_kind::stream_status)
				return false;
			if (!apply(value))
				return true;
			// Its acknowledgement could not be written yet: it is applied again at a later look, before anything after it.
			if (source.last_command() != value.serial)
				return false;
		}
	}
} // namespace pbd::lobby_set
