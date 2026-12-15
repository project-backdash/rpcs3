#include "stdafx.h"
#include "Emu/PBD/emulator/game/pbd_native_call.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"
#include "Emu/PBD/core/practice/pbd_practice_wakeup_reading.h"
#include "Emu/PBD/core/practice/pbd_practice_recording_guard.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

namespace pbd::practice::native
{
	namespace
	{
		thread_local frame_observer frame_data;
		constexpr std::array<u32, 2> frame_actors{game_address::actor(0), game_address::actor(1)};
		// Verify the first four words at each callback before using its frame event.
		constexpr code_digest::digest resolver_entry = code_digest::parse("8acae2da15aaeb7a3db9d9a68ad175a9f252544e3398e5415fec6c696aa64d1e");
		constexpr code_digest::digest recovery_read = code_digest::parse("94750e9716f3d5e5cc4fe3429ae5c0d9eac3a031a69edafb9155afb6b762a2a2");
		constexpr code_digest::site<4> frame_code{{0xf26f4, 0xf2c84, 0xf07a4, 0x16d9c}, code_digest::parse("40c2f13b4a93a2508e08814dab8a2037468d252b3001a9d1ffffcb67b4810c03")};
		// A fighter's guard: its live flags, the copy the stance update reloads them from, and the guard the contact check
		// reads, which the game derives from the live flags every frame.
		constexpr u32 guard_flags = 0xcc, kept_guard_flags = 0xd0, contact_guard = 0x152;
		// Removes a fighter's guard the way the game removes one its Dummy Action turns off, in all three places, so the
		// guard stays off until a move or a move property brings it back.
		bool write_guard(u32 actor, unsigned field, u32 value) noexcept
		{
			if (field == 2)
			{
				be_t<u16> half = static_cast<u16>(value);
				return vm::try_access(actor + contact_guard, &half, sizeof(half), true);
			}
			be_t<u32> flags = value;
			return vm::try_access(actor + (field == 0 ? guard_flags : kept_guard_flags), &flags, sizeof(flags), true);
		}
		void remove_guard(u32 actor) noexcept
		{
			const u32 flags = word(actor + guard_flags), kept = word(actor + kept_guard_flags), guard = halfword(actor + contact_guard);
			if (flags == ~0u || kept == ~0u || guard == ~0u || !((flags | kept | guard) & pbd::practice::guard_bits))
				return;
			pbd::practice::clear_guard({flags, kept, guard}, [actor](unsigned field, u32 value)
				{
					return write_guard(actor, field, value);
				});
		}

		bool frame_allocation(u32 actor, u32 allocation)
		{
			const u32 moveset = word(actor + 0x50);
			if (moveset < pbd::supported_game::data_block.begin || moveset > 0x7ffffd00)
				return false;
			const u32 table = word(moveset + 0x1e0), count = word(moveset + 0x1e4);
			return table >= pbd::supported_game::data_block.begin && count && count <= 8192 &&
			       u64{table} + u64{count} * 0x4c <= 0x80000000 && allocation >= table &&
			       u64{allocation} < u64{table} + u64{count} * 0x4c && (allocation - table) % 0x4c == 0;
		}
		bool frame_command(u32 actor, u32 command)
		{
			const u32 moveset = word(actor + 0x50);
			if (moveset < pbd::supported_game::data_block.begin || moveset > 0x7ffffd00)
				return false;
			for (const u32 offset : {0x1b0u, 0x1b8u})
			{
				const u32 table = word(moveset + offset), count = word(moveset + offset + 4);
				if (table >= pbd::supported_game::data_block.begin && count && count <= 65536 && u64{table} + u64{count} * 24 <= 0x80000000 &&
					command >= table && u64{command} < u64{table} + u64{count} * 24 && (command - table) % 24 == 0)
					return true;
			}
			return false;
		}

