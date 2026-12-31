#include "stdafx.h"
#include "Emu/PBD/emulator/practice/pbd_practice_native.h"
#include "Emu/PBD/emulator/game/pbd_guest_call.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/emulator/game/pbd_supported_executable.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/practice/pbd_practice_commands.h"
#include "Emu/PBD/emulator/replay/pbd_replay_native.h"
#include "Emu/PBD/core/practice/pbd_practice_menu_model.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/System.h"

namespace pbd::practice::native
{
	using pbd::guest_memory::byte;
	using pbd::guest_memory::halfword;
	using pbd::guest_memory::word;

	namespace
	{
		// Practice runs with its own mode object, and the word that blocks the game's input is where it is expected.
		bool practice_in_place()
		{
			return word(pbd::supported_game::game_mode_address) == pbd::supported_game::practice_mode &&
			       word(game_address::mode_object_pointer) == pbd::replay_memory::left_wins && word(pbd::replay_memory::left_wins) == 0 &&
			       word(game_address::input_blocked_toc_slot) == game_address::input_blocked;
		}
		// Both fighters are there, each with the other as its opponent and its own side's port.
		bool fighters_in_place()
		{
			if (word(game_address::actor_pointers_toc_slot) != game_address::actor_pointers[0])
				return false;
			for (u32 side = 0; side < 2; ++side)
			{
				const u32 actor = game_address::actor(side);
				if (word(game_address::actor_pointers[side]) != actor || word(actor + actor_field::opponent) != game_address::actor(side ^ 1) ||
					halfword(actor + actor_field::port) != side)
					return false;
			}
			return true;
		}

		using committed_options = std::array<u32, game_address::practice_option::committed.size()>;

		// Whether the menu offers what a command asks for. A restore carries all five options packed in its value; a commit
		// changes the one option it names.
		bool offered(const request& command)
		{
			if (command.kind != operation::option_restore)
			{
				const u32 selected = static_cast<u32>(command.choice);
				return selected < pbd::practice::game_option_maximum.size() && command.value <= pbd::practice::game_option_maximum[selected];
			}
			const auto restored = pbd::practice::unpack_game_options(command.value);
			for (u32 i = 0; i < pbd::practice::game_option_maximum.size(); ++i)
				if (restored[i] > pbd::practice::game_option_maximum[i])
					return false;
			return pbd::practice::pack_game_options(restored) == command.value;
		}

		std::optional<committed_options> read_options(u32 practice)
		{
			committed_options out{};
			for (u32 i = 0; i < out.size(); ++i)
			{
				out[i] = word(practice + game_address::practice_option::committed[i]);
				if (out[i] == ~0u || (i < pbd::practice::game_option_maximum.size() && out[i] > pbd::practice::game_option_maximum[i]))
					return {};
			}
			return out;
		}
	} // namespace

	bool in_native_call() noexcept
	{
		return pbd::guest_call::active();
	}
	bool boundary_readable(const ppu_thread& ppu) noexcept
	{
		return supported_executable::running() && !in_native_call() && ppu.id == pbd::supported_game::main_ppu_id &&
		       ppu.cia == pbd::supported_game::boundary_pc && ppu.gpr[2] == pbd::supported_game::toc && !ppu.current_function &&
		       !::is_stopped(ppu.state.load());
	}
	bool boundary_ready(const ppu_thread& ppu) noexcept
	{
		return boundary_readable(ppu) && !ppu.state.load();
	}
	owner_view inspect(bool owned) noexcept
	{
		owner_view view;
		view.generation = static_cast<u64>(Emu.GetEmulationIdentifier());
		if (!supported_executable::running() || !practice_in_place() || !fighters_in_place())
			return view;
		const u32 which = byte(game_address::practice_side);
		if (which == ~0u)
			return view;
		view.practice = pbd::replay_memory::left_wins;
		view.initiating = game_address::actor(which ? 1 : 0);
		view.opponent = game_address::actor(which ? 0 : 1);
		view.port = halfword(view.initiating + actor_field::port);
		const u32 blocked = word(game_address::input_blocked), paused = word(game_address::game_paused);
		view.pause_acknowledged = blocked != ~0u && paused != ~0u && (blocked || paused);
		view.owned = owned;
		return view;
	}

