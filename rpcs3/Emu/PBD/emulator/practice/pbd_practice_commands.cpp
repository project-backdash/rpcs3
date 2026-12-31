#include "stdafx.h"
#include "pbd_practice_commands.h"
#include "Emu/PBD/emulator/replay/pbd_replay_native.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/System.h"
#include "Emu/Memory/vm.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

namespace pbd::practice::commands
{
	namespace
	{
		using pbd::guest_memory::word;
		bool readable_model(u32 actor) noexcept
		{
			const u32 model = word(actor + actor_field::model);
			std::array<u8, 0x20> header{};
			return model && model != ~0u && pbd::guest_memory::access(model, header.data(), header.size(), false);
		}
		pbd::practice::native::result sound(ppu_thread& ppu, u32 value, bindings calls)
		{
			pbd::practice::native::result out;
			out.entry = pbd::practice::native::menu_sound;
			using menu_sound = pbd::practice::native::sound;
			if (value != static_cast<u32>(menu_sound::cursor) && value != static_cast<u32>(menu_sound::cancel) &&
				value != static_cast<u32>(menu_sound::confirm))
				return out;
			if (!calls.matches(out.entry, 0x70, "447e984d28c953a01f3a7ecf504a19520ba7e16e1dcd83c55d7f97af946c8bf7"))
				return out;
			out.preserved = calls.invoke(ppu, stock_operation::sound, value);
			out.readback = out.preserved;
			out.accepted = out.preserved;
			return out;
		}
		// Whether the game's scene manager is where the game's own code looks for it, with a Practice fight running.
		bool fight_running() noexcept
		{
			for (const u32 slot : game_address::scene_manager_toc_slots)
				if (word(slot) != game_address::scene_manager)
					return false;
			return word(game_address::scene_manager) == game_address::manager_in_match && word(game_address::scene_request) == game_address::no_mode_request &&
			       word(supported_game::scene_address) == supported_game::scene::round_play &&
			       word(supported_game::subscene_address) == supported_game::scene::nothing_pending;
		}
	} // namespace
	pbd::practice::native::result execute(ppu_thread& ppu, const pbd::practice::native::request& command,
		const pbd::practice::native::owner_view& owner, stage::load_watch& watch, bindings calls)
	{
		using namespace pbd::practice::native;
		if (command.kind == operation::sound)
			return sound(ppu, command.value, calls);
		result out;
		const std::array rows{word(game_address::selected_rows[0]), word(game_address::selected_rows[1])};
		if (command.kind != operation::stage_load || watch.active || !stage::valid(command.value) || !fight_running() ||
			rows[0] > supported_game::max_character_row || rows[1] > supported_game::max_character_row)
			return out;
		if (!calls.matches(pbd::replay_native::stage_setter, 0x10, "382c6e79b6bb2b63c712facb6306a0e429ab4e808be7486977360df329a24f86") ||
			!calls.matches(pbd::replay_native::flow_setter, 200, "c43543e2fd2e1d6dacfdf5caa676ea2c4d4d3be30aa0422038079bfc0f480794") ||
			!calls.matches(pbd::replay_native::scene_handler, 0x52c, "3cfe477ba6e26c1f9fd15e43109f20d5a4c7d5bf4973b241d0255528e5d65a96"))
			return out;
		// The scene manager owns teardown and model allocation. Retain both committed fighter rows and let its
		// Practice initializer rebuild the stage; a partial call must end Practice before another fight frame runs.
		out.entry = pbd::replay_native::flow_setter;
		out.load_started = true;
		try
		{
			out.preserved = calls.invoke(ppu, stock_operation::select_stage, command.value) &&
			                word(pbd::supported_game::stage_address) == command.value && calls.invoke(ppu, stock_operation::request_load, 0);
			out.readback = out.preserved && word(game_address::scene_request) == game_address::no_mode_request &&
			               word(game_address::scene_manager + 0x14) == 2 && word(game_address::selected_rows[0]) == rows[0] &&
			               word(game_address::selected_rows[1]) == rows[1];
		}
		catch (...)
		{
			return out;
		}
		out.accepted = out.preserved && out.readback;
		if (out.accepted)
			watch.begin(owner.generation, command.boundary, command.value, rows);
		return out;
	}
	stage::progress observe_load(stage::load_watch& watch, u32 boundary) noexcept
	{
		if (!watch.active)
			return stage::progress::none;
		const stage::snapshot now{static_cast<u64>(Emu.GetEmulationIdentifier()), boundary, word(supported_game::game_mode_address),
			word(supported_game::scene_address), word(supported_game::subscene_address), word(pbd::supported_game::stage_address),
			word(game_address::battle_counter), {word(game_address::selected_rows[0]), word(game_address::selected_rows[1])},
			word(game_address::input_blocked) != 0 || word(game_address::game_paused) != 0,
			readable_model(game_address::actor(0)) && readable_model(game_address::actor(1))};
		return watch.step(now);
	}
} // namespace pbd::practice::commands