		std::optional<pbd::practice::dummy_recording_guard_view> recording_guard_view() noexcept
		{
			if (!supported() || !pbd::practice::requested() ||
				!pbd::practice::practice_fight(word(pbd::supported_game::game_mode_address), word(pbd::supported_game::scene_address), word(game_address::pending_phase)) ||
				word(frame_actors[0] + 0x5c) != frame_actors[1] || word(frame_actors[1] + 0x5c) != frame_actors[0])
				return {};
			const u32 actor = frame_actors[0], move = word(actor + 0xc4), counter = word(game_address::battle_counter);
			const pbd::practice::guard_values flags{word(actor + guard_flags), word(actor + kept_guard_flags), halfword(actor + contact_guard)};
			if (counter == ~0u || std::find(flags.begin(), flags.end(), ~0u) != flags.end() ||
				(!frame_allocation(actor, move) && !frame_allocation(frame_actors[1], move)))
				return {};
			return pbd::practice::dummy_recording_guard_view{static_cast<u64>(Emu.GetEmulationIdentifier()), counter, move, flags};
		}
	} // namespace

	void frame_observer::observe(u32 pc, unsigned side, u32 flags, u32 first, u32 last, u32 target)
	{
		if (!pbd::practice::requested())
			return;
		static const bool trace = []
		{
			const auto quiet = pbd::configuration::current().find("PBD_PRACTICE_REWIND_QUIET");
			return !quiet || std::string_view(quiet) != "1";
		}();
		if (!trace || observation_count == observations.size())
			return;
		const u32 actor = frame_actors[side];
		if (observation_count + 1 == observations.size())
		{
			observations[observation_count++] = {word(game_address::battle_counter)};
			return;
		}
		observations[observation_count++] = {word(game_address::battle_counter), pc, side, word(actor + 0xc4),
			halfword(actor + 0x96), word(actor + 0x320), word(actor + 0x48), flags, first, last, target};
	}