	bool commit_options(ppu_thread& ppu, const request& command, const owner_view& current, result& out)
	{
		using game_address::practice_option::saved_freestyle;
		if (!offered(command))
			return false;
		// The menu's copy of the options, which the commit takes them from, and the place of each option in it.
		constexpr committed_options scratch_indices{0, 2, 3, 4, 5, 6, 7};
		const u32 scratch_address = current.practice + 0x3fc;
		std::array<be_t<u32>, 8> scratch{};
		if (!pbd::guest_memory::access(scratch_address, scratch.data(), sizeof(scratch), false))
			return false;
		const auto before = read_options(current.practice);
		if (!before || word(current.practice + saved_freestyle) != before->front())
			return false;
		auto desired = *before;
		const bool restore = command.kind == operation::option_restore;
		const u32 selected = static_cast<u32>(command.choice);
		if (restore)
		{
			const auto restored = pbd::practice::unpack_game_options(command.value);
			std::copy(restored.begin(), restored.end(), desired.begin());
		}
		else
			desired[selected] = command.value;
		pbd::practice::prepare_game_options(desired);
		for (u32 i = 0; i < desired.size(); ++i)
			scratch[scratch_indices[i]] = desired[i];
		// The Dummy Action has a second scratch copy, written only when the action is chosen. A restore that changes
		// the action writes it the same way; one that keeps the action leaves it as a commit of another option does.
		if (restore ? desired[0] != before->front() : selected == 0)
			scratch[1] = desired[0];
		out.entry = options_commit;
		if (!guest_code::body_matches(out.entry, 0x120, "06771bf6a6f47cffd79b2e12b6aea64502bfc1c3824218be76b867a6cf8dc13e"))
			return false;
		out.preserved = guest_call::call(ppu, out.entry, {current.initiating, current.opponent}, [&]
			{
				auto observed = scratch;
				return vm::check_addr(scratch_address, vm::page_readable | vm::page_writable, sizeof(observed)) &&
			           pbd::guest_memory::access(scratch_address, observed.data(), sizeof(observed), true) &&
			           pbd::guest_memory::access(scratch_address, observed.data(), sizeof(observed), false) && observed == scratch;
			}).done();
		const auto after = inspect(true);
		out.readback = out.preserved && after.practice == current.practice && after.generation == current.generation &&
		               after.initiating == current.initiating && after.opponent == current.opponent && word(current.practice + saved_freestyle) == desired[0];
		for (u32 i = 0; i < desired.size(); ++i)
			out.readback &= word(current.practice + game_address::practice_option::committed[i]) == desired[i];
		return true;
	}

	result execute(ppu_thread& ppu, const request& command, const owner_view& owner, stage::load_watch& load) noexcept
	{
		result out;
		try
		{
			const auto current = inspect(owner.owned);
			if (!boundary_ready(ppu) || !owner.owned || !current.pause_acknowledged ||
				!current.practice || current.generation != owner.generation || command.generation != owner.generation ||
				current.initiating != owner.initiating || current.opponent != owner.opponent || current.port != owner.port)
				return out;
			if (command.kind == operation::sound || command.kind == operation::stage_load)
				return pbd::practice::commands::execute(ppu, command, current, load,
					{guest_code::body_matches, [](ppu_thread& thread, pbd::practice::commands::stock_operation kind, u32 value)
						{
							using call = pbd::practice::commands::stock_operation;
							if (kind == call::sound)
								return guest_call::call(thread, menu_sound, {value}).done();
							if (kind == call::select_stage)
								return guest_call::call(thread, pbd::replay_native::stage_setter, {value}).done();
							return guest_call::call(thread, pbd::replay_native::flow_setter, {14, 2}).done();
						}});
			if (command.kind == operation::option_commit || command.kind == operation::option_restore)
			{
				if (!commit_options(ppu, command, current, out))
					return out;
			}
			else if (command.kind == operation::command_list)
			{
				out.entry = command_list;
				if (!guest_code::body_matches(out.entry, 0xac, "4058eb0c9f60314ff7ee0466fb8701cd79f300544dc383e1b8381a14c83b8a45"))
					return out;
				out.preserved = guest_call::call(ppu, out.entry, {current.port}).done();
				out.readback = out.preserved && word(game_address::pause_menu_state) == 1 && halfword(game_address::pause_menu_port) == current.port;
			}
			else if (command.kind == operation::character_select)
			{
				out.entry = character_select;
				if (!guest_code::body_matches(out.entry, 0x7fc, "0a185c0079f5b67191abd835dae800a73ab7436e2d260b160cd6b62095dd17c1"))
					return out;
				out.preserved = guest_call::call(ppu, out.entry, {10, 1u << current.port}).done();
				// Actual character/stage arrival is observed later; a callback return alone cannot prove that transition.
				out.readback = out.preserved;
			}
			out.accepted = out.preserved && out.readback;
		}
		catch (...)
		{
			// The result says that the operation was not accepted.
		}
		return out;
	}
} // namespace pbd::practice::native
