#include "stdafx.h"
#include "Emu/PBD/emulator/practice/pbd_practice_native.h"
#include "Emu/PBD/emulator/practice/pbd_practice_frame_observer.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"
#include "Emu/PBD/core/practice/pbd_move_data.h"
#include "Emu/PBD/core/practice/pbd_punish_recovery.h"
#include "Emu/PBD/core/practice/pbd_practice_reference.h"
#include "Emu/PBD/core/practice/pbd_practice_wakeup_reading.h"
#include "Emu/PBD/core/practice/pbd_practice_recording_guard.h"
#include "Emu/PBD/core/replay/pbd_replay_viewer_model.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "Emu/PBD/emulator/game/pbd_supported_executable.h"
#include "Emu/PBD/core/practice/pbd_move_readiness.h"
#include "Emu/PBD/core/practice/pbd_practice_presentation.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/practice/pbd_dummy_move_runtime.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/System.h"

#include <atomic>
#include <span>

LOG_CHANNEL(pbd_frame_data_log, "PBD Frame data");

namespace pbd::practice::native
{
	using pbd::guest_memory::byte;
	using pbd::guest_memory::halfword;
	using pbd::guest_memory::word;

	namespace
	{
		thread_local frame_state frame_data;
		constexpr std::array<u32, 2> frame_actors{game_address::actor(0), game_address::actor(1)};
		// Verify the first four words at each callback before using its frame event.
		constexpr code_digest::digest resolver_entry = code_digest::parse("8acae2da15aaeb7a3db9d9a68ad175a9f252544e3398e5415fec6c696aa64d1e");
		constexpr code_digest::digest recovery_read = code_digest::parse("94750e9716f3d5e5cc4fe3429ae5c0d9eac3a031a69edafb9155afb6b762a2a2");
		// Writes one of the three places that hold a fighter's guard: its live flags, their kept copy or the contact check's.
		bool write_guard(u32 actor, unsigned field, u32 value) noexcept
		{
			if (field == 2)
			{
				be_t<u16> half = static_cast<u16>(value);
				return pbd::guest_memory::access(actor + actor_field::contact_guard, &half, sizeof(half), true);
			}
			be_t<u32> flags = value;
			return pbd::guest_memory::access(actor + (field == 0 ? actor_field::live_flags : actor_field::kept_flags), &flags, sizeof(flags), true);
		}
		bool write_player_guard(unsigned field, u32 value) noexcept
		{
			return write_guard(frame_actors[0], field, value);
		}
		// Removes a fighter's guard the way the game removes one its Dummy Action turns off, in all three places, so the
		// guard stays off until a move or a move property brings it back.
		void remove_guard(u32 actor) noexcept
		{
			const u32 flags = word(actor + actor_field::live_flags), kept = word(actor + actor_field::kept_flags);
			const u32 guard = halfword(actor + actor_field::contact_guard);
			if (flags == ~0u || kept == ~0u || guard == ~0u || !((flags | kept | guard) & pbd::practice::guard_bits))
				return;
			pbd::practice::clear_guard({flags, kept, guard}, [actor](unsigned field, u32 value)
				{
					return write_guard(actor, field, value);
				});
		}

		bool in_practice_fight() noexcept
		{
			return supported_executable::running() && pbd::practice::requested() &&
			       pbd::practice::practice_fight(
					   word(pbd::supported_game::game_mode_address), word(pbd::supported_game::scene_address), word(game_address::pending_phase));
		}
		// Whether the two fighters are loaded and fight each other.
		bool fighters_linked() noexcept
		{
			return word(frame_actors[0] + actor_field::opponent) == frame_actors[1] && word(frame_actors[1] + actor_field::opponent) == frame_actors[0];
		}

		// The fighter's moveset when the move is one of it, otherwise 0.
		u32 moveset_with(u32 actor, u32 move) noexcept
		{
			const u32 moveset = word(actor + actor_field::moveset);
			return move_data::moveset_address(moveset) && move_data::contains(moveset, move_data::moves, move, word) ? moveset : 0;
		}
		// The moveset a fighter's move comes from, 0 when it is a move of neither. A block or hit reaction and the thrown
		// fighter's half of a throw come from the opponent's.
		u32 moveset_of(u32 actor, u32 opponent, u32 move) noexcept
		{
			const u32 own = moveset_with(actor, move);
			return own ? own : moveset_with(opponent, move);
		}
		bool has_cancel(u32 actor, u32 cancel) noexcept
		{
			const u32 moveset = word(actor + actor_field::moveset);
			return move_data::moveset_address(moveset) && move_data::is_cancel(moveset, cancel, word);
		}

