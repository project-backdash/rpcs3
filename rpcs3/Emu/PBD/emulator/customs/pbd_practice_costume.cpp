#include "stdafx.h"
#include "pbd_practice_costume.h"
#include "pbd_costume_panel.h"
#include "pbd_custom_catalogue_native.h"
#include "Emu/PBD/core/customs/pbd_custom_files.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/input/pbd_controller_display.h"
#include "Emu/PBD/core/match/pbd_select_timer.h"
#include "Emu/PBD/core/practice/pbd_practice_presentation.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/match/pbd_hidden_selection.h"
#include "Emu/PBD/emulator/practice/pbd_practice_native.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/System.h"

#include <algorithm>
#include <array>
#include <mutex>
#include <optional>

LOG_CHANNEL(pbd_customize_log, "PBD Customize");

namespace pbd::practice_costume
{
	namespace
	{
		struct runtime
		{
			std::mutex mutex;
			u64 generation = 0;
			bool selecting = false, written = false;
			std::array<costume_select::row, 2> menus;
			// The game's character tables, read once as a select opens: they do not change in it.
			std::optional<hidden_selection::tables> tables;
			std::array<std::optional<costume_select::card>, 2> picks;
			costume_select::confirm_release confirmation;
			custom_files::practice files;
		};
		runtime current;
		void reset(u64 generation)
		{
			current.generation = generation;
			current.selecting = current.written = false;
			current.menus = {};
			current.tables.reset();
			current.picks = {};
			current.confirmation = {};
			current.files = {};
		}
	} // namespace

	std::optional<u16> select_word(u32 port, u16 raw) noexcept
	{
		if (port != 0 || !practice::requested() || !custom_wire::enabled() || !custom_catalogue::current() ||
			guest_memory::word(supported_game::game_mode_address) != supported_game::practice_mode ||
			guest_memory::word(supported_game::scene_address) != supported_game::scene::character_select)
			return {};
		try
		{
			std::lock_guard lock(current.mutex);
			const auto generation = static_cast<u64>(Emu.GetEmulationIdentifier());
			if (current.generation != generation)
				reset(generation);
			const bool held = current.confirmation.holds(raw);
			if (held)
				raw = 0;
			if (!current.tables)
				current.tables = hidden_selection::read_native_tables();
			if (!current.tables)
				return {};
			for (u32 side = 0; side < 2; ++side)
			{
				const auto seen = hidden_selection::read_native_observation(side);
				if (!seen || seen->mode != supported_game::practice_mode || seen->scene != supported_game::scene::character_select ||
					seen->state != select_timer::state_character || seen->pad_role != port)
					continue;
				current.selecting = true;
				if ((raw & costume_select::square) && !current.menus[side].open())
				{
					current.files = custom_files::read_practice(configuration::current().path("PBD_MENU_CHANNEL") / "practice-looks.json");
					const auto pictured = std::count_if(current.files.labels.begin(), current.files.labels.end(), [](const auto& label)
						{
							return label.picture_path != nullptr;
						});
					pbd_customize_log.notice("Practice costume pictures: %u paths from %u labels.", pictured, current.files.labels.size());
				}
				auto& menu = current.menus[side];
				const auto chosen = menu.sample(*seen, raw, false, []
					{
						return &*current.tables;
					},
					[&]
					{
						return custom_wire::choices(current.files.table, seen->base_character);
					});
				if (chosen.picked)
				{
					current.picks[side] = chosen.picked;
					current.confirmation.consume();
				}
				if (chosen.controller_setup)
					settings_menu::request_controls_open(controllers::read_display().device);
				auto view = costume_panel::compose(generation, side, menu);
				costume_panel::add_labels(view, current.files.labels);
				costume_panel::publish(std::move(view));
				return chosen.word.value_or(raw);
			}
			costume_panel::publish({generation});
			if (held)
				return u16{0};
		}
		catch (...)
		{
			pbd_customize_log.warning("Practice costume selection unavailable; stock input continues.");
		}
		return {};
	}

	void boundary(ppu_thread& ppu, u64 generation) noexcept
	{
		if (!practice::requested() || !custom_wire::enabled() || !custom_catalogue::current())
			return;
		try
		{
			std::lock_guard lock(current.mutex);
			if (current.generation != generation)
				reset(generation);
			if (!practice::native::boundary_readable(ppu))
				return;
			if (guest_memory::word(supported_game::game_mode_address) != supported_game::practice_mode)
			{
				reset(generation);
				costume_panel::publish({generation});
				return;
			}
			const u32 scene = guest_memory::word(supported_game::scene_address);
			if (scene == supported_game::scene::character_select && !current.selecting)
			{
				reset(generation);
				current.selecting = true;
			}
			if (scene == supported_game::scene::resource_load && current.selecting && !current.written)
			{
				current.written = true;
				for (u32 side = 0; side < 2; ++side)
				{
					const auto& pick = current.picks[side];
					if (!pick)
						continue;
					const u32 row = guest_memory::word(game_address::selected_rows[side]);
					const bool written = custom_look::write_record(pbd::guest_memory::access, side, pick->look.row == row ? pick->look : custom_look::look{row});
					pbd_customize_log.notice(
						"Practice select costume: side %u row %u slot %u written %u", side, row, pick->slot ? *pick->slot + 1 : 0, written);
				}
			}
			if (scene != supported_game::scene::character_select)
				costume_panel::publish({generation});
			// Stock Practice visits the select's exit scenes before its resource scene. Keep the pick through them.
			if (scene == supported_game::scene::round_play)
				current.selecting = false;
		}
		catch (...)
		{
			pbd_customize_log.warning("Practice costume card unavailable; play continues.");
		}
	}
} // namespace pbd::practice_costume