	std::shared_ptr<const frame_state> frame_save() noexcept
	{
		try
		{
			return std::make_shared<frame_state>(frame_state{frame_data.tracker, frame_data.calculator, frame_data.references, frame_data.generation, frame_data.counter, frame_data.windows});
		}
		catch (...)
		{
			return {};
		}
	}
	void frame_restore(const std::shared_ptr<const frame_state>& saved) noexcept
	{
		if (!saved)
		{
			frame_reset();
			return;
		}
		frame_data.tracker = saved->tracker;
		frame_data.calculator = saved->calculator;
		frame_data.references = saved->references;
		frame_data.generation = saved->generation;
		frame_data.counter = saved->counter;
		frame_data.windows = saved->windows;
		frame_data.observation_count = 0;
	}
	void frame_feedback(std::array<pbd::practice::feedback, 2>& out) noexcept
	{
		const auto& displayed = frame_data.calculator.displayed();
		for (u32 side = 0; side < 2; ++side)
		{
			const auto& reading = frame_data.tracker.latest[side];
			const auto& reached = displayed[side];
			auto& shown = out[side];
			const bool current = reached.move != 0 && reached.move == reading.move;
			shown.startup = current ? reached.startup : reading.startup;
			shown.on_block = current && reached.outcome == pbd::practice::frames::contact::block ? reached.advantage : std::nullopt;
			shown.on_hit = current && reached.outcome == pbd::practice::frames::contact::hit ? reached.advantage : std::nullopt;
			shown.on_whiff = current && reached.contacted ? std::nullopt : current && reached.whiff ? reached.whiff :
			                                                                                          reading.on_whiff;
			shown.result_label = current && reached.contacted ? pbd::practice::frames::label_text(reached.label) : std::string_view{};
			shown.outcome = !current || !reached.contacted                           ? pbd::practice::contact::unknown :
			                reached.outcome == pbd::practice::frames::contact::block ? pbd::practice::contact::block :
			                reached.outcome == pbd::practice::frames::contact::hit   ? pbd::practice::contact::hit :
			                                                                           pbd::practice::contact::unknown;
			// The same readiness text as the Practice panel: the label replaces the word and both numbers stay.
			try
			{
				const auto readiness = !current          ? pbd::practice::frames::advantage_display{} :
				                       reached.contacted ? pbd::practice::frames::advantage_text(reached, shown.result_label) :
				                                           pbd::practice::frames::whiff_text(reached);
				shown.advantage_text = readiness.text;
				shown.advantage_marked_at = readiness.marked_at;
				shown.advantage_marked_size = readiness.marked_size;
			}
			catch (...)
			{
				shown.advantage_text.clear();
				shown.advantage_marked_at = shown.advantage_marked_size = 0;
			}
		}
	}
	void frame_reset() noexcept
	{
		if (const auto moves = pbd::practice::dummy_move::session_bank::receiver())
			pbd::practice::dummy_move::reset_playback(*moves);
		frame_data.tracker.reset();
		frame_data.calculator.reset();
		frame_data.windows = {};
		frame_data.references = {};
		frame_data.counter.reset();
		frame_data.observation_count = 0;
	}
	void frame_boundary(u32 counter, bool valid) noexcept
	{
		const u64 generation = static_cast<u64>(Emu.GetEmulationIdentifier());
		if (!valid || generation != frame_data.generation || (frame_data.counter && counter != *frame_data.counter && counter != *frame_data.counter + 1))
		{
			frame_reset();
			frame_data.generation = generation;
		}
		if (valid)
		{
			for (unsigned side = 0; side < frame_actors.size(); ++side)
				frame_data.calculator.check_queue(side, word(frame_actors[side] + 0xc4), word(frame_actors[side] + 0x320));
			frame_data.tracker.boundary(counter);
			frame_data.calculator.boundary(counter);
			frame_data.counter = counter;
		}
	}
	const std::array<pbd::practice::frames::result, 2>& frame_results() noexcept
	{
		return frame_data.tracker.latest;
	}
	const std::array<pbd::practice::frames::calculated, 2>& frame_calculated() noexcept
	{
		return frame_data.calculator.displayed();
	}
	const std::array<pbd::practice::reference::result, 2>& frame_references() noexcept
	{
		return frame_data.references;
	}
	std::optional<wakeup_view> read_wakeup(unsigned side) noexcept
	{
		if (!supported() || !pbd::practice::requested() ||
			!pbd::practice::practice_fight(word(pbd::supported_game::game_mode_address), word(pbd::supported_game::scene_address), word(game_address::pending_phase)))
			return {};
		return pbd::practice::dummy_read_wakeup(side, word, halfword);
	}
	std::optional<pbd::practice::throw_escape_view> read_throw_escape() noexcept
	{
		if (!supported() || !pbd::practice::requested() ||
			!pbd::practice::practice_fight(word(pbd::supported_game::game_mode_address), word(pbd::supported_game::scene_address), word(game_address::pending_phase)) ||
			word(frame_actors[0] + 0x5c) != frame_actors[1] || word(frame_actors[1] + 0x5c) != frame_actors[0])
			return {};
		const u32 actor = frame_actors[1], allocation = word(actor + 0xc4);
		// The thrown fighter's half of a throw runs from the thrower's loaded move bank.
		if (!frame_allocation(actor, allocation) && !frame_allocation(frame_actors[0], allocation))
			return {};
		// The break the open escape command asks for, and the break input taken.
		constexpr u32 escape_wanted = 0x192, escape_given = 0x204;
		const u32 wanted = byte(actor + escape_wanted), given = byte(actor + escape_given);
		if (wanted < 1 || wanted > 3 || given == ~0u)
			return {};
		return pbd::practice::throw_escape_view{allocation, wanted, given};
	}
	void getup_guard(guard_owner& owner, u32 chosen_action, bool movement, bool recording) noexcept
	{
		owner.bind_callbacks();
		auto& guards = owner.get();
		if (recording || guards.recording.active)
			guards.recording.boundary(recording, recording_guard_view(), [](unsigned field, u32 value)
				{
					return write_guard(frame_actors[0], field, value);
				});
		guards.movement = movement;
		if (movement)
			remove_guard(frame_actors[1]);
		const auto now = read_wakeup();
		const bool down = now && (now->knocked_down || now->on_floor), standing = !now || now->standing;
		// The guard comes with each move the get-up enters; the commit callback in frame_event removes it there. This boundary
		// removes what a move property brought during the last frame, and the stance the get-up's last frame entered.
		if (guards.getup.boundary(down, standing, chosen_action, static_cast<u64>(Emu.GetEmulationIdentifier()), now ? now->counter : 0) && now)
			remove_guard(frame_actors[1]);
	}
	std::span<const pbd::practice::frames::event> frame_events() noexcept
	{
		return {frame_data.observations.data(), frame_data.observation_count};
	}
	void frame_events_clear() noexcept
	{
		frame_data.observation_count = 0;
	}
	struct frame_step
	{
		ppu_thread& ppu;
		u32 address, counter, actor;
		unsigned side;
		const std::shared_ptr<pbd::practice::dummy_move::runtime> moves = pbd::practice::dummy_move::session_bank::receiver();
		u32 move = 0, opponent = 0, cursor = 0, direction = 0;
		void contact()
		{
			// The later application call, not the preceding classification call, counts the contact once.
			if (ppu.lr != 0x18490)
				return;
			const u32 record = static_cast<u32>(ppu.gpr[4]);
			if (record != actor + 0x530 && record != actor + 0x580)
				return;
			if (word(record) != frame_actors[1 - side])
				return;
			const u32 flags = static_cast<u32>(ppu.gpr[9]);
			frame_data.observe(address, side, flags);
			const auto kind = word(actor + 0x48) != 0            ? pbd::practice::frames::contact::unavailable :
			                  (flags & 0xf0000000) == 0xc0000000 ? pbd::practice::frames::contact::block :
			                  (flags & 0xf0000000) == 0x90000000 ? pbd::practice::frames::contact::hit :
			                                                       pbd::practice::frames::contact::unavailable;
			const u32 reaction = word(actor + 0x320);
			if (moves && kind != pbd::practice::frames::contact::unavailable)
				pbd::practice::dummy_move::applied_contact(*moves, counter, side, kind == pbd::practice::frames::contact::block);
			// Block and hit reactions usually come from the attacker's loaded move bank, not the defender's own.
			const u32 attacker = frame_actors[1 - side];
			const bool known = frame_allocation(actor, reaction) || frame_allocation(attacker, reaction);
			frame_data.tracker.applied_contact(1 - side, known ? reaction : 0, kind);
			// What the contact led to, from the move data: the attacker's move, the move the defender was in and the
			// reaction the game queued for it (this fighter's reaction runs from whichever bank holds it).
			pbd::practice::frames::contact_reading reading;
			if (const u32 entry = word(attacker + 0xc4); frame_allocation(attacker, entry))
				reading.attacker_level = word(entry + 0x10);
			if (const u32 entry = word(actor + 0xc4); frame_allocation(actor, entry) || frame_allocation(attacker, entry))
				reading.defender_flags = word(entry + 0x0c);
			if (known)
			{
				reading.reaction_flags = word(reaction + 0x0c);
				reading.reaction_landing = halfword(reaction + 0x28);
				reading.reaction_landed = halfword(reaction + 0x2a);
				const u32 bank = word((frame_allocation(actor, reaction) ? actor : attacker) + 0x50);
				reading.reaction_plain = pbd::move_list::actionable(bank, reaction, word, halfword).has_value();
			}
			// The level this frame's contact check (in the same call as this application) blocked or let through, read from
			// the attacker, where a move property can change it part-way through the move.
			constexpr u32 contact_level = 0x150;
			frame_data.calculator.applied_contact(1 - side, kind, counter, pbd::practice::frames::classify(kind, reading), halfword(attacker + contact_level));
			auto& observation = frame_data.tracker.latest[1 - side];
			observation.contact_flags = flags;
			observation.pending_reaction = reaction;
			observation.defender_state = word(actor + 0x48);
			// The attacker's move read again now that the contact kind is known: recovery that branches on hit, block or
			// whiff counts, read on from the cursor the contact frame reached.
			if (const u32 striker = frame_actors[1 - side], current = word(striker + 0xc4);
				kind != pbd::practice::frames::contact::unavailable && (frame_allocation(striker, current) || frame_allocation(actor, current)))
			{
				frame_data.calculator.reread(1 - side, current, pbd::move_list::readiness(word((frame_allocation(striker, current) ? striker : actor) + 0x50), current, halfword(striker + 0x96), kind, word, halfword));
			}
			return;
		}