		// A move's attack window and its length.
		struct attack_frames
		{
			u32 first, last, length;
			bool attacks() const noexcept
			{
				return frames::attack_window(first, last, length);
			}
		};
		attack_frames read_attack(u32 move) noexcept
		{
			return {halfword(move + move_field::attack_first), halfword(move + move_field::attack_last), halfword(move + move_field::length)};
		}

		std::optional<pbd::practice::dummy_recording_guard_view> recording_guard_view() noexcept
		{
			if (!in_practice_fight() || !fighters_linked())
				return {};
			const u32 actor = frame_actors[0], move = word(actor + actor_field::move), counter = word(game_address::battle_counter);
			const pbd::practice::guard_values flags{
				word(actor + actor_field::live_flags), word(actor + actor_field::kept_flags), halfword(actor + actor_field::contact_guard)};
			if (counter == ~0u || std::find(flags.begin(), flags.end(), ~0u) != flags.end() || !moveset_of(actor, frame_actors[1], move))
				return {};
			return pbd::practice::dummy_recording_guard_view{static_cast<u64>(Emu.GetEmulationIdentifier()), counter, move, flags};
		}
	} // namespace

	std::shared_ptr<const frame_state> frame_save() noexcept
	{
		try
		{
			return std::make_shared<frame_state>(frame_data);
		}
		catch (const std::bad_alloc&)
		{
			// A restore without a saved state starts the frame data over.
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
		frame_data = *saved;
	}
	void frame_feedback(std::array<pbd::practice::feedback, 2>& out) noexcept
	{
		const auto& displayed = frame_data.calculator.displayed();
		for (u32 side = 0; side < 2; ++side)
		{
			const auto& reading = frame_data.attacks.latest[side];
			const auto& reached = displayed[side];
			auto& shown = out[side];
			const bool current = reached.move != 0 && reached.move == reading.move;
			shown.startup = current ? reached.startup : reading.startup;
			shown.on_block = current && reached.outcome == frames::contact::block ? reached.advantage : std::nullopt;
			shown.on_hit = current && reached.outcome == frames::contact::hit ? reached.advantage : std::nullopt;
			shown.on_whiff = current && reached.contacted ? std::nullopt : current && reached.whiff ? reached.whiff :
			                                                                                          reading.on_whiff;
			shown.result_label = current && reached.contacted ? frames::label_text(reached.label) : std::string_view{};
			shown.outcome = !current || !reached.contacted            ? pbd::practice::contact::unknown :
			                reached.outcome == frames::contact::block ? pbd::practice::contact::block :
			                reached.outcome == frames::contact::hit   ? pbd::practice::contact::hit :
			                                                            pbd::practice::contact::unknown;
			// The same readiness text as the Practice panel: the label replaces the word and both numbers stay.
			try
			{
				const auto readiness = !current          ? frames::advantage_display{} :
				                       reached.contacted ? frames::advantage_text(reached, shown.result_label) :
				                                           frames::whiff_text(reached);
				shown.advantage_text = readiness.text;
				shown.advantage_marked_at = readiness.marked_at;
				shown.advantage_marked_size = readiness.marked_size;
			}
			catch (const std::bad_alloc&)
			{
				shown.advantage_text.clear();
				shown.advantage_marked_at = shown.advantage_marked_size = 0;
			}
		}
	}
	void frame_reset() noexcept
	{
		if (const auto moves = dummy_move::session_bank::receiver())
			dummy_move::reset_playback(*moves);
		frame_data.attacks.reset();
		frame_data.calculator.reset();
		frame_data.windows = {};
		frame_data.counter.reset();
	}
	void frame_boundary(u32 counter, bool valid, bool completed) noexcept
	{
		const u64 generation = static_cast<u64>(Emu.GetEmulationIdentifier());
		if (!valid || generation != frame_data.generation || (frame_data.counter && counter != *frame_data.counter && counter != *frame_data.counter + 1))
		{
			frame_reset();
			frame_data.generation = generation;
		}
		if (valid)
		{
			std::array<bool, 2> guards{};
			for (unsigned side = 0; side < frame_actors.size(); ++side)
			{
				frame_data.calculator.check_queue(side, word(frame_actors[side] + actor_field::move), word(frame_actors[side] + actor_field::queued_move));
				if (completed)
				{
					const u32 guard = byte(frame_actors[side] + actor_field::reaction_guard);
					guards[side] = (guard && guard != ~0u) || frames::guarding(word(frame_actors[side] + actor_field::live_flags));
				}
			}
			frame_data.attacks.boundary(counter);
			frame_data.calculator.boundary(counter, guards);
			frame_data.counter = counter;
		}
	}
	const std::array<frames::attack_result, 2>& frame_attacks() noexcept
	{
		return frame_data.attacks.latest;
	}
	const std::array<frames::calculated, 2>& frame_calculated() noexcept
	{
		return frame_data.calculator.displayed();
	}
	const frames::calculator& frame_contacts() noexcept
	{
		return frame_data.calculator;
	}
	std::optional<wakeup_view> read_wakeup(unsigned side) noexcept
	{
		if (!in_practice_fight())
			return {};
		return pbd::practice::dummy_read_wakeup(side, word, halfword);
	}
	std::optional<pbd::practice::throw_escape_view> read_throw_escape() noexcept
	{
		if (!in_practice_fight() || !fighters_linked())
			return {};
		const u32 actor = frame_actors[1], move = word(actor + actor_field::move);
		if (!moveset_of(actor, frame_actors[0], move))
			return {};
		const u32 wanted = byte(actor + actor_field::escape_wanted), given = byte(actor + actor_field::escape_latch);
		if (wanted < 1 || wanted > 3 || given == ~0u)
			return {};
		return pbd::practice::throw_escape_view{move, wanted, given};
	}
	void getup_guard(guard_owner& owner, u32 chosen_action, bool movement, bool recording) noexcept
	{
		owner.bind_callbacks();
		auto& guards = owner.get();
		if (recording || guards.recording.active)
			guards.recording.boundary(recording, recording_guard_view(), write_player_guard);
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
	namespace
	{
		// One event of the move code: the fighter it is about and what that fighter is doing.
		struct frame_step
		{
			ppu_thread& ppu;
			u32 address, counter, actor;
			unsigned side;
			bool practice;
			const u32 opponent = frame_actors[1 - side];
			const std::shared_ptr<dummy_move::runtime> moves = dummy_move::session_bank::receiver();
			// The move the fighter runs, the moveset it comes from, and the frame it has reached in it. contact() reads none of
			// them.
			u32 move = 0, moveset = 0, cursor = 0, direction = 0;

			void contact()
			{
				// The later application call, not the preceding classification call, counts the contact once.
				if (ppu.lr != frame_site::contact_applied)
					return;
				const u32 record = static_cast<u32>(ppu.gpr[4]), records = actor + actor_field::hit_contacts;
				if ((record != records && record != records + actor_field::hit_contact_bytes) || word(record) != opponent)
					return;
				const u32 flags = static_cast<u32>(ppu.gpr[9]);
				const auto kind = punish::applied_kind(word(actor + actor_field::state), flags);
				const u32 reaction = word(actor + actor_field::queued_move);
				if (moves && kind != frames::contact::unavailable)
					dummy_move::applied_contact(*moves, counter, side, kind == frames::contact::block);
				const u32 reaction_moveset = moveset_of(actor, opponent, reaction);
				frame_data.attacks.applied_contact(1 - side);
				// Read before the reaction starts, which clears it.
				const u32 guard = frames::guarding(word(actor + actor_field::live_flags)) ? 1 : byte(actor + actor_field::reaction_guard);
				const bool blockable = kind == frames::contact::hit && guard && guard != ~0u;
				// The level this frame's contact check (in the same call as this application) blocked or let through, read from
				// the attacker, where a move property can change it part-way through the move.
				const auto reading = read_contact(reaction, reaction_moveset);
				if (practice)
					observe_punish(kind, guard, reading);
				frame_data.calculator.applied_contact(1 - side, kind, counter, frames::classify(kind, reading),
					halfword(opponent + actor_field::contact_level), blockable,
					kind != frames::contact::block && !frames::throw_hold(reading.attacker_level) &&
						frames::on_floor(reading.defender_flags, word(actor + actor_field::live_flags)));
				if (kind != frames::contact::unavailable)
					reread_attacker(kind);
			}

			// This event's actor is the victim. The hit is already accepted, but its reaction has not committed yet.
			void observe_punish(frames::contact kind, u32 guard, const frames::contact_reading& reading) const
			{
				const auto display = punish_owner::receiver();
				if (!display || display->generation != frame_data.generation)
					return;
				if (frames::throw_hold(reading.attacker_level))
					return;
				if (!side)
				{
					display->word.dummy_contact(counter, kind);
					display->dummy.player_contact(counter, frame_data.calculator.latest[0], {});
					return;
				}
				display->dummy.dummy_contact(counter, kind);
				punish::popup::recovery before{};
				if (kind == frames::contact::hit && !guard && guest_code::matches(frame_site::punish_code))
					before = punish::read_recovery(frame_data.calculator, reading, word, halfword, byte);
				display->word.player_contact(counter, frame_data.calculator.displayed()[1], before);
			}

			// What the contact led to, from the move data: the attacker's move, the move the defender was in and the reaction the
			// game queued for it.
			frames::contact_reading read_contact(u32 reaction, u32 reaction_moveset) const
			{
				frames::contact_reading reading;
				if (const u32 attack = word(opponent + actor_field::move); moveset_with(opponent, attack))
					reading.attacker_level = pbd::guest_memory::read<u32>(attack + move_field::hit_level).value_or(0);
				if (const u32 before = word(actor + actor_field::move); moveset_of(actor, opponent, before))
					reading.defender_flags = pbd::guest_memory::read<u32>(before + move_field::flags).value_or(0);
				if (reaction_moveset)
				{
					reading.reaction_flags = pbd::guest_memory::read<u32>(reaction + move_field::flags);
					reading.reaction_landing = halfword(reaction + move_field::landing);
					reading.reaction_landed = halfword(reaction + move_field::landed);
					reading.reaction_plain = move_list::actionable(reaction_moveset, reaction, word, halfword).has_value();
				}
				return reading;
			}

			// Reads the attacker's move again now that the contact kind is known: recovery that branches on hit, block or whiff
			// counts, read on from the cursor the contact frame reached.
			void reread_attacker(frames::contact kind) const
			{
				const u32 attack = word(opponent + actor_field::move);
				if (const u32 from = moveset_of(opponent, actor, attack))
					frame_data.calculator.reread(1 - side, attack,
						move_list::readiness(from, attack, halfword(opponent + actor_field::frame), kind, word, halfword));
			}

			// Whether the four words of code from the event's address are the ones it was written for.
			bool on_known_code(const code_digest::digest& expected) const noexcept
			{
				return guest_code::matches({address, address + 4, address + 8, address + 12}, expected);
			}

			// The resolver's return, after it has prepared every field of the queue: the queued move, its execution cursor and its
			// class word. Shows the advantage of a cancel that frees the attacker early before its move starts. False when what
			// is queued is no such cancel.
			bool preview() const
			{
				const auto& prior = frame_data.calculator.latest[side];
				if (!prior.move || !prior.ready || !on_known_code(resolver_entry))
					return false;
				const u32 length = halfword(move + move_field::length);
				if (direction != 1 || !cursor || cursor > length || length > 32767 || word(actor + actor_field::state) != 0)
					return false;
				const u32 target = word(actor + actor_field::queued_move), target_moveset = moveset_of(actor, opponent, target);
				if (!target_moveset || read_attack(target).attacks() ||
					move_list::holds_opponent(actor, opponent, target, word, halfword))
					return false;
				const u32 execute = (std::clamp)(halfword(actor + actor_field::queued_cursor), cursor, length);
				const u64 commits = u64{counter} + execute - cursor;
				if (commits > 0xffffffffu || static_cast<s64>(commits) >= *prior.ready)
					return false;
				const auto queued = move_list::queued_readiness(target_moveset, target, execute, halfword(actor + actor_field::queued_class),
					prior.outcome, word, halfword);
				if (!queued)
					return false;
				frame_data.calculator.preview_cancel(side, move, target, counter, static_cast<u32>(commits), queued->cursor, queued->readiness);
				return true;
			}

			// The last cancel of a move, which the resolver holds in r30 at the recovery and terminal events; 0 for anything else.
			u32 end_cancel() const noexcept
			{
				const u32 cancel = static_cast<u32>(ppu.gpr[30]);
				const bool known = has_cancel(actor, cancel) || has_cancel(opponent, cancel);
				return known && halfword(cancel + cancel_field::direction) == move_data::cancel_end ? cancel : 0;
			}

			// The resolver has chosen the move's end: tells the dummy its first free frame before it comes.
			void recovery() const
			{
				if (!moves || !dummy_move::observing_dummy(*moves) || !on_known_code(recovery_read))
					return;
				if (direction != 1 || cursor > 32767 || word(actor + actor_field::state) != 0)
					return;
				const u32 end = end_cancel();
				if (!end || halfword(end + cancel_field::target) != move_data::standing)
					return;
				const u32 first = halfword(end + cancel_field::first), last = halfword(end + cancel_field::last);
				if (first && first <= last && first <= 32767)
					dummy_move::recovery(*moves, counter, side, cursor, first);
			}

			void terminal() const
			{
				const u32 end = end_cancel();
				if (!end)
				{
					frame_reset();
					return;
				}
				const u32 first = halfword(end + cancel_field::first), last = halfword(end + cancel_field::last);
				if (first > last || direction != 1 || cursor > 32767)
					return;
				const u32 target = halfword(end + cancel_field::target);
				// Only an end in standing counts. On the floor and in other ends the fighter acts by different rules.
				if (target != move_data::standing || word(actor + actor_field::state) != 0)
				{
					frame_data.windows[side] = {};
					frame_data.attacks.reject_recovery(side, move);
					return;
				}
				frame_data.windows[side] = {move, first, last};
				if (moves)
					dummy_move::recovery(*moves, counter, side, cursor, first);
				// Earlier calls buffer an attack for the terminal frame; they do not end recovery yet.
				if (cursor >= first && cursor <= last)
					frame_data.attacks.actionable(side, move, cursor);
			}

			// The game has decided to leave the move and is about to replace the old animation cursor with 1.
			void transition() const
			{
				const auto window = frame_data.windows[side];
				if (window.move == move && direction == 1 && cursor >= window.start && cursor <= window.end &&
					word(actor + actor_field::state) == 0)
					frame_data.attacks.actionable(side, move, cursor);
			}

			void commit() const
			{
				if (!move_data::committed_move(actor, moveset, move, static_cast<u32>(ppu.gpr[7]), word, halfword))
				{
					frame_reset();
					return;
				}
				frame_data.windows[side] = {};
				const u32 hit_level = word(move + move_field::hit_level);
				if (hit_level == ~0u)
				{
					frame_reset();
					return;
				}
				// An attack has an attack window; jumps, dashes, sways, rolls and plain crouches carry a hit level too. The
				// thrower's half of a connected throw has none but is read from its level, and starts its own result like any
				// other attack.
				const attack_frames window = read_attack(move);
				const bool holding = move_list::holds_opponent(actor, opponent, move, word, halfword);
				const bool attack = window.attacks() || holding;
				const bool fixed_recovery = attack && cursor == 1 && direction == 1 &&
				                            reference::has_recovery(word(actor + actor_field::moveset), move, word, halfword);
				const auto startup = frames::startup(window.first, window.last, window.length, attack);
				const auto last_active = attack && window.last ? std::optional<u32>(window.last) : std::nullopt;
				// A reaction is read as one (a stun only for it, its own inputs not counted).
				const bool reacting = frame_data.calculator.reacting(side, counter);
				const auto readiness = move_list::readiness(moveset, move, cursor, frames::contact::unavailable, word, halfword, reacting);
				const u32 flags = word(move + move_field::flags);
				const bool own = frames::own_motion(reacting, cursor, direction, holding, moveset == word(actor + actor_field::moveset),
					word(actor + actor_field::state), flags);
				auto display = practice ? punish_owner::receiver() : nullptr;
				if (display && display->generation != frame_data.generation)
					display.reset();
				if (display)
				{
					auto& mine = side ? display->dummy : display->word;
					auto& other = side ? display->word : display->dummy;
					const auto forced = !own && readiness ? std::optional<u32>(counter - cursor + readiness->free) : std::nullopt;
					other.commit(counter, own && startup ? move : 0, frame_data.calculator.latest[side], forced);
					if (own)
						mine.acts();
				}
				frame_data.calculator.commit_reading(side, move, counter, cursor, readiness, attack, last_active,
					direction == 1 ? startup : std::nullopt, (flags & frames::wall_flag) != 0,
					direction == 1 && winds_up(flags, attack, readiness), own);
				if (holding)
				{
					frame_data.calculator.throw_connected(side);
					if (display)
						punish::popup::holds(side ? display->dummy : display->word, side ? display->word : display->dummy, counter,
							frame_data.calculator.latest[1 - side]);
				}
				if (moves)
					dummy_move::committed(*moves, side, counter, move);
				frame_data.attacks.commit(side, move, cursor == 1 ? startup : std::nullopt, attack,
					fixed_recovery ? last_active : std::nullopt);
				if (frame_data.attacks.latest[side].move == frame_data.calculator.latest[side].move)
					frame_data.attacks.latest[side].startup = frame_data.calculator.latest[side].startup;
			}

			// Whether the move is the start of an attack that a later move carries out. Some windups are still grounded: their
			// automatic path identifies the later attack without treating a stance's optional attack inputs as part of the move.
			static bool winds_up(u32 flags, bool attack, const std::optional<frames::readiness_reading>& readiness)
			{
				if ((flags & frames::airborne_flag) && !frames::knocked_down(flags))
					return true;
				if (attack || !readiness)
					return false;
				const auto path = std::span(readiness->path).first((std::min<std::size_t>)(readiness->path_count, readiness->path.size()));
				return std::any_of(path.begin(), path.end(), [](u32 next)
					{
						return read_attack(next).attacks();
					});
			}

			void move_event()
			{
				move = word(actor + actor_field::move);
				moveset = moveset_of(actor, opponent, move);
				if (!moveset)
				{
					frame_reset();
					return;
				}
				cursor = halfword(actor + actor_field::frame);
				direction = halfword(actor + actor_field::frame_direction);
				switch (address)
				{
				case frame_site::preview:
					if (!preview())
						frame_data.calculator.clear_preview(side);
					return;
				case frame_site::recovery: return recovery();
				case frame_site::terminal: return terminal();
				case frame_site::transition: return transition();
				default: return commit();
				}
			}
		};

		// Removes the guard a get-up move brings, after the commit and before this frame's contact check.
		void remove_entered_guard(unsigned side, u32 counter)
		{
			const auto guards = guard_owner::receiver();
			if (!guards)
				return;
			if (side == 0)
			{
				if (guards->recording.active)
					guards->recording.entered(recording_guard_view(), write_player_guard);
			}
			else if (guards->movement || guards->getup.entered(static_cast<u64>(Emu.GetEmulationIdentifier()), counter))
				remove_guard(frame_actors[1]);
		}
	} // namespace

	void frame_event(ppu_thread& ppu, u32 address) noexcept
	{
		if (std::find(frame_site::all.begin(), frame_site::all.end(), address) == frame_site::all.end() ||
			(!pbd::practice::requested() && !pbd::replay_viewer::requested()) ||
			ppu.id != pbd::supported_game::main_ppu_id || get_current_cpu_thread() != &ppu || !supported_executable::running() || in_native_call())
			return;
		try
		{
			const u32 mode = word(pbd::supported_game::game_mode_address);
			const u32 scene = word(pbd::supported_game::scene_address);
			const u32 phase = word(game_address::pending_phase);
			const bool practice = pbd::practice::practice_fight(mode, scene, phase);
			if (!practice && !(pbd::replay_viewer::requested() && pbd::replay_viewer::combat_fight(mode, scene, phase)))
				return;
			const bool readable = fighters_linked() && pbd::guest_code::matches(frame_site::code);
			const u32 counter = readable ? word(game_address::battle_counter) : ~0u;
			if (counter == ~0u)
			{
				frame_reset();
				return;
			}
			frame_boundary(counter, true, false);
			const u32 actor = static_cast<u32>(ppu.gpr[address == frame_site::contact ? 3 : 31]);
			if (actor != frame_actors[0] && actor != frame_actors[1])
				return;
			const unsigned side = actor == frame_actors[0] ? 0 : 1;
			if (address == frame_site::commit && practice)
				remove_entered_guard(side, counter);
			frame_step step{ppu, address, counter, actor, side, practice};
			if (address == frame_site::contact)
				step.contact();
			else
				step.move_event();
		}
		catch (...)
		{
			// The frame data starts over and the fight is unaffected. This runs every frame, so only the first failure is
			// logged.
			frame_reset();
			static std::atomic<bool> logged{false};
			if (!logged.exchange(true))
				pbd_frame_data_log.error("Frame data reset: %s", pbd::current_exception_text());
		}
	}
	bool start_models_match(const std::array<u32, 2>& rows) noexcept
	{
		if (!supported_executable::running() || word(game_address::actor_pointers[0]) != frame_actors[0] ||
			word(game_address::actor_pointers[1]) != frame_actors[1])
			return false;
		for (u32 side = 0; side < 2; ++side)
		{
			const u32 actor = frame_actors[side];
			if (rows[side] > supported_game::max_character_row || halfword(actor + actor_field::row) != rows[side] ||
				word(actor + actor_field::opponent) != frame_actors[1 - side] || !moveset_with(actor, word(actor + actor_field::move)))
				return false;
		}
		return true;
	}

} // namespace pbd::practice::native