		void preview()
		{
			// The resolver's return after every queue field has been prepared: +320 is the target, +30E its execution
			// cursor and +310 the adjusted entry parameter. Inspect the accepted queue; never run input predicates.
			const u32 target = word(actor + 0x320), length = halfword(move + 0x24);
			const auto& prior = frame_data.calculator.latest[side];
			const auto refuse = [&]
			{
				frame_data.calculator.clear_preview(side);
			};
			if (!prior.move || !prior.ready || !pbd::guest_code::matches({address, address + 4, address + 8, address + 12}, resolver_entry) || direction != 1 || !cursor ||
				cursor > length || length > 32767 ||
				word(actor + 0x48) != 0 || (!frame_allocation(actor, target) && !frame_allocation(opponent, target)) ||
				pbd::practice::frames::attack_window(halfword(target + 0x44), halfword(target + 0x46), halfword(target + 0x24)) ||
				pbd::practice::frames::throw_hold(word(target + 0x10)))
			{
				refuse();
				return;
			}
			const u32 execute = (std::clamp)(halfword(actor + 0x30e), cursor, length);
			if (u64{counter} + execute - cursor > 0xffffffffu)
			{
				refuse();
				return;
			}
			if (static_cast<s64>(u64{counter} + execute - cursor) >= *prior.ready)
			{
				refuse();
				return;
			}
			const u32 bank = word((frame_allocation(actor, target) ? actor : opponent) + 0x50);
			const auto queued = pbd::move_list::queued_readiness(bank, target, execute, halfword(actor + 0x310),
				prior.outcome, word, halfword);
			if (!queued)
			{
				refuse();
				return;
			}
			frame_data.observe(address, side, 0, execute, queued->cursor, target);
			frame_data.calculator.preview_cancel(side, move, target, counter, counter + execute - cursor, queued->cursor, queued->readiness);
			return;
		}

		void recovery()
		{
			// The resolver's chosen terminal gives the dummy's first actionable frame before it comes, without calling
			// a mutating predicate.
			if (!moves || !pbd::practice::dummy_move::observing_dummy(*moves) || !pbd::guest_code::matches({address, address + 4, address + 8, address + 12}, recovery_read) ||
				direction != 1 || cursor > 32767 || word(actor + 0x48) != 0)
				return;
			const u32 command = static_cast<u32>(ppu.gpr[30]);
			if ((!frame_command(actor, command) && !frame_command(opponent, command)) || halfword(command) != 0x8000 || halfword(command + 8) != 0x8001)
				return;
			const u32 first = halfword(command + 0x10), last = halfword(command + 0x12);
			if (first && first <= last && first <= 32767)
				pbd::practice::dummy_move::recovery(*moves, counter, side, cursor, first);
			return;
		}

		void terminal()
		{
			const u32 command = static_cast<u32>(ppu.gpr[30]);
			if ((!frame_command(actor, command) && !frame_command(opponent, command)) || halfword(command) != 0x8000)
			{
				frame_reset();
				return;
			}
			const u32 first = halfword(command + 0x10), last = halfword(command + 0x12);
			if (first > last || direction != 1 || cursor > 32767)
				return;
			frame_data.observe(address, side, 0, first, last, halfword(command + 8));
			// Only the standing neutral terminal is admitted. Floor and other terminal states need different action rules.
			if (halfword(command + 8) != 0x8001 || word(actor + 0x48) != 0)
			{
				frame_data.windows[side] = {};
				frame_data.tracker.reject_recovery(side, move);
				return;
			}
			frame_data.windows[side] = {move, first, last};
			if (moves)
				pbd::practice::dummy_move::recovery(*moves, counter, side, cursor, first);
			// Earlier calls buffer an attack for the terminal frame; they do not end recovery yet.
			if (cursor >= first && cursor <= last)
				frame_data.tracker.actionable(side, move, cursor);
		}

		void transition()
		{
			frame_data.observe(address, side);
			// The stock transition has passed its gates and is about to replace the old animation cursor with 1.
			const auto previous = frame_data.windows[side];
			if (previous.move == move && direction == 1 && cursor >= previous.start && cursor <= previous.end &&
				word(actor + 0x48) == 0)
				frame_data.tracker.actionable(side, move, cursor);
		}

		void commit()
		{
			if (move != static_cast<u32>(ppu.gpr[7]))
			{
				frame_reset();
				return;
			}
			frame_data.observe(address, side);
			frame_data.windows[side] = {};
			const u32 hit_level = word(move + 0x10);
			if (hit_level == ~0u)
			{
				frame_reset();
				return;
			}
			// An attack has an attack window; jumps, dashes, sways, rolls and plain crouches carry a hit level too. The
			// thrower's half of a connected throw has none but is read from its level, and starts its own result like any other attack.
			const bool attack = pbd::practice::frames::attack_window(halfword(move + 0x44), halfword(move + 0x46), halfword(move + 0x24)) ||
			                    pbd::practice::frames::throw_hold(hit_level);
			if (attack)
			{
				const u32 bank = word(actor + 0x50);
				frame_data.references[side] = cursor == 1 && direction == 1 ?
				                                  pbd::move_list::read_timing(bank, move, word, halfword) :
				                                  pbd::practice::reference::result{};
			}
			// Reactions run from the attacker's bank, so the bank holding the move gives its timing whichever fighter runs it.
			// A reaction is read as one (a stun only for it, its own inputs not counted).
			const u32 move_bank = word((frame_allocation(actor, move) ? actor : opponent) + 0x50);
			const auto first_active = direction == 1 ? pbd::practice::frames::startup(halfword(move + 0x44), halfword(move + 0x46), halfword(move + 0x24), attack) : std::nullopt;
			const u32 flags = word(move + 0x0c);
			const auto readiness = pbd::move_list::readiness(move_bank, move, cursor, pbd::practice::frames::contact::unavailable, word, halfword,
				frame_data.calculator.reacting(side, counter));
			bool windup = (flags & 0x8000) && (flags & pbd::practice::frames::down_flags) != pbd::practice::frames::down_flags;
			// Some windups are still grounded. Their automatic path identifies the later attack without treating a stance's
			// optional attack inputs as part of the move.
			if (!attack && readiness)
				for (u32 index = 0; index < readiness->path_count && index < readiness->path.size(); ++index)
				{
					const u32 next = readiness->path[index];
					windup = windup || pbd::practice::frames::attack_window(halfword(next + 0x44), halfword(next + 0x46), halfword(next + 0x24));
				}
			frame_data.calculator.commit_reading(side, move, counter, cursor, readiness,
				attack,
				attack && halfword(move + 0x46) ? std::optional<u32>(halfword(move + 0x46)) : std::nullopt, first_active,
				(flags & pbd::practice::frames::wall_flag) != 0,
				direction == 1 && windup);
			if (pbd::practice::frames::throw_hold(hit_level))
				frame_data.calculator.throw_connected(side);
			if (moves)
				pbd::practice::dummy_move::committed(*moves, side, counter, move);
			frame_data.tracker.commit(side, move, cursor == 1 ? pbd::practice::frames::startup(halfword(move + 0x44), halfword(move + 0x46), halfword(move + 0x24), attack) : std::nullopt,
				attack, attack && frame_data.references[side].recovery ? std::optional<u32>(halfword(move + 0x46)) : std::nullopt);
			if (frame_data.tracker.latest[side].move == frame_data.calculator.latest[side].move)
				frame_data.tracker.latest[side].startup = frame_data.calculator.latest[side].startup;
		}

		void observe_move()
		{
			move = word(actor + 0xc4);
			// A block or hit reaction runs the attacker's move, so its allocation may belong to either fighter's bank.
			opponent = frame_actors[1 - side];
			if (!frame_allocation(actor, move) && !frame_allocation(opponent, move))
			{
				frame_reset();
				return;
			}
			cursor = halfword(actor + 0x96);
			direction = halfword(actor + 0x146);

			if (address == 0xf0600)
			{
				preview();
				return;
			}
			if (address == 0xf0764)
			{
				recovery();
				return;
			}
			if (address == 0xf07a4)
				terminal();
			else if (address == 0xf2c84)
				transition();
			else
				commit();
		}
	};

	void frame_event(ppu_thread& ppu, u32 address) noexcept
	{
		if ((address != 0xf0600 && address != 0xf26f4 && address != 0xf2c84 && address != 0xf0764 && address != 0xf07a4 && address != 0x16d9c) || (!pbd::practice::requested() && !pbd::replay_viewer::requested()) ||
			ppu.id != pbd::supported_game::main_ppu_id || get_current_cpu_thread() != &ppu || !supported() || in_native_call())
			return;
		try
		{
			const u32 mode = word(pbd::supported_game::game_mode_address), scene = word(pbd::supported_game::scene_address), phase = word(game_address::pending_phase);
			const bool practice = pbd::practice::practice_fight(mode, scene, phase);
			if (!practice && !(pbd::replay_viewer::requested() && pbd::replay_viewer::combat_fight(mode, scene, phase)))
				return;
			if (word(frame_actors[0] + 0x5c) != frame_actors[1] || word(frame_actors[1] + 0x5c) != frame_actors[0] ||
				!pbd::guest_code::matches(frame_code))
			{
				frame_reset();
				return;
			}
			const u32 counter = word(game_address::battle_counter);
			if (counter == ~0u)
			{
				frame_reset();
				return;
			}
			frame_boundary(counter, true);
			const u32 actor = static_cast<u32>(ppu.gpr[address == 0x16d9c ? 3 : 31]);
			if (actor != frame_actors[0] && actor != frame_actors[1])
				return;
			const unsigned side = actor == frame_actors[0] ? 0 : 1;
			// Removes the guard a get-up move brings, after the commit and before this frame's contact check.
			if (address == 0xf26f4 && practice)
			{
				const auto guards = guard_owner::receiver();
				if (guards && side == 0 && guards->recording.active)
					guards->recording.entered(recording_guard_view(), [](unsigned field, u32 value)
						{
							return write_guard(frame_actors[0], field, value);
						});
				else if (guards && side == 1 && (guards->movement || guards->getup.entered(static_cast<u64>(Emu.GetEmulationIdentifier()), counter)))
					remove_guard(actor);
			}
			frame_step step{ppu, address, counter, actor, side};
			if (address == 0x16d9c)
				step.contact();
			else
				step.observe_move();
		}
		catch (...)
		{
			frame_reset();
		}
	}
	bool start_models_match(const std::array<u32, 2>& rows) noexcept
	{
		if (!supported() || word(game_address::actor_pointers[0]) != frame_actors[0] || word(game_address::actor_pointers[1]) != frame_actors[1])
			return false;
		for (u32 side = 0; side < 2; ++side)
		{
			const u32 actor = frame_actors[side];
			if (rows[side] >= 85 || halfword(actor + 0x42) != rows[side] || word(actor + 0x5c) != frame_actors[1 - side] ||
				!frame_allocation(actor, word(actor + 0xc4)))
				return false;
		}
		return true;
	}

} // namespace pbd::practice::native
