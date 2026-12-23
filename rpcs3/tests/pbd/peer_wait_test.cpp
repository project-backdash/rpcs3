#include "pbd_test.h"

#ifdef _WIN32
#include <winsock2.h>
#endif

#include "lobby_set_driver_model.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/peer/pbd_peer_boundary_steps.h"
#include "Emu/PBD/core/peer/pbd_peer_diagnostics.h"
#include "Emu/PBD/core/peer/pbd_confirmed_hash.h"
#include "Emu/PBD/core/session/pbd_setup_digest.h"
#include "Emu/PBD/emulator/peer/pbd_peer_poll.h"
#include "Emu/PBD/emulator/peer/pbd_peer_receiver.h"
#include "Emu/PBD/emulator/match/pbd_spectator_boundary_steps.h"
#include "Emu/PBD/core/display/pbd_settings_runtime.h"
#include "Emu/emu_callbacks.h"
#include "Emu/PBD/core/practice/pbd_practice_display_model.h"
#include "Emu/PBD/core/session/pbd_stop_request.h"
#include "Emu/PBD/emulator/replay/pbd_replay_standby.h"
#include "Emu/PBD/emulator/session/pbd_session_record_writer.h"
#include <fstream>
#include <functional>
#include <optional>
#include <vector>

namespace pbd::test
{
	// The guest pages that hold the scene, the pending phase and the round call's counter, zeroed and writable.
	struct round_call_memory
	{
		static constexpr u32 scene = 0x1008f070, counter = 0x1008f0f0, pending = 0x10093230;

		round_call_memory()
		{
			Emu.SetTestMode();
			vm::init();
			for (const u32 base : {0x10080000u, 0x10090000u})
			{
				check(vm::map(base, 0x10000, vm::block_size_64k));
				check(vm::falloc(base, 0x10000));
			}
		}

		~round_call_memory()
		{
			vm::close();
		}
	};

	// Uses the emulator's test mode with an unstarted PPU and real session/channel state; no transport workers run.
	struct peer_wait_fixture
	{
		replay_pacing::channel pacing;
		rollback_session runtime;
		std::unique_ptr<ppu_thread> owner;
		u32 pc = rollback_session::pcs[0];
		bool saved_window_close = session_mode::window_closed_by_player();

		// The player's volume as a test found it, put back when the test ends: a session's end restores the volume it muted.
		struct restore_volume
		{
			int configured = static_cast<int>(g_cfg.audio.volume.get());
			int player;
			bool muted;

			restore_volume()
			{
				auto& state = pbd::player_volume::state();
				std::lock_guard lock(state.mutex);
				player = state.player;
				muted = state.muted;
			}
			~restore_volume()
			{
				auto& state = pbd::player_volume::state();
				std::lock_guard lock(state.mutex);
				state.player = player;
				state.muted = muted;
				g_cfg.audio.volume.set(configured);
			}
		};

		explicit peer_wait_fixture(const std::filesystem::path& directory)
		{
			Emu.SetTestMode();
			struct construction_id
			{
				u32 previous = std::exchange(id_manager::g_id, ppu_thread::id_base);
				~construction_id()
				{
					id_manager::g_id = previous;
				}
			} identity;
			owner = std::make_unique<ppu_thread>(ppu_thread_params{}, "peer-wait-test", 100);
			runtime.m_engine = std::make_unique<session_runtime::rollback_engine>(pacing, configuration::current());
			runtime.m_match = std::make_unique<session_runtime::peer_match>();
			runtime.m_spectator = std::make_unique<session_runtime::spectator_state>();
			runtime.m_playback = std::make_unique<session_runtime::replay_playback>();
			runtime.m_practice = std::make_unique<session_runtime::practice_state>();
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			engine.origin = session_clock::now();
			engine.input_sequence.resize(2);
			engine.history.extend(engine.extent(), playback.match_replay.requested);
			engine.history.peer_remote_arrival.fill(-1);
			match.peer.enabled = true;
			engine.session.enabled = true;
			match.peer.phase_delay = false;
			match.peer.link.auth.retire();
			match.peer.window_begin = 10;
			match.lobby.channel = std::make_unique<set_channel::channel>(directory, lobby_test_state::identity());
			match.lobby.set = std::make_unique<lobby_set::driver>(*match.lobby.channel,
				[](const std::vector<std::uint8_t>&)
				{
					return std::string(64, 'a');
				});
			runtime.m_engine->active.store(true);
			engine.in_callback.store(true);
		}

		~peer_wait_fixture()
		{
			runtime.m_engine->in_callback.store(false);
			runtime.m_match->peer.rx.stop.store(true);
			runtime = thread_state::finished;
			// An unfinished fixture has no presentation to finalize.
			runtime.m_finalized = true;
			runtime.m_practice.reset();
			runtime.m_playback.reset();
			runtime.m_spectator.reset();
			runtime.m_match.reset();
			runtime.m_engine.reset();
			session_mode::detail::window.closed_by_player.store(saved_window_close);
		}

		std::jthread deadline()
		{
			// Bound a broken cancellation or recovery path without changing the production wait's clock or lease.
			return std::jthread([this](std::stop_token stop)
				{
					const auto until = session_clock::now() + std::chrono::seconds(2);
					while (!stop.stop_requested() && session_clock::now() < until)
						std::this_thread::sleep_for(std::chrono::milliseconds(1));
					if (!stop.stop_requested())
						owner->state += cpu_flag::exit;
				});
		}

#ifdef _WIN32
		void lockstep_phase_inputs(u32 delay, u32 round_trip_us, bool rule, u32 role)
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			engine.input_sequence.resize(256);
			engine.history.extend(engine.extent(), playback.match_replay.requested);
			match.peer.role = role;
			match.peer.live.enabled = match.peer.phase_delay = true;
			match.peer.input_delay = delay;
			match.peer.rtt.ring_count = 8;
			std::fill_n(match.peer.rtt.ring.begin(), 8, round_trip_us);
			engine.throw_break.configure_peer(rule ? throw_break::setting::on : throw_break::setting::off,
				throw_break::setting::off, true, delay);
			const u32 transit = std::clamp<u32>(static_cast<u32>(std::ceil((round_trip_us / 2.0 + 8000.0) / frame_period_us)), 1, 6);
			const u32 ahead = engine.throw_break.peer_lookahead[role];
			const u32 queued = std::max(delay, ahead + transit);
			std::array<u32, 256> sent_at;
			sent_at.fill(~u32{0});
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			for (u32 index = 16; index < 64; ++index)
			{
				engine.history.entry_sampled[index] = 1;
				const u16 word = index % 2 ? 0x10 : 0x80;
				engine.history.entry_sample[index] = word;
				session_runtime::tick_dispatch tick{call, index, engine.sample_at(index)};
				tick.assign_phase_delay(true);
				check(match.peer.lock_delay == ahead + transit);
				check(match.peer.live.assigned_through == index + queued);
				check(engine.history.live_fixed[index + queued] && engine.history.live_inputs[index + queued] == word);
				check(engine.throw_break.peer_lookahead[role] == ahead && match.peer.input_delay == delay);
				peer_message::input_message packet;
				call.append_outgoing_inputs(packet, index);
				for (u32 k = 0; k < packet.count; ++k)
					sent_at[packet.inputs[k].tick] = std::min(sent_at[packet.inputs[k].tick], index);
				// The other PC's word t + L must have been sent at least one transit allowance before t.
				if (index >= 16 + queued)
					check(throw_break::lookahead_arrived(engine.sample_at(index - 1).throw_break[1 - role], index, ahead,
						[&](u32 source)
						{
							return sent_at[source] <= index - transit;
						}));
			}
			const u32 fixed_through = match.peer.live.assigned_through;
			for (u32 index = 64; index <= fixed_through; ++index)
			{
				const u16 fixed = engine.history.live_inputs[index];
				engine.history.entry_sampled[index] = 1;
				engine.history.entry_sample[index] = 0;
				session_runtime::tick_dispatch tick{call, index, engine.sample_at(index)};
				tick.assign_phase_delay(false);
				check(engine.history.live_inputs[index] == fixed);
			}
			check(match.peer.input_delay == delay && engine.throw_break.peer_lookahead[role] == ahead);
		}

		// One break between two rounds as a live set runs it, through the input choice of every boundary: the end of a
		// fight, the knockout and what follows in lockstep, the round call the game counts through, and the next fight.
		struct round_break
		{
			u32 delay = 0, round_trip_us = 43000, role = 0;
			bool call_seen = true; // the game's round call is readable
			u32 call_early = 0;    // the round call's count ends this many boundaries before the fight
			bool rule = false;     // the throw-break rule is on, so the seat's lookahead is its floor
			bool locked = false;   // a Ranked set: its delay never changes
		};

		static constexpr u32 break_first = 16, break_knockout = 40, break_lockstep = 43, break_fight = 280, break_end = 330;
		static constexpr u16 punch = 0x0010, kick = 0x0020, skip = 0x0040, hold = 0x0080, tap = 0x0100, back = 0x8000;

		// The pad at each boundary. `lead` is the lockstep lead, which places the presses around the round's first tick.
		static u16 break_sample(u32 b, u32 lead)
		{
			u16 word = 0;
			if (b < 36)
				word |= b % 3 == 0 ? punch : b % 3 == 1 ? hold :
				                                          0;
			if (b >= 36 && b <= 60)
				word |= punch; // held through the knockout
			if (b == 80 || (b >= 90 && b <= 95) || b == 100 || b == 101)
				word |= skip; // a tap, a hold and a second press, as a player skips the replay
			if (b >= 120 && b < 300)
				word |= back;
			if (b >= 270 && b + lead < break_fight)
				word |= hold | tap; // held until the last boundary whose sample still has a tick before the fight
			if ((b + lead >= break_fight && b <= 285) || (b >= 288 && b < 300))
				word |= kick; // down inside the dropped boundaries and held into the fight, then pressed again
			if (b >= break_fight && b <= 283)
				word |= hold; // released inside the dropped boundaries, down again at the first fight tick and held
			if (b == break_fight)
				word |= tap; // the same, for one boundary only
			if (b >= 300 && b < 310)
				word |= b % 2 ? punch : 0;
			return word;
		}

		void play_round_break(const round_break& set, u32 next_delay = ~u32{0})
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			engine.input_sequence.resize(1024);
			engine.history.extend(engine.extent(), playback.match_replay.requested);
			match.peer.role = set.role;
			match.peer.live.enabled = match.peer.phase_delay = true;
			match.peer.input_delay = set.delay;
			match.peer.delay = 2;
			match.peer.predict_fight_start = false; // a live set names no fight start
			engine.round_lifecycle = true;
			match.peer.rtt.ring_count = 8;
			std::fill_n(match.peer.rtt.ring.begin(), 8, set.round_trip_us);
			engine.throw_break.configure_peer(set.rule ? throw_break::setting::on : throw_break::setting::off, throw_break::setting::off, true, set.delay);
			session_runtime::refresh_delay_floor(match.peer, engine.throw_break);
			match.peer.delay_locked = match.peer.delay_choice.locked = set.locked;
			// The delay the round call applies: never below the floor, and none in a locked set.
			const u32 next = next_delay > 3 ? next_delay : set.locked ? set.delay :
			                                                            std::max(next_delay, match.peer.delay_choice.floor);
			const u32 transit = std::clamp<u32>(static_cast<u32>(std::ceil((set.round_trip_us / 2.0 + 8000.0) / frame_period_us)), 1, 6);
			const u32 lead = std::max(set.delay, engine.throw_break.peer_lookahead[set.role] + transit);
			const u32 called = break_fight - set.call_early; // the tick the round call counts to
			std::vector<u16> ran(break_end), sent_word(1024);
			std::vector<u32> sent_at(1024, ~u32{0});
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			engine.last_fight_index = break_first - 1;
			for (u32 index = break_first; index < break_end; ++index)
			{
				// What the game holds when this boundary is entered: the round call counts one per update and the update that
				// reads 169 is the first of the fight.
				if (next_delay <= 3 && index == break_knockout)
					match.peer.delay_choice.pending = next_delay + 1;
				const bool fighting = index <= break_knockout || index >= break_fight;
				const bool counting = set.call_seen && index + 169 >= called && index < break_fight;
				vm::write32(round_call_memory::scene, 17);
				vm::write32(round_call_memory::pending, fighting ? 5 : counting ? 4 :
																				  3);
				vm::write32(round_call_memory::counter, counting || (set.call_seen && fighting) ? index + 169 - called : 0);
				engine.match_at(index) = 1;
				engine.next_index = index;
				engine.history.entry_sampled[index] = 1;
				engine.history.entry_sample[index] = break_sample(index, lead);
				auto& row = engine.sample_at(index);
				row.entry_seen = true;
				call.choose_peer_input(index, row);
				ran[index] = row.raw[set.role];
				// The tick record: a boundary entered after a fight update is a fight boundary.
				if (index <= break_knockout || index > break_fight)
					engine.last_fight_index = index;
				session_runtime::tick_dispatch tick{call, index, row};
				tick.assign_phase_delay(index < match.peer.window_begin || call.phase_lockstep(index));
				if (next_delay <= 3)
					check(match.peer.input_delay == (index + 169 < called ? set.delay : next), "the delay changes only at the round call, to an allowed value");
				peer_message::input_message packet;
				call.append_outgoing_inputs(packet, index);
				for (u32 k = 0; k < packet.count; ++k)
				{
					const u32 t = packet.inputs[k].tick;
					const u16 word = packet.inputs[k].value;
					check(sent_at[t] == ~u32{0} || sent_word[t] == word, "a word that was sent never changes");
					if (sent_at[t] == ~u32{0})
					{
						sent_at[t] = index;
						sent_word[t] = word;
					}
				}
				check(ran[index] == engine.history.live_inputs[index] && sent_at[index] != ~u32{0} && sent_word[index] == ran[index],
					"the tick runs the word the other PC was sent for it");
			}
			check(match.peer.live.entry_merged == 0 && match.peer.live.forced == 0);

			if (next_delay <= 3)
			{
				check(set.locked == (match.peer.delay_choice.pending != 0), "a locked set leaves the queued change unapplied");
				check(match.peer.live.assigned_through == break_end - 1 + next);
				return;
			}
			if (set.delay)
			{
				// A fight delay of one or more keeps its schedule: every lockstep sample has its own tick, none is dropped
				// before the round and no button is masked.
				for (u32 b = break_lockstep; b <= break_fight; ++b)
					check(ran[b + lead] == break_sample(b, lead) && sent_at[b + lead] == b);
				check(match.peer.live.predrops == 0 && match.peer.live.suppressed_values == 0);
				return;
			}
			check(match.peer.live.assigned_through == break_end - 1, "no lead is left in the fight");
			for (u32 t = break_first; t < break_lockstep; ++t)
				check(ran[t] == break_sample(t, lead) && sent_at[t] == t, "the fight runs each boundary's own sample");
			// The lead: the ticks it skips repeat the newest word, and from then on the other PC holds each word a
			// transit before the tick that needs it.
			for (u32 t = break_lockstep; t < break_lockstep + lead; ++t)
				check(ran[t] == break_sample(break_lockstep - 1, lead));
			if (!set.call_seen)
			{
				// Nothing names the round's first tick: the lead stays into the fight and leaves it without losing a change
				// of the pad.
				for (u32 t = break_lockstep + lead; t <= break_fight + 1 + lead; ++t)
					check(ran[t] == break_sample(t - lead, lead) && sent_at[t] == t - lead);
				std::vector<u16> pad, game;
				for (u32 t = break_lockstep - 1; t < break_end; ++t)
				{
					if (pad.empty() || pad.back() != break_sample(t, lead))
						pad.push_back(break_sample(t, lead));
					if (game.empty() || game.back() != ran[t])
						game.push_back(ran[t]);
				}
				check(pad == game && match.peer.live.predrops == 0);
				return;
			}
			for (u32 t = break_lockstep + lead; t < called; ++t)
				check(ran[t] == break_sample(t - lead, lead) && sent_at[t] == t - lead, "a lockstep sample runs one lead later, in order");
			check(match.peer.live.predrops == lead, "only the boundaries whose ticks lie before the round are dropped");
			check(ran[called] == (set.call_early ? break_sample(called, lead) : back) && sent_at[called] == called);
			if (set.call_early)
			{
				// The count ended and no fight began: the lead returns, and no word that was sent moved.
				for (u32 t = called + 1 + lead; t <= break_fight; ++t)
					check(ran[t] == break_sample(t - lead, lead) && sent_at[t] == t - lead);
				return;
			}
			// The fight: each boundary's own sample from its first tick. KICK went down in the dropped boundaries and stays
			// masked until it is released; HOLD and TAP were released there, so their press at the first tick arrives one
			// tick later, as a press.
			for (u32 t = break_fight + 1; t < break_end; ++t)
			{
				u16 word = break_sample(t, lead);
				if (t <= 285)
					word &= ~kick;
				if (t == break_fight + 1)
					word |= tap;
				check(ran[t] == word && sent_at[t] == t, "the fight runs each boundary's own sample");
			}
			check(ran[288] & kick);
		}
#endif

		// Both timestamps use the receiver's clock. Sender clock epochs never cross the wire into this estimate.
		double timing_sample(u32 own, u32 remote, u64 now_us, u64 arrival_us, u32 rtt_us, s32 remote_adv_milli)
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			match.peer.input_delay = 3;
			match.peer.rtt.ring_count = 8;
			std::fill_n(match.peer.rtt.ring.begin(), 8, rtt_us);
			match.peer.sync = {};
			match.peer.sync.remote_boundary = remote;
			match.peer.sync.remote_boundary_us = arrival_us;
			match.peer.sync.remote_adv_valid = true;
			match.peer.sync.remote_adv_milli = remote_adv_milli;
			playback.replay.vblank = false;
			const auto now = session_clock::time_point(std::chrono::microseconds(now_us));
			double one_way = -1, error = 0;
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			session_runtime::tick_dispatch tick{call, own, engine.sample_at(0)};
			// Keep the controller inactive while checking the estimator.
			match.peer.sync.evaluated = own;
			tick.sync_timing(now, false, one_way, error);
			check(one_way == rtt_us / 2.0);
			return error;
		}

		void timing_at_player_pings()
		{
			constexpr u32 own = 1500;
			constexpr u64 clock_a = 10'000'000, clock_b = 90'000'000;
			for (u32 rtt = 20'000; rtt <= 260'000; rtt += 1'000)
				for (const u32 period : {frame_period_us, 2 * frame_period_us})
					for (const s32 lead : {-9, 0, 9})
					{
						const u32 transit_ticks = (rtt / 2 + period - 1) / period;
						const u64 age = transit_ticks * period - rtt / 2;
						const u32 other = static_cast<u32>(static_cast<s32>(own) - lead);
						// At half rate the 60 Hz extrapolation adds one excess tick per transit tick to BOTH estimates.
						const double bias = period == frame_period_us ? 0 : -static_cast<double>(transit_ticks);
						const s32 remote_milli = static_cast<s32>((-lead + bias) * 1000);
						const double error_a = timing_sample(own, other - transit_ticks, clock_a, clock_a - age, rtt, remote_milli);
						check(std::fabs(runtime.m_match->peer.sync.adv_ewma - (lead + bias)) < 0.000001);
						const double error_b = timing_sample(other, own - transit_ticks, clock_b, clock_b - age, rtt,
							static_cast<s32>((lead + bias) * 1000));
						check(std::fabs(error_a - lead) < 0.000001 && std::fabs(error_b + lead) < 0.000001,
							"Symmetric transit and equal slower rates cancel from the two-sided error");
					}
		}

		void timing_report_catchup()
		{
			// Two 30 Hz clocks separated by nine ticks, with 110 ms transit and 23.336 ms since arrival.
			constexpr u64 clock_a = 10'000'000, clock_b = 90'000'000;
			check(std::fabs(timing_sample(1500, 1505, clock_a, clock_a - 23'336, 220'000, 5'000) + 9) < 0.000001);
			check(std::fabs(runtime.m_match->peer.sync.adv_ewma + 13) < 0.000001);
			check(std::fabs(timing_sample(1509, 1496, clock_b, clock_b - 23'336, 220'000, -13'000) - 9) < 0.000001);
			check(std::fabs(runtime.m_match->peer.sync.adv_ewma - 5) < 0.000001);

			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			// The recorded filtered values at boundary 1680 give -9.0885 ticks of symmetric error.
			match.peer.sync.adv_ewma = -13.017;
			match.peer.sync.remote_adv_milli = 5160;
			const double error = (match.peer.sync.adv_ewma - match.peer.sync.remote_adv_milli / 1000.0) / 2;
			check(std::fabs(error + 9.0885) < 0.000001);
			playback.replay.vblank = true;
			// A grant changes no tick index, draw-withholding state or scheduled-vblank phase.
			const u32 credits = engine.pacing.credits.load();
			const u64 granted = engine.pacing.granted.load();
			const auto scheduled = engine.pacing.scheduled.load();
			const auto draws = engine.pacing.skip_draws.load();
			const auto slew = engine.pacing.slew_us.load();
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			for (u32 index = 1441; index < 2081; ++index)
			{
				session_runtime::tick_dispatch tick{call, index, engine.sample_at(0)};
				tick.adjust_peer_timeline(true, error, false);
			}
			check(match.peer.sync.catchups == 40 && match.peer.sync.slews == 0);
			check(engine.pacing.credits.load() == credits + 40 && engine.pacing.granted.load() == granted + 40);
			check(engine.pacing.scheduled.load() == scheduled && engine.pacing.skip_draws.load() == draws);
			check(engine.pacing.slew_us.load() == slew && engine.next_index == 0);
		}

		void automatic_zero_delay()
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			match.peer.delay_auto = true;
			match.peer.role = 0;
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			const u32 index = 30;
			session_runtime::tick_dispatch tick{call, index, engine.sample_at(0)};
			check(!match.peer.allow_auto_zero, "automatic delay needs launcher permission by default");
			const auto decide = [&](u32 rtt, u32 samples, bool allowed, s32 forced = -1)
			{
				match.peer.delay_announce = 0;
				match.peer.delay_applied = false;
				match.peer.allow_auto_zero = allowed;
				match.peer.delay_forced = forced;
				match.peer.rtt.ring_count = samples;
				std::fill(match.peer.rtt.ring.begin(), match.peer.rtt.ring.end(), rtt);
				check(!tick.auto_input_delay());
				return match.peer.delay_announce - 1;
			};
			constexpr u32 cap = session_runtime::peer_state::delay_auto_max;
			for (const u32 rtt : {0u, 1'000u, 25'000u, 25'334u, 25'335u, 33'400u, 49'999u})
				for (const bool allowed : {false, true})
					check(decide(rtt, 8, allowed) == (allowed ? 0u : std::min(1u, cap)));
			for (const u32 rtt : {50'000u, 58'000u, 60'000u, 92'000u, 93'000u, 200'000u})
			{
				const double need = (rtt / 2.0 + 4000.0) / frame_period_us;
				const u32 expected = static_cast<u32>(std::clamp(static_cast<s32>(std::ceil(need)) - 1,
					static_cast<s32>(std::min(1u, cap)), static_cast<s32>(cap)));
				for (const bool allowed : {false, true})
					check(decide(rtt, 8, allowed) == expected);
			}
			for (const u32 samples : {0u, 7u})
				for (const bool allowed : {false, true})
					check(decide(1'000, samples, allowed) == 1);
			for (const s32 forced : {0, 1, 5})
				for (const bool allowed : {false, true})
					check(decide(1'000, 8, allowed, forced) == static_cast<u32>(forced));
			// A median inflated by boundary polling cannot hide a low smallest RTT.
			match.peer.delay_announce = 0;
			match.peer.delay_forced = -1;
			std::fill(match.peer.rtt.ring.begin(), match.peer.rtt.ring.end(), 100'000);
			match.peer.rtt.ring[0] = 49'999;
			for (const bool allowed : {false, true})
			{
				match.peer.delay_announce = 0;
				match.peer.allow_auto_zero = allowed;
				check(!tick.auto_input_delay() && match.peer.delay_announce == (allowed ? 1u : 2u));
			}
		}

		void fresh_input_wait_at_zero_delay()
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			engine.input_sequence.resize(64);
			engine.history.extend(engine.extent(), playback.match_replay.requested);
			constexpr u32 index = 16;
			match.peer.wait_ns = 1'000'000'000;
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			session_runtime::tick_dispatch tick{call, index, engine.sample_at(index)};
			bool correction = false;
			session_runtime::peer_boundary_steps steps{tick, correction};
			steps.hold_from = session_clock::now();
			for (const bool lockstep : {false, true})
				for (const u32 phase_delay : {0u, 3u})
				{
					steps.lockstep = lockstep;
					match.peer.delay = phase_delay;
					match.peer.input_delay = 0;
					check(!steps.wait_for_fresh_input());
					for (const u32 delay : {1u, 2u, 3u, 4u, 5u})
					{
						match.peer.input_delay = delay;
						check(steps.wait_for_fresh_input());
					}
				}
			match.peer.wait_ns = 0;
			check(!steps.wait_for_fresh_input());
			match.peer.wait_ns = 1'000'000'000;
			// Per seat, the other seat's word is late only when its own delay is above zero: its latest report, or its opening
			// delay until one arrives.
			steps.lockstep = false;
			match.peer.seat_delay = true;
			match.peer.input_delay = 0;
			match.peer.opponent_delay = 2;
			check(steps.wait_for_fresh_input(), "this seat at zero still waits for an opponent above zero");
			match.peer.remote_reported = 1;
			check(!steps.wait_for_fresh_input(), "an opponent reporting zero is predicted");
			match.peer.input_delay = 3;
			check(!steps.wait_for_fresh_input(), "this seat's own delay does not decide it");
			match.peer.remote_reported = 2;
			check(steps.wait_for_fresh_input());
			match.peer.seat_delay = false;
			engine.history.peer_remote_arrival[index] = index;
			check(!steps.wait_for_fresh_input());
		}

		void end_input_wait()
		{
			auto timeout = deadline();
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			const u32 index = 1;
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			session_runtime::tick_dispatch tick{call, index, engine.sample_at(index)};
			bool correction = false;
			check(tick.peer_boundary(correction) && !correction);
			// Input waits return to dispatch_tick, which owns the single callback close.
			check(engine.in_callback.load() && engine.boundary_slot.read().sequence == 0);
			engine.end_callback();
			check_ending();
		}

		void end_start_wait()
		{
			auto timeout = deadline();
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			check(call.wait_start_digest(0));
			check_ending();
		}

		void end_exit_gate()
		{
			auto timeout = deadline();
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			check(call.wait_exit_gate(1, 1, 0));
			check_ending();
		}

		// The waits that hold this PC for the other one, each entered here with nothing arriving from it.
		enum class held_wait
		{
			start,
			input,
			segment,
			exit_gate
		};

		// The launcher writes the stop file while this PC waits and ends the process 2 s later. The wait must end as the player's
		// stop long before that, so the end notice reaches the other PC instead of leaving it to its silence watch.
		void stop_during_wait(held_wait kind, const std::filesystem::path& directory)
		{
			auto timeout = deadline();
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			const auto stop = directory / "session.stop";
			const auto stop_utf8 = stop.u8string();
			engine.stop_file.assign(stop_utf8.begin(), stop_utf8.end());
			// Written well after the wait's first pass, so a read at its start cannot take it.
			session_clock::time_point written{};
			std::jthread launcher([&]
				{
					std::this_thread::sleep_for(std::chrono::milliseconds(300));
					{
						std::ofstream file(stop, std::ios::binary);
						file << "stop";
					}
					written = session_clock::now();
				});
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			const u32 index = 1;
			bool ended = false;
			if (kind == held_wait::start)
				ended = call.wait_start_digest(0);
			else if (kind == held_wait::input)
			{
				session_runtime::tick_dispatch tick{call, index, engine.sample_at(index)};
				bool correction = false;
				ended = tick.peer_boundary(correction);
			}
			else if (kind == held_wait::segment)
			{
				u32 target = index;
				bool held = false;
				u64 waited = 0;
				ended = call.wait_peer_segment(1, index, target, held, waited);
			}
			else
				ended = call.wait_exit_gate(1, index, 0);
			const auto seen = session_clock::now();
			launcher.join();
			check(ended && engine.reason.load() == session_runtime::user_stopped && !runtime.m_engine->active.load(), "the wait ends as the player's stop");
			check(seen - written < std::chrono::milliseconds(500), "the stop is taken long before the launcher ends the process");
		}

		// The other PC is still heard but has let through only single inputs for most of a minute. The hold in the fight shows
		// the wait and its Leave, as the start's hold does.
		void stalled_fight_offers_leave(const std::filesystem::path& directory)
		{
			auto timeout = deadline();
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			engine.input_sequence.resize(64);
			engine.history.extend(engine.extent(), playback.match_replay.requested);
			const u32 index = match.peer.window_begin + 6;
			check(!match.peer.link.recovery.traffic().recovering);
			match.peer.stall.add(std::chrono::seconds(40));
			const auto stop = directory / "session.stop";
			const auto stop_utf8 = stop.u8string();
			engine.stop_file.assign(stop_utf8.begin(), stop_utf8.end());
			std::atomic<bool> offered{false};
			std::jthread player([&](std::stop_token ended)
				{
					while (!ended.stop_requested() && !session_wait::showing().load())
						std::this_thread::sleep_for(std::chrono::milliseconds(1));
					offered.store(session_wait::leave().load() == session_wait::leave_kind::set &&
								  session_wait::leave_open(session_wait::seconds().load(), session_wait::leave().load()));
					std::ofstream(stop, std::ios::binary) << "stop";
				});
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			session_runtime::tick_dispatch tick{call, index, engine.sample_at(index)};
			bool correction = false;
			check(tick.peer_boundary(correction));
			player.request_stop();
			player.join();
			check(offered.load(), "a fight held by a PC that is still heard offers no way out");
			check(engine.reason.load() == session_runtime::user_stopped && !session_wait::showing().load());
			check(match.peer.stall.enter(index) > std::chrono::seconds(40), "the hold counts towards the next one");
		}

		// This PC is ready at the gate of segment 1 and the other one reports progress far ahead, which skips the bounded wait.
		struct held_gate
		{
			u32 hold = pbd::fn_hook::gate_hold.load();
			explicit held_gate(session_runtime::rollback_engine& engine, u32 peer_ready)
			{
				auto& gate = engine.session.gate;
				gate.enabled = true;
				gate.seg = engine.session.segments.number = 1;
				gate.lag = 8;
				gate.ready = 1;
				gate.peer_through_seg[1] = 1;
				gate.peer_through[1] = 100000;
				gate.peer_ready_seg[1] = 1;
				gate.peer_ready[1] = peer_ready;
			}
			~held_gate()
			{
				pbd::fn_hook::gate_hold.store(hold);
			}
		};

		void exit_gate_hold_lease()
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			held_gate held{engine, 0};
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			// A PC that never reports a ready index holds the screen, and the hold starts its lease once.
			check(!call.exit_gate(20) && pbd::fn_hook::gate_hold.load() == 1 && engine.session.gate.waiting);
			const auto started = engine.session.gate.waiting_from;
			check(!call.exit_gate(21) && engine.session.gate.waiting_from == started && !match.peer.fault);
			check(runtime.m_engine->active.load() && engine.in_callback.load() && !engine.session.gate.opened);
			// Past the lease the session ends with the gate still closed.
			engine.session.gate.waiting_from = session_clock::now() - std::chrono::seconds(100);
			check(call.exit_gate(22));
			check(std::string_view(match.peer.fault) == "session_exit_gate_timeout" && !engine.session.gate.opened);
			check(!runtime.m_engine->active.load() && engine.reason.load() == session_runtime::guard_failed && !engine.in_callback.load());
		}

		void exit_gate_far_ready_index()
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			// A ready index at the top of its range is not ready: it must not wrap into an open on this PC alone.
			held_gate held{engine, ~u32{0}};
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			check(!call.exit_gate(20) && pbd::fn_hook::gate_hold.load() == 1);
			check(!engine.session.gate.opened && engine.session.gate.waiting && !match.peer.fault && runtime.m_engine->active.load());
		}

		void check_ending()
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			check(!runtime.m_engine->active.load() && engine.reason.load() == session_runtime::lobby_set_ended);
			check(!engine.in_callback.load() && engine.boundary_slot.read().sequence == 1 && engine.last_callback_ns.load());
			check(match.lobby.channel->last_command() == 1 && match.lobby.channel->last_event() == 1);
			check(!match.lobby.set->complete() && !match.lobby.set->sealed_game());
			check(!match.lobby.leave_decided.load() && !match.peer.fault);
			check(engine.next_index == 0 && engine.stage == 0 && !engine.sample_at(0).completed && !engine.sample_at(1).completed);
		}

		void recovery_budget()
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			const auto now = session_clock::now();
			const auto from = now - std::chrono::seconds(80);
			const auto from_us = static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(from.time_since_epoch()).count());
			auto& recovery = match.peer.link.recovery;
			const peer_endpoint::endpoint direct{peer_endpoint::family::v4, {10, 0, 0, 2}, 47001};
			recovery.configure({"session-test", "set-test", 42, 7}, direct, from_us);
			recovery.received(7, from_us);
			recovery.poll(from_us + 500000);
			const auto credit = call.peer_pause_credit();
			check(!call.lobby_wait_end() && !call.peer_wait_expired(from, 60, credit));
			check(runtime.m_engine->active.load() && !match.peer.fault && engine.in_callback.load());
			recovery.configure({"session-test", "set-test", 42, 8}, direct, from_us - 20'000'000);
			recovery.received(8, from_us - 20'000'000);
			recovery.poll(from_us - 19'500'000);
			check(call.peer_wait_expired(now - std::chrono::seconds(100), 60, credit));
			check(std::string_view(match.peer.fault) == "peer_recovery_timeout");
			check(match.lobby.channel->last_event() == 0 && !match.lobby.set->sealed_game());
		}

		enum class start_control
		{
			ready,
			fault,
			stop,
			recovery
		};

		void start_wait_control(start_control control)
		{
			auto timeout = deadline();
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			if (control == start_control::ready)
			{
				engine.session.digests.peer_map_valid = true;
				engine.session.digests.peer_options_seq[0] = 0x10000;
				check(!call.wait_start_digest(0) && !match.peer.fault && runtime.m_engine->active.load());
			}
			else if (control == start_control::fault)
			{
				match.peer.fault = "session_options_mismatch";
				check(!call.wait_start_digest(0) && runtime.m_engine->active.load());
				check(std::string_view(match.peer.fault) == "session_options_mismatch");
			}
			else if (control == start_control::stop)
			{
				owner->state += cpu_flag::exit;
				check(call.wait_start_digest(0) && !runtime.m_engine->active.load());
				check(engine.reason.load() == session_runtime::emulation_stopped);
			}
			else
			{
				const auto now = static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(session_clock::now().time_since_epoch()).count());
				auto& recovery = match.peer.link.recovery;
				const peer_endpoint::endpoint direct{peer_endpoint::family::v4, {10, 0, 0, 2}, 47001};
				recovery.configure({"session-test", "set-test", 42, 7}, direct, now - 100'000'000);
				recovery.received(7, now - 100'000'000);
				recovery.poll(now - 99'500'000);
				check(!call.wait_start_digest(0) && runtime.m_engine->active.load());
				check(std::string_view(match.peer.fault) == "peer_recovery_timeout");
			}
			check(engine.in_callback.load() == (control != start_control::stop) &&
				  engine.boundary_slot.read().sequence == (control == start_control::stop ? 1u : 0u));
			check(match.lobby.channel->last_event() == 0 && !match.lobby.set->sealed_game());
			check(engine.next_index == 0 && !engine.update_active && !engine.sample_at(0).completed);
			check(!session_wait::showing().load());
		}

		void end_unacknowledged_start()
		{
			auto timeout = deadline();
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			check(call.wait_start_digest(0));
			check(engine.reason.load() == session_runtime::lobby_set_ended && !runtime.m_engine->active.load());
			check(!engine.in_callback.load() && engine.boundary_slot.read().sequence == 1 && !match.lobby.pending_command);
			check(!match.lobby.channel->healthy() && match.lobby.channel->last_command() == 0);
			check(match.lobby.channel->last_event() == 0 && !match.lobby.set->sealed_game());
		}

		void quit_after_drain(bool window_close)
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			engine.session.failstop = true;
			engine.in_callback.store(false);
			// Hold the actual writer join past the peer-silence threshold after the abort stops reception.
			engine.writer = std::thread([&match]
				{
					while (!match.peer.rx.stop.load(std::memory_order_acquire))
						std::this_thread::sleep_for(std::chrono::milliseconds(1));
					std::this_thread::sleep_for(std::chrono::milliseconds(1200));
				});
			const auto heard = session_clock::now() - std::chrono::milliseconds(100);
			match.peer.link.last_valid_us.store(static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(heard.time_since_epoch()).count()));
			session_mode::detail::window.closed_by_player.store(window_close);
			if (!window_close)
			{
				engine.session.pending_end = session_runtime::user_stopped;
				runtime.finish(session_runtime::user_stopped);
			}
			runtime = thread_state::aborting;
			check(match.peer.rx.stop.load() && !runtime.m_engine->active.load() && !runtime.m_finalized);
			check(match.lobby.channel->last_event() == 0 && !match.lobby.leave_decided.load());
			// Facts arriving after the quit must not reclassify its cause or connection eligibility.
			match.peer.link.stop_noticed.store(true);
			session_mode::detail::window.closed_by_player.store(!window_close);
			runtime = thread_state::finished;
			check(session_clock::now() - heard > std::chrono::seconds(1));
			check(match.lobby.channel->last_event() == 0 && !match.lobby.leave_decided.load());
			runtime = thread_state::destroying_context;
			check(match.lobby.channel->last_event() == 1 && match.lobby.leave_decided.load());
			check(engine.reason.load() == (window_close ? session_runtime::emulation_stopped : session_runtime::user_stopped));
			runtime = thread_state::destroying_context;
			check(match.lobby.channel->last_event() == 1);
		}

		enum class quit_control
		{
			silent,
			peer_end,
			guard,
			invalidation,
			lobby_end,
			waiting
		};

		void neutral_quit(quit_control control)
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			engine.session.failstop = true;
			const auto now = static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(session_clock::now().time_since_epoch()).count());
			match.peer.link.last_valid_us.store(now - (control == quit_control::silent ? 2'000'000 : 100'000));
			match.peer.link.stop_noticed.store(control == quit_control::peer_end);
			session_mode::detail::window.closed_by_player.store(false);
			u32 reason = session_runtime::user_stopped;
			if (control == quit_control::guard || control == quit_control::invalidation || control == quit_control::lobby_end)
			{
				reason = control == quit_control::guard        ? session_runtime::guard_failed :
				         control == quit_control::invalidation ? session_runtime::hook_invalidated :
				                                                 session_runtime::lobby_set_ended;
				runtime.finish(reason);
			}
			else if (control == quit_control::waiting)
			{
				session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
				call.leave_session_wait(1);
			}
			runtime.finish(session_runtime::user_stopped);
			// A late packet or a later window close cannot replace the first termination decision.
			match.peer.link.last_valid_us.store(now);
			match.peer.link.stop_noticed.store(false);
			session_mode::note_window_closed();
			engine.in_callback.store(false);
			runtime = thread_state::aborting;
			runtime = thread_state::finished;
			runtime = thread_state::destroying_context;
			runtime = thread_state::destroying_context;
			check(engine.reason.load() == reason && match.lobby.leave_decided.load());
			check(match.lobby.channel->last_event() == (control == quit_control::waiting ? 1 : 0));
		}

		// A watcher: no set and no other PC, and a healthy channel in `directory`. Its session's end puts back what the test
		// found.
		pbd::spectator::local_channel& watcher(const std::filesystem::path& directory)
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& spectator = *runtime.m_spectator;
			match.lobby.set.reset();
			match.lobby.channel.reset();
			match.peer.enabled = false;
			engine.in_callback.store(false);
			spectator.channel = std::make_unique<pbd::spectator::local_channel>(directory, pbd::spectator::manifest{});
			spectator.saved_vblank = static_cast<int>(g_cfg.video.vblank_rate.get());
			spectator.saved_frame_limit_disabled = g_disable_frame_limit.load();
			spectator.saved_skip_draws = engine.pacing.skip_draws.load(std::memory_order_relaxed) != 0;
			spectator.saved_exact_withhold = engine.pacing.exact.load();
			session_mode::detail::window.closed_by_player.store(false);
			check(spectator.channel->healthy());
			return *spectator.channel;
		}

		// The watcher's first report, as the launcher reads it from the channel.
		static pbd::set_channel::json_value watch_report(const std::filesystem::path& directory)
		{
			const auto text = pbd::set_channel::detail::read_text(directory / "spectator-native-1.json");
			check(text.value);
			const auto parsed = pbd::set_channel::detail::json_parser(*text.value).parse();
			check(parsed.value);
			return *parsed.value;
		}

		enum class watch_end
		{
			window_closed,
			guard_then_window_closed
		};

		// The player closes the watcher's window, alone or after a guard failed, and the emulation is torn down: finalize()
		// publishes how the watch ended.
		pbd::set_channel::json_value end_watch(const std::filesystem::path& directory, watch_end first)
		{
			restore_volume volume;
			auto& engine = *runtime.m_engine;
			watcher(directory);
			if (first == watch_end::guard_then_window_closed)
			{
				engine.guard_failure.store("emulation_generation_changed");
				runtime.finish(session_runtime::guard_failed);
			}
			session_mode::note_window_closed();
			runtime = thread_state::aborting;
			runtime = thread_state::finished;
			runtime = thread_state::destroying_context;
			check(runtime.m_finalized);
			return watch_report(directory);
		}

		// The player closes the window while the watcher waits for its next input, alone or after the session's record
		// writer failed.
		pbd::set_channel::json_value close_waiting_watch(const std::filesystem::path& directory, bool writer_failed_first)
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			auto& watch = watcher(directory);
			if (writer_failed_first)
				runtime.finish(session_runtime::output_failed);
			session_mode::note_window_closed();
			owner->state += cpu_flag::exit;
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			session_runtime::spectator_boundary_steps steps{call, watch};
			check(steps.check_input_deadline());
			return watch_report(directory);
		}
#ifdef _WIN32
		// A failstop session parks its owner at the end until the host ends the process, so finalize() never runs there.
		// The owner sends the end notice before it parks; a later finalize() finds it sent.
		void parked_owner_sends_the_end()
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			WSADATA wsa{};
			check(::WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
			struct loopback
			{
				SOCKET sender = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP), receiver = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
				~loopback()
				{
					if (sender != INVALID_SOCKET)
						::closesocket(sender);
					if (receiver != INVALID_SOCKET)
						::closesocket(receiver);
					::WSACleanup();
				}
			} sockets;
			check(sockets.sender != INVALID_SOCKET && sockets.receiver != INVALID_SOCKET);
			sockaddr_in bound{};
			bound.sin_family = AF_INET;
			bound.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
			int bound_len = static_cast<int>(sizeof(bound));
			check(::bind(sockets.receiver, reinterpret_cast<const sockaddr*>(&bound), bound_len) == 0);
			check(::getsockname(sockets.receiver, reinterpret_cast<sockaddr*>(&bound), &bound_len) == 0);
			match.peer.link.target.store(peer_endpoint::make_v4(bound.sin_addr.s_addr, bound.sin_port));
			match.peer.link.socket_handle = static_cast<u64>(sockets.sender);
			// The fixture's teardown must not reach a socket this test closes.
			struct detach
			{
				u64& handle;
				~detach()
				{
					handle = ~u64{0};
				}
			} detached{match.peer.link.socket_handle};
			const auto receive = [&](DWORD wait_ms) -> std::optional<peer_message::end_message>
			{
				check(::setsockopt(sockets.receiver, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&wait_ms), static_cast<int>(sizeof(wait_ms))) == 0);
				std::array<u8, 256> datagram{};
				const int size = ::recv(sockets.receiver, reinterpret_cast<char*>(datagram.data()), static_cast<int>(datagram.size()), 0);
				if (size <= 0)
					return std::nullopt;
				return peer_message::read_end(std::span<const u8>(datagram.data(), static_cast<usz>(size)), 1, 42);
			};

			match.peer.role = 0;
			match.peer.session = 42;
			engine.session.failstop = true;
			engine.in_callback.store(false);
			runtime.finish(session_runtime::user_stopped);
			// The host's stop request lets the parked owner return, as the process would otherwise end around it.
			owner->state += cpu_flag::exit;
			runtime.observe(*owner, pc);
			check(engine.session.end_sent.load() && !engine.in_callback.load());
			// finalize()'s own send, with the reason it would read later, adds nothing.
			runtime.send_session_end(session_runtime::emulation_stopped);
			u32 copies = 0;
			for (DWORD wait_ms = 1000;; wait_ms = 100)
			{
				const auto end = receive(wait_ms);
				if (!end)
					break;
				check(end->role == 0 && end->reason == session_runtime::user_stopped, "every copy names the player's own stop");
				copies++;
			}
			check(copies != 0, "the other PC hears the end before the host ends the process");
		}
#endif

		// Exercise the publication and audio consumers around the actual VS screen.
		void loading_cover_and_mute()
		{
			restore_volume volume;
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			engine.generation = 7;
			pbd::test::check(match.lobby.rematch.arm_start({{12, 32}, 17}, {3, 2, {100, 100}}, engine.generation, 0));
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			call.publish_game_overlay();
			call.lobby_selection_audio();
			pbd::test::check(pbd::game_overlay::load().selection_transition && match.lobby.selection_audio_muted && engine.game_overlay.audio_muted);

			for (const u32 scene : {8u, 9u})
			{
				call.publish_set_notices(scene);
				call.lobby_selection_audio();
				pbd::test::check(!match.lobby.vs_seen && pbd::game_overlay::load().selection_transition);
				pbd::test::check(match.lobby.selection_audio_muted && engine.game_overlay.audio_muted && g_cfg.audio.volume.get() == 0);
			}
			for (const u32 scene : {10u, 11u, 12u})
			{
				call.publish_set_notices(scene);
				call.lobby_selection_audio();
				pbd::test::check(match.lobby.vs_seen && !pbd::game_overlay::load().selection_transition);
				pbd::test::check(!match.lobby.selection_audio_muted && !engine.game_overlay.audio_muted);
			}
		}

		void fast_replay_publication()
		{
			using namespace pbd::replay_viewer;
			struct restore_presentation
			{
				snapshot view = presentation.load();
				bool claimed = pbd::settings_menu::claim().exchange(true);
				~restore_presentation()
				{
					presentation.store(view);
					pbd::settings_menu::claim().store(claimed);
				}
			} saved;
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			playback.replay.controls = playback.replay.viewer_enabled = playback.replay.fast.active = true;
			engine.session.in_match = true;
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			for (const u32 previous_match : {0u, 2u})
			{
				snapshot previous;
				previous.enabled = previous.fast = 1;
				previous.match = previous_match;
				presentation.store(previous);
				pointer_surface surface;
				std::array<pointer_rectangle, 12> rectangles{};
				rectangles[0] = {100, 600, 200, 30, pointer_exit};
				surface.publish(previous, rectangles, 1);
				pbd::test::check(surface.press(110, 610));
				engine.session.matches = previous_match + 1;
				pbd::test::check(!call.apply_replay_controls(0));
				const auto current = presentation.load();
				pbd::test::check(current.match == engine.session.matches && current.enabled && current.fast);
				surface.publish(current, rectangles, 1);
				pbd::test::check(surface.take(page::none, pbd::replay_takeover::phase::watching, engine.session.matches) == pointer_discard);
				pbd::test::check(surface.press(110, 610));
				pbd::test::check(surface.take(page::none, pbd::replay_takeover::phase::watching, engine.session.matches) == pointer_exit);
				pbd::test::check(surface.take(page::none, pbd::replay_takeover::phase::watching, engine.session.matches) == pointer_none);
			}
		}

		void corrected_row_without_syscall_timing()
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
#ifdef PBD_DIAGNOSTIC_BUILD
			// Times left in the tables show whether the row reads or clears them.
			engine.diagnostic.syscall_ns[7] = 900;
			engine.diagnostic.syscall_count[7] = 1;
#endif
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			call.write_corrected_row(session_runtime::update_sample{});
			const auto& text = engine.correction.row_text;
			check(text.starts_with(R"({"type":"corrected_update",)"), "the re-executed tick is still recorded");
			check(text.find("syscall") == std::string::npos, "a game that did not ask for syscall timing writes none");
#ifdef PBD_DIAGNOSTIC_BUILD
			check(engine.diagnostic.syscall_ns[7] == 900 && engine.diagnostic.syscall_count[7] == 1,
				"the tables are neither scanned nor cleared");
#endif
		}

#ifdef _WIN32
		// The owner's hold at the hold index and the boundary after it serves only the tick probes, so a player's game
		// (PBD_MEASUREMENT=0) runs straight through both.
		void tick_probe_hold()
		{
			const auto* inherited = pbd::env::find_wide("PBD_MEASUREMENT");
			struct restore
			{
				std::wstring value;
				~restore()
				{
					pbd::env::set_wide("PBD_MEASUREMENT", value.c_str());
				}
			} saved{inherited ? inherited : L""};
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			engine.input_sequence.resize(128);
			engine.history.extend(engine.extent(), playback.match_replay.requested);
			engine.checkpoint.tick = true;
			engine.checkpoint.tick_hold_index = 100;
			engine.checkpoint.tick_hold_ms = 1;
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			for (const wchar_t* measurement : {L"", L"1", L"0"})
			{
				check(pbd::env::set_wide("PBD_MEASUREMENT", measurement));
				const bool measured = std::wstring_view(measurement) != L"0";
				for (const u32 index : {99u, 100u, 101u, 102u})
				{
					engine.tick_at(index) = {};
					session_runtime::tick_dispatch tick{call, index, engine.sample_at(index)};
					check(!tick.control_hold());
					check(engine.tick_at(index).held == (measured && (index == 100 || index == 101)), measured ? "a measured run holds both boundaries" : "a player's game is never held");
				}
			}
		}
#endif

		void watch_outlasts_its_script()
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			// A watcher's game is started with a neutral script of one lap of updates, and it has no peer.
			engine.input_sequence.resize(rollback_session::max_updates);
			match.lobby.set.reset();
			match.peer.enabled = false;
			engine.roll_watch_history(playback.match_replay.requested);
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			constexpr u32 last = rollback_session::max_updates - 1;
			engine.published.store(last);
			auto& row = engine.sample_at(last);
			row.completed = true;
			call.complete_live_row(last, row);
			check(runtime.m_engine->active.load() && engine.published.load() == last + 1, "the watch ended where its script does");
			check(!history_retired(engine, match.peer), "unwritten watch rows must remain available to the record writer");
			engine.written_through.store(last + 1); // The fixture has no record thread; acknowledge its completed rows.
			check(!call.reclaim_session_history(last + 1), "a watcher's history could not be reused past its first lap");
		}

		// Practice and every other session without a peer: no configuration names the launcher's STOP file to its readers, so
		// the first live boundary does when it takes STOP from the boot watch. The player's End then ends play as the
		// player's stop, with the records written as after any other end.
		void session_without_peer_answers_stop(const std::filesystem::path& directory)
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			engine.input_sequence.resize(64);
			engine.history.extend(engine.extent(), playback.match_replay.requested);
			match.lobby.set.reset();
			match.peer.enabled = false;
			const auto flag = directory / "STOP.flag";
			struct restore
			{
				std::optional<std::string> value = pbd::env::read_utf8("PBD_STOP_FILE");
				~restore()
				{
					pbd::env::set_utf8("PBD_STOP_FILE", value.value_or(""));
				}
			} restored;
			check(pbd::env::set_utf8("PBD_STOP_FILE", pbd::env::to_utf8(flag)));
			{
				const pbd::stop_request::boot_scope booting{true};
			}
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			call.take_stop_request();
			check(engine.stop_handed_over && engine.stop_file == pbd::env::to_utf8(flag), "the session's readers have no STOP file to poll");
			check(pbd::stop_request::watch_step(false, false) == pbd::stop_request::watch_action::retire,
				"the boot watch still answers STOP during play");
			constexpr u32 index = 16;
			auto& row = engine.sample_at(index);
			row.completed = true;
			engine.published.store(index);
			call.complete_live_row(index, row);
			check(runtime.m_engine->active.load(), "play ended before the player asked");
			std::ofstream(flag) << "stop\n";
			engine.published.store(index + 16);
			auto& next = engine.sample_at(index + 16);
			next.completed = true;
			call.complete_live_row(index + 16, next);
			check(!runtime.m_engine->active.load() && engine.reason.load() == session_runtime::user_stopped,
				"End did not end play as the player's stop");
		}

		// Practice answers the launcher's End as Exit Practice answers the player: the player's stop, then the game closed from
		// the main thread. Ending only the session would leave the game running until the launcher killed it. `ended`: the
		// paused controls already saw STOP on an update the other readers skip.
		void practice_ends_on_the_launchers_stop(const std::filesystem::path& directory, u32 index, bool ended)
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			engine.input_sequence.resize(64);
			engine.history.extend(engine.extent(), playback.match_replay.requested);
			match.lobby.set.reset();
			match.peer.enabled = false;
			practice.rewind = true;
			const auto flag = directory / "STOP.flag";
			engine.stop_file = pbd::env::to_utf8(flag);
			std::vector<std::function<void()>> main_thread;
			struct restore
			{
				decltype(g_emu_callbacks.call_from_main_thread) saved = g_emu_callbacks.call_from_main_thread;
				bool claimed = pbd::practice::input_claim().load();
				~restore()
				{
					g_emu_callbacks.call_from_main_thread = saved;
					pbd::practice::input_claim().store(claimed);
				}
			} restored;
			g_emu_callbacks.call_from_main_thread = [&](std::function<void()> call, atomic_t<u32>*)
			{
				main_thread.push_back(std::move(call));
			};
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			std::ofstream(flag) << "stop\n";
			if (ended)
				engine.session.pending_end = session_runtime::user_stopped;
			check(call.practice_controls_at(index) == session_runtime::replay_control_result::stopped, "Practice did not answer End");
			check(engine.session.pending_end == session_runtime::user_stopped && engine.reason.load() == session_runtime::user_stopped &&
					  !runtime.m_engine->active.load(),
				"End did not end Practice as the player's stop");
			check(main_thread.size() == 1, "End left the Practice game running");
		}

		// The launcher's shared replay game bound to a live set rather than a completed game. It was set up to keep a
		// replay's every row; as a watch it lasts as long as the set, so its history rolls as an ordinary watcher's does.
		void live_watch_in_the_replay_game_rolls_its_history()
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			engine.input_sequence.resize(pbd::replay_standby::history_extent);
			engine.history.extend(engine.extent(), playback.match_replay.requested, true);
			match.peer.enabled = false;
			playback.replay.controls = playback.replay.viewer_enabled = playback.rewind.enabled = true;
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			check(engine.extent() == pbd::replay_standby::history_extent && !engine.history.session_history_rolling);
			call.watch_live_set();
			check(engine.extent() == 0x7fff0000u && engine.history.session_continuous && engine.history.session_history_rolling,
				"a live watch in the replay game keeps a replay's finite history and ends at its last row");
			check(!playback.replay.controls && !playback.replay.viewer_enabled && !playback.rewind.enabled,
				"a live watch kept a replay's local controls");
		}

		// The record writer starts with the session, before the replay game's first boundary binds it to a live set.
		// A replay keeps its last row, but a watch's rows go on past it; a writer that refuses them ends the watch with
		// output_failed at update 101,024, about 28 minutes in.
		void live_watch_in_the_replay_game_writes_past_the_replays_last_row()
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			engine.input_sequence.resize(pbd::replay_standby::history_extent);
			engine.history.extend(engine.extent(), playback.match_replay.requested, true);
			match.peer.enabled = false;
			const auto writer = runtime.make_record_writer();
			constexpr u32 past = pbd::replay_standby::history_extent;
			check(!writer.data.history_contains(past), "a replay's records reach past its last row");
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			call.watch_live_set();
			engine.sample_at(past).completed = true;
			engine.published.store(past + 1);
			check(writer.data.history_contains(past) && writer.data.sample_at(past).completed,
				"the record writer refused a live watch's row past the replay's last row");
		}

		// The other PC stalls and then takes a catch-up frame while this PC runs on. The ticks it has not sent yet keep
		// the prediction from its last word however far this PC runs past them, and the word it then sends is the one run.
		void unsent_words_stay_predicted(u16 before, u16 after)
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			engine.input_sequence.resize(256);
			engine.history.extend(engine.extent(), playback.match_replay.requested);
			match.peer.role = 1;
			match.peer.delay = 2;
			for (u32 t = 0; t < 64; ++t)
				engine.match_at(t) = 1;
			constexpr u32 sent_through = 40, now = 46;
			const u32 confirmable = now + 1 - match.peer.delay;
			// Each word is stored as the receive path stores its first arrival.
			const auto arrive = [&](u32 t, u16 word, u32 boundary)
			{
				check(engine.history.peer_remote_arrival[t] < 0, "a word arrived twice");
				engine.history.peer_remote_value[t] = word;
				engine.history.peer_remote_arrival[t] = static_cast<s32>(boundary);
			};
			for (u32 t = 0; t <= sent_through; ++t)
				arrive(t, before, t);
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			check(call.peer_first_unconfirmed(now) == sent_through + 1, "a row was confirmed without the other PC's word");
			for (u32 t = sent_through + 1; t < now; ++t)
			{
				check(!call.peer_usable(t, now), "a word the other PC has not sent counted as received");
				check(call.peer_remote_for(t, now) == before, "an unsent word ran as neutral instead of the prediction");
			}
			for (u32 t = sent_through + 1; t < now; ++t)
				arrive(t, after, now);
			check(call.peer_first_unconfirmed(now) == confirmable, "the words that arrived were not confirmed");
			for (u32 t = sent_through + 1; t < now; ++t)
				check(call.peer_remote_for(t, now) == after, "this PC ran a different word from the one the other PC sent");
		}

		// Per-seat delay through a fight with no set channel, as in a friend room: each boundary's pad passes the production
		// filter (the shortcut and the in-game menu's request land there), the input choice and the assignment run as play runs
		// them, and every word sent is checked against what the tick then runs. `asks` are the menu's requests by boundary.
		struct seat_steps
		{
			std::vector<u16> ran;
			std::vector<u32> delay_at;
			u32 first = 16, end = 0, fills_before = 0, fills = 0, redundant = 0;
		};
		seat_steps play_seat_steps(u32 role, u32 delay, const std::function<u16(u32)>& pad, const std::vector<std::pair<u32, u32>>& asks, u32 end = 240,
			const std::function<void(u32, session_runtime::peer_state&)>& before = {})
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			engine.input_sequence.resize(1024);
			engine.history.extend(engine.extent(), playback.match_replay.requested);
			match.lobby.set.reset();
			match.peer.role = role;
			match.peer.live.enabled = match.peer.phase_delay = true;
			match.peer.input_delay = delay;
			match.peer.delay = 2;
			match.peer.predict_fight_start = false;
			match.peer.seat_delay = true;
			match.peer.opponent_delay = 3;
			engine.throw_break.configure_peer(throw_break::setting::off, throw_break::setting::off, true, std::nullopt);
			engine.throw_break.apply_delays(role, delay, 3);
			session_runtime::refresh_delay_floor(match.peer, engine.throw_break);
			seat_steps out;
			out.end = end;
			out.ran.resize(end);
			out.delay_at.resize(end);
			std::vector<u16> sent_word(1024);
			std::vector<u32> sent_at(1024, ~u32{0});
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			for (u32 index = out.first; index < end; ++index)
			{
				for (const auto& [at, value] : asks)
					if (at == index)
						pbd::set_delay::request(value);
				if (index == out.first + 8)
					out.fills_before = match.peer.live.fills;
				engine.match_at(index) = 1;
				engine.next_index = index;
				engine.history.entry_sampled[index] = 1;
				engine.history.entry_sample[index] = call.filter_local_sample(pad(index), index);
				if (before)
					before(index, match.peer);
				auto& row = engine.sample_at(index);
				row.entry_seen = true;
				call.choose_peer_input(index, row);
				out.ran[index] = row.raw[role];
				session_runtime::tick_dispatch tick{call, index, row};
				tick.assign_phase_delay(false);
				out.delay_at[index] = match.peer.input_delay;
				peer_message::input_message packet;
				call.append_outgoing_inputs(packet, index);
				for (u32 k = 0; k < packet.count; ++k)
				{
					const u32 t = packet.inputs[k].tick;
					check(sent_at[t] == ~u32{0} || sent_word[t] == packet.inputs[k].value, "a word that was sent never changes");
					if (sent_at[t] == ~u32{0})
					{
						sent_at[t] = index;
						sent_word[t] = packet.inputs[k].value;
					}
				}
				check(sent_at[index] != ~u32{0} && sent_word[index] == out.ran[index], "the tick runs the word the other PC was sent for it");
			}
			check(match.peer.live.forced == 0 && match.peer.live.predrops == 0 && match.peer.live.entry_merged == 0,
				"no sample was dropped for want of a tick, and none merged");
			out.fills = match.peer.live.fills;
			out.redundant = match.peer.live.redundant;
			pbd::set_delay::take_request();
			return out;
		}

		// The run of distinct words, in order: a change of the pad is never lost or reordered when it runs.
		static std::vector<u16> changes(const std::vector<u16>& words, u32 from, u32 to)
		{
			std::vector<u16> out;
			for (u32 t = from; t < to; ++t)
				if (out.empty() || out.back() != words[t])
					out.push_back(words[t]);
			return out;
		}

		static void check_no_change_lost(const seat_steps& run, const std::function<u16(u32)>& pad, u32 opening_delay)
		{
			std::vector<u16> pads(run.end);
			for (u32 b = run.first; b < run.end; ++b)
				pads[b] = pad(b);
			const auto played = changes(run.ran, run.first + opening_delay, run.end), pressed = changes(pads, run.first, run.end);
			check(played.size() <= pressed.size() && played.size() + 1 >= pressed.size() &&
					  std::equal(played.begin(), played.end(), pressed.begin()),
				"every change of the pad runs, in order");
		}

		// The opening of a per-seat set: each role decides and applies its own delay at the same boundary, and both set the same
		// throw-break pair; role 1 never adopts role 0's opening byte.
		void seat_delays_open_at_their_own()
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			engine.input_sequence.resize(128);
			engine.history.extend(engine.extent(), playback.match_replay.requested);
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			std::array<std::array<u32, 2>, 2> pairs{};
			for (const u32 role : {0u, 1u})
			{
				const u32 own = role ? 3 : 1, other = role ? 1 : 3;
				match.peer.role = role;
				match.peer.seat_delay = true;
				match.peer.opponent_delay = other;
				match.peer.delay_auto = true;
				match.peer.delay_forced = static_cast<s32>(own);
				match.peer.delay_announce = 0;
				match.peer.delay_applied = false;
				match.peer.input_delay = 4;
				engine.throw_break.configure_peer(throw_break::setting::on, throw_break::setting::off, true, std::nullopt);
				const u32 apply = engine.start_index + 40;
				session_runtime::tick_dispatch tick{call, apply, engine.sample_at(apply)};
				check(!tick.auto_input_delay() && match.peer.delay_applied && match.peer.input_delay == own, "each seat applies its own delay");
				pairs[role] = engine.throw_break.peer_lookahead;
				check(match.peer.delay_choice.floor == own, "the rule's lookahead is the seat's floor");
				if (role == 1)
				{
					// Role 0's opening byte arrives after this seat decided: nothing changes, and it is not a bad announcement.
					match.peer.delay_announce = 0;
					check(observe_delay_word(pbd::set_delay::report(2, 1), 10, apply) && !match.peer.fault && match.peer.delay_announce == 0,
						"role 1 adopted role 0's opening");
				}
			}
			check(pairs[0] == std::array<u32, 2>{1, 3} && pairs[1] == std::array<u32, 2>{1, 3}, "both PCs set the same throw-break pair");
		}

		// One datagram's delay word through the receive path.
		bool observe_delay_word(u32 word, u64 send_us, u32 at)
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			peer_message::input_message m;
			m.sync.delay_announce = word;
			m.sync.send_us = send_us;
			m.sync.boundary = at;
			session_runtime::peer_poll_steps poll{{match.peer, engine.session, engine.history, engine.start_index, engine.next_index, engine.live_stats,
													  engine.live_pub, engine.written_through, !!engine.trace, engine.extent()},
				nullptr,
				[](void*, u32, s32, const std::array<u64, 3>&, bool)
				{
					return true;
				},
				at};
			return poll.observe_peer_progress(m);
		}

		// A datagram from the other PC as the receive thread queues it.
		void queue_message(peer_message::input_message m, u32 at)
		{
			auto& peer = runtime.m_match->peer;
			m.role = 1 - peer.role;
			m.sync.session = peer.session;
			std::array<u8, peer_message::max_input_bytes> bytes;
			session_runtime::rx_packet packet;
			packet.arrival_us = 1'000 + at;
			packet.size = static_cast<u16>(peer_message::encode_input(m, bytes));
			std::memcpy(packet.bytes.data(), bytes.data(), packet.size);
			packet.source = peer.link.target.load();
			packet.auth_epoch = peer.link.auth.epoch();
			peer.rx.queue.push_back(packet);
		}

		// One datagram from the other PC through the whole poll: its inputs for ticks first..last and its boundary.
		void poll_inputs(u32 first, u32 last, u32 remote_boundary, u32 at)
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			peer_message::input_message m;
			m.sync.boundary = remote_boundary;
			for (u32 tick = first; tick <= last; ++tick)
				m.inputs[m.count++] = {tick, 0x0010};
			queue_message(m, at);
			session_runtime::peer_poll_steps poll{{match.peer, engine.session, engine.history, engine.start_index, engine.next_index, engine.live_stats,
													  engine.live_pub, engine.written_through, !!engine.trace, engine.extent()},
				nullptr,
				[](void*, u32, s32, const std::array<u64, 3>&, bool)
				{
					return true;
				},
				at};
			poll.run();
			check(match.peer.rx.queue.empty() && !match.peer.fault);
		}

		// The other PC's boundary moves this PC's pace, so it counts only as far as its inputs have come.
		void a_boundary_counts_with_its_inputs()
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& sync = match.peer.sync;
			engine.input_sequence.resize(128);
			engine.history.extend(engine.extent(), runtime.m_playback->match_replay.requested);
			poll_inputs(0, 3, 2, 1);
			check(sync.remote_boundary == 2 && sync.remote_boundary_us == 1'001);
			check(!engine.history.peer_remote_arrival.contains(4), "looking for the next input took an older row's slot");
			// A resend carries an older window than its boundary's; the ticks before it came earlier.
			poll_inputs(0, 1, 4, 2);
			check(sync.remote_boundary == 4 && sync.remote_boundary_us == 1'002);
			poll_inputs(4, 6, ~u32{0}, 3);
			check(sync.remote_boundary == 4, "a boundary without its inputs set the pace");
			// Tick 7 is lost: the ticks after it do not vouch for the boundary until it arrives.
			poll_inputs(8, 9, 9, 4);
			check(sync.remote_boundary == 4 && sync.remote_boundary_us == 1'002);
			poll_inputs(7, 9, 9, 5);
			check(sync.remote_boundary == 9 && sync.remote_boundary_us == 1'005);
		}

		// Both games take the larger frame counter at a scene change, so the other PC's must be one this game could have reached.
		void segment_counter_stays_in_reach()
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& segments = engine.session.segments;
			constexpr u32 scene = 9, counter = 0x80000100;
			session_runtime::boundary call{engine, match, *runtime.m_playback, *runtime.m_practice, *runtime.m_spectator, *owner, pc};
			segments.scene = scene;
			segments.counter = counter;
			u32 target = 1;
			segments.peer_number[1] = segments.peer_index[1] = 1;
			segments.peer_scene[1] = scene;
			segments.peer_counter[1] = counter + 2;
			call.peer_segment_ready(1, 1, target);
			check(!match.peer.fault);
			segments.peer_counter[1] = ~u32{0};
			check(call.peer_segment_ready(1, 1, target) && std::string_view(match.peer.fault) == "session_segment_counter_invalid");
		}

		// The other PC reached this barrier 50 ticks later, ran the scene's one tick and stands at the next barrier. This PC
		// reads both of its messages in one poll, or only the later one.
		void a_barrier_follows_a_pc_that_left_it(bool first_lost)
		{
			auto timeout = deadline();
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& segments = engine.session.segments;
			constexpr u32 segment = 26, here = 16998, there = 17048;
			engine.input_sequence.resize(there + 64);
			engine.history.extend(engine.extent(), runtime.m_playback->match_replay.requested);
			engine.next_index = match.peer.scan_from = here;
			match.peer.confirmed = match.peer.hash_checked = here - 1;
			segments.number = segment;
			segments.index = here;
			segments.scene = 2;
			const auto announce = [&](const peer_message::segment_fields& entered, u32 confirmed)
			{
				peer_message::input_message m;
				m.confirmed = static_cast<s32>(confirmed);
				m.sync.boundary = entered.first_index - 1;
				m.segment = entered;
				for (u32 tick = entered.first_index - 13; tick < entered.first_index + 3; ++tick)
					m.inputs[m.count++] = {tick, 0};
				queue_message(m, here);
			};
			if (!first_lost)
				announce({.number = segment, .first_index = there, .scene = 2, .prev_first_index = 16960, .prev_scene = 1}, here - 2);
			announce({.number = segment + 1, .first_index = there + 1, .scene = 3, .prev_first_index = there, .prev_scene = 2}, there - 1);
			session_runtime::boundary call{engine, match, *runtime.m_playback, *runtime.m_practice, *runtime.m_spectator, *owner, pc};
			u32 target = here;
			bool held = false;
			u64 waited = 0;
			const bool ended = call.wait_peer_segment(segment, here, target, held, waited);
			check(!match.peer.fault, match.peer.fault ? match.peer.fault : "");
			check(!ended && target == there, "the segment starts where the other PC began it");
			check(segments.peer_newest == segment + 1 && segments.peer_index[(segment + 1) % 8] == there + 1, "its next start is known");
			check(engine.history.peer_remote_arrival[there + 1] >= 0, "its inputs are kept");
		}

		// A watcher follows the holes the players' own alignment leaves and refuses a longer one.
		void watch_refuses_a_long_hole(const std::filesystem::path& directory)
		{
			auto& engine = *runtime.m_engine;
			auto& watch = watcher(directory);
			engine.roll_watch_history(false);
			engine.next_index = 100;
			session_runtime::boundary call{engine, *runtime.m_match, *runtime.m_playback, *runtime.m_practice, *runtime.m_spectator, *owner, pc};
			session_runtime::spectator_boundary_steps steps{call, watch};
			constexpr u32 longest = session_runtime::max_updates / 2;
			check(steps.follows(100) && steps.follows(101) && steps.follows(100 + longest));
			check(!steps.follows(99) && !steps.follows(101 + longest) && !steps.follows(0x7ffeffff) && !steps.follows(~u32{0}));
		}

#ifdef _WIN32
		// Datagrams that never stop arriving leave the receiver's own watches their turn.
		void a_flooded_port_returns_to_the_watches(const std::filesystem::path& directory)
		{
			auto& match = *runtime.m_match;
			WSADATA wsa{};
			check(::WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
			struct loopback
			{
				SOCKET sender = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP), receiver = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
				~loopback()
				{
					::closesocket(sender);
					::closesocket(receiver);
					::WSACleanup();
				}
			} sockets;
			sockaddr_in bound{};
			bound.sin_family = AF_INET;
			bound.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
			int bound_len = static_cast<int>(sizeof(bound));
			const int room = 1 << 20;
			check(::setsockopt(sockets.receiver, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&room), sizeof(room)) == 0);
			check(::bind(sockets.receiver, reinterpret_cast<const sockaddr*>(&bound), bound_len) == 0 && pbd::socket::nonblocking(sockets.receiver));
			check(::getsockname(sockets.receiver, reinterpret_cast<sockaddr*>(&bound), &bound_len) == 0);
			constexpr u32 pass = session_runtime::peer_receiver::datagrams_per_pass;
			for (u32 count = 0; count < 2 * pass; ++count)
				check(::sendto(sockets.sender, "x", 1, 0, reinterpret_cast<const sockaddr*>(&bound), bound_len) == 1);
			session_runtime::peer_receiver receiver{match.peer, directory, sockets.receiver, true};
			receiver.receive_available(sockets.receiver);
			check(match.peer.link.recovery.get().socket.datagrams == pass, "one pass read every datagram there was");
			receiver.receive_available(sockets.receiver);
			receiver.receive_available(sockets.receiver);
			check(match.peer.link.recovery.get().socket.datagrams == 2 * pass);
		}
#endif

		// A locked set (Ranked): the other seat's reports and its lead are checked once this seat's delay applies, and only
		// counted.
		void locked_set_counts_the_other_seat()
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			engine.input_sequence.resize(128);
			engine.history.extend(engine.extent(), playback.match_replay.requested);
			match.peer.delay_locked = true;
			match.peer.input_delay = 2;
			check(observe_delay_word(pbd::set_delay::report(0, 2), 10, 20) && match.peer.delay_mismatch == 0 && match.peer.remote_reported == 3);
			check(observe_delay_word(pbd::set_delay::report(0, 0), 20, 21) && match.peer.delay_mismatch == 1 && !match.peer.fault,
				"another delay is counted and the set goes on");
			check(observe_delay_word(pbd::set_delay::report(0, 1), 15, 22) && match.peer.delay_mismatch == 1, "an older report is not read");
			match.peer.delay_locked = false;
			check(observe_delay_word(pbd::set_delay::report(0, 0), 30, 23) && match.peer.delay_mismatch == 1, "an unlocked set checks nothing");
			match.peer.delay_locked = true;
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			bool correction = false;
			const auto lead_at = [&](u32 index, s32 newest)
			{
				session_runtime::tick_dispatch tick{call, index, engine.sample_at(index)};
				session_runtime::peer_boundary_steps steps{tick, correction};
				steps.lockstep = false;
				match.peer.sync.remote_boundary = index;
				match.peer.sync.remote_boundary_us = 1;
				match.peer.remote_newest = newest;
				steps.check_locked_lead();
				return match.peer.lead_short;
			};
			check(lead_at(40, 42) == 0 && lead_at(41, 42) == 0, "one short boundary is not counted");
			check(lead_at(42, 43) == 1 && lead_at(43, 44) == 2, "two or more in a row are");
			check(lead_at(44, 46) == 2 && lead_at(45, 46) == 2, "a full lead starts the run again");
		}
	};
} // namespace pbd::test

#ifdef _WIN32
PBD_TEST(PbdPeerWait, LockstepQueuesLookaheadBeforeItsNetworkTransit)
{
	for (const u32 delay : {0u, 1u, 3u, 5u, 6u})
		for (const u32 rtt : {40000u, 68000u, 83000u, 125000u})
			for (const bool rule : {false, true})
				for (const u32 role : {0u, 1u})
				{
					lobby_test_state::sample_document test(450);
					pbd::test::peer_wait_fixture(test.directory).lockstep_phase_inputs(delay, rtt, rule, role);
				}
}

PBD_TEST(PbdPeerWait, ZeroDelayLeadsBetweenRoundsAndDropsTheLeadBeforeTheFight)
{
	for (const u32 rtt : {10000u, 43000u, 49000u, 68000u, 125000u})
		for (const u32 role : {0u, 1u})
		{
			lobby_test_state::sample_document test(455);
			pbd::test::round_call_memory memory;
			pbd::test::peer_wait_fixture(test.directory).play_round_break({0, rtt, role});
		}
}

PBD_TEST(PbdPeerWait, ZeroDelayLeadDrainsInTheFightWithoutARoundCall)
{
	for (const u32 rtt : {10000u, 43000u, 68000u, 125000u})
		for (const u32 role : {0u, 1u})
		{
			lobby_test_state::sample_document test(456);
			pbd::test::round_call_memory memory;
			pbd::test::peer_wait_fixture(test.directory).play_round_break({0, rtt, role, false});
		}
}

PBD_TEST(PbdPeerWait, ZeroDelayLeadReturnsAfterARoundCallThatEndsEarly)
{
	for (const u32 rtt : {10000u, 43000u, 68000u})
	{
		lobby_test_state::sample_document test(457);
		pbd::test::round_call_memory memory;
		pbd::test::peer_wait_fixture(test.directory).play_round_break({0, rtt, 0, true, 20});
	}
}

PBD_TEST(PbdPeerWait, ChangingDelayAcrossRoundsNeverRewritesSentInput)
{
	for (const u32 role : {0u, 1u})
		for (const u32 delay : {0u, 1u, 2u, 3u})
		{
			lobby_test_state::sample_document test(458);
			pbd::test::round_call_memory memory;
			pbd::test::peer_wait_fixture(test.directory).play_round_break({delay, role ? 150000u : 100000u, role}, 3 - delay);
		}
}

PBD_TEST(PbdPeerWait, ADelayedSetKeepsItsScheduleThroughTheRoundCall)
{
	for (const u32 delay : {1u, 2u, 3u, 5u})
		for (const u32 rtt : {43000u, 83000u})
		{
			lobby_test_state::sample_document test(458);
			pbd::test::round_call_memory memory;
			pbd::test::peer_wait_fixture(test.directory).play_round_break({delay, rtt, 0});
		}
}

// With the throw-break rule on, a seat's escapes read its word L ticks ahead, so a change at the round call never goes below
// the opening lookahead: below it the word would not be fixed when an escape is read.
PBD_TEST(PbdPeerWait, ALoweredRoundDelayKeepsTheThrowBreakLookahead)
{
	for (const u32 role : {0u, 1u})
		for (const u32 lowered : {0u, 1u})
		{
			lobby_test_state::sample_document test(458);
			pbd::test::round_call_memory memory;
			pbd::test::peer_wait_fixture(test.directory).play_round_break({2, role ? 150000u : 100000u, role, true, 0, true}, lowered);
		}
}

// A Ranked set keeps its delay: a change queued for the round call is never applied.
PBD_TEST(PbdPeerWait, ALockedSetNeverAppliesAStep)
{
	for (const u32 role : {0u, 1u})
	{
		lobby_test_state::sample_document test(458);
		pbd::test::round_call_memory memory;
		pbd::test::peer_wait_fixture(test.directory).play_round_break({2, 100000u, role, true, 0, false, true}, 0);
	}
}

namespace
{
	// Pads for the per-seat runs: a new word every fourth boundary, held for the last eight boundaries.
	u16 every_fourth(u32 b)
	{
		constexpr std::array<u16, 5> words{0x0010, 0x0020, 0x0040, 0x0080, 0x1000};
		return words[(std::min(b, 232u) / 4) % 5];
	}
	// A new word every boundary until 60, then held until 120, then changing again; held at the end.
	u16 busy_then_held(u32 b)
	{
		if (b < 60)
			return b % 2 ? 0x0010 : 0x0020;
		if (b < 120 || b >= 232)
			return 0x0080;
		return b % 3 ? 0x0080 : 0x0040;
	}
} // namespace

// A raise during a fight waits for a steady pad, then repeats the held word for one tick: no press grows, no word that was
// sent moves, and every change of the pad still runs in order.
PBD_TEST(PbdPeerWait, AMidFightRaiseRepeatsOneSteadyFrame)
{
	for (const u32 role : {0u, 1u})
		for (const u32 delay : {1u, 2u})
		{
			lobby_test_state::sample_document test(459);
			pbd::test::round_call_memory memory;
			pbd::test::peer_wait_fixture fixture(test.directory);
			const auto run = fixture.play_seat_steps(role, delay, busy_then_held, {{30, delay + 1}});
			u32 landed = 0;
			for (u32 b = run.first; b < run.end && !landed; ++b)
				if (run.delay_at[b] != delay)
					landed = b;
			pbd::test::check(landed == 61 && run.delay_at[landed] == delay + 1, "the raise waits for a steady pad");
			pbd::test::check(run.fills == run.fills_before + 1, "exactly one tick is filled");
			const u32 filled = landed + delay;
			pbd::test::check(run.ran[filled - 1] == 0x0080 && run.ran[filled] == 0x0080 && run.ran[filled + 1] == 0x0080,
				"the filled tick repeats a held frame");
			for (u32 b = landed; b < run.end; ++b)
				pbd::test::check(run.delay_at[b] == delay + 1);
			pbd::test::peer_wait_fixture::check_no_change_lost(run, busy_then_held, delay);
		}
}

// A lower during a fight lands where the queue is settled; a changed sample keeps the old lead and a repeated one is dropped,
// one frame at a time, and nothing is filled or lost.
PBD_TEST(PbdPeerWait, AMidFightLowerDropsOnlyARepeatedSample)
{
	for (const u32 role : {0u, 1u})
	{
		lobby_test_state::sample_document test(460);
		pbd::test::round_call_memory memory;
		pbd::test::peer_wait_fixture fixture(test.directory);
		const auto run = fixture.play_seat_steps(role, 3, every_fourth, {{40, 1}});
		pbd::test::check(run.delay_at[39] == 3 && run.delay_at[run.end - 1] == 1, "the delay steps down to the request");
		for (u32 b = 41; b < run.end; ++b)
			pbd::test::check(run.delay_at[b] <= run.delay_at[b - 1] && run.delay_at[b] + 1 >= run.delay_at[b - 1], "one frame per boundary");
		pbd::test::check(run.fills == run.fills_before, "a lower fills nothing");
		pbd::test::check(run.redundant >= 2, "repeated samples are what a lower drops");
		pbd::test::peer_wait_fixture::check_no_change_lost(run, every_fourth, 3);
	}
}

// A press carried from a dropped sample joins the next assigned one, so a raise waits until none is pending: the filled frame
// then copies a frame that ran, and the carried press is not doubled.
PBD_TEST(PbdPeerWait, ARaiseWaitsWhileAnEdgeIsCarried)
{
	lobby_test_state::sample_document test(465);
	pbd::test::round_call_memory memory;
	pbd::test::peer_wait_fixture fixture(test.directory);
	const auto run = fixture.play_seat_steps(0, 1, [](u32) -> u16
		{
			return 0x0080;
		},
		{{40, 2}}, 120, [](u32 index, pbd::session_runtime::peer_state& peer)
		{
			if (index == 40)
				peer.live.edge_carry = 0x0010;
		});
	pbd::test::check(run.delay_at[40] == 1 && run.delay_at[41] == 1, "no raise while the press is carried, nor on the frame it ran in");
	pbd::test::check(run.delay_at[42] == 2 && run.fills == run.fills_before + 1, "then one steady frame is repeated");
	pbd::test::check(run.ran[41] == 0x0090 && run.ran[42] == 0x0080 && run.ran[43] == 0x0080 && run.ran[44] == 0x0080,
		"the carried press runs once");
}

// Crossing delay 0 moves the assignment between the boundary and the input choice, in both directions, without fixing a
// tick twice.
PBD_TEST(PbdPeerWait, ZeroAndOneSwapMidFightWithoutAssigningATickTwice)
{
	for (const u32 role : {0u, 1u})
	{
		lobby_test_state::sample_document test(461);
		pbd::test::round_call_memory memory;
		pbd::test::peer_wait_fixture fixture(test.directory);
		const auto run = fixture.play_seat_steps(role, 1, every_fourth, {{40, 0}, {120, 1}});
		u32 zero_at = 0, one_at = 0;
		for (u32 b = run.first; b < run.end; ++b)
		{
			if (!zero_at && run.delay_at[b] == 0)
				zero_at = b;
			if (zero_at && !one_at && run.delay_at[b] == 1)
				one_at = b;
		}
		pbd::test::check(zero_at == 40 && one_at == 121, "both changes land: the raise on the first steady pad");
		pbd::test::peer_wait_fixture::check_no_change_lost(run, every_fourth, 1);
	}
}

// A friend room has no set channel; with per-seat delay Select + Triangle and the in-game menu still change the delay, and
// neither reaches the game.
PBD_TEST(PbdPeerWait, FriendRoomSeatModeStepsWithoutASetChannel)
{
	lobby_test_state::sample_document test(462);
	pbd::test::round_call_memory memory;
	pbd::test::peer_wait_fixture fixture(test.directory);
	const auto run = fixture.play_seat_steps(0, 1, [](u32 b) -> u16
		{
			return b >= 50 && b <= 52 ? 0x0110 : 0;
		},
		{{100, 3}});
	pbd::test::check(run.delay_at[49] == 1 && run.delay_at[60] == 2, "Select + Triangle steps the delay");
	pbd::test::check(run.delay_at[99] == 2 && run.delay_at[run.end - 1] == 3, "the menu's request lands");
	for (u32 t = run.first; t < run.end; ++t)
		pbd::test::check(run.ran[t] == 0, "neither Select nor the shortcut's Triangle reaches the game");
}

PBD_TEST(PbdPeerWait, SeatDelaysApplyEachOwnDelayAtTheOpening)
{
	lobby_test_state::sample_document test(463);
	pbd::test::peer_wait_fixture(test.directory).seat_delays_open_at_their_own();
}

PBD_TEST(PbdPeerWait, ALockedSetCountsTheOtherSeatsDelayAndLead)
{
	lobby_test_state::sample_document test(464);
	pbd::test::peer_wait_fixture(test.directory).locked_set_counts_the_other_seat();
}
#endif

PBD_TEST(PbdPeerWait, ProtectedWaitsHonorTheLobbyEnding)
{
	using fixture = pbd::test::peer_wait_fixture;
	for (const auto enter : {&fixture::end_start_wait, &fixture::end_input_wait, &fixture::end_exit_gate})
	{
		lobby_test_state::sample_document test(440);
		{
			std::ofstream file(test.directory / "set-command-1.json", std::ios::binary);
			file << R"({"schema":"pbd-set-contract-1","serial":1,"sessionId":"session-test","setId":"set-test","type":"end_set","reason":"left"})";
			pbd::test::check(file.good());
		}
		pbd::test::peer_wait_fixture wait(test.directory);
		(wait.*enter)();
		pbd::test::check(pbd::set_channel::detail::is(test.read(1).find("type"), "command_applied"));
	}
}

PBD_TEST(PbdPeerWait, AFightHeldByAPcThatIsStillHeardOffersLeave)
{
	lobby_test_state::sample_document test(471);
	pbd::test::peer_wait_fixture(test.directory).stalled_fight_offers_leave(test.directory);
}

PBD_TEST(PbdPeerWait, AnExitGateHeldForTheOtherPcEndsAfterItsLease)
{
	lobby_test_state::sample_document test(455);
	pbd::test::peer_wait_fixture(test.directory).exit_gate_hold_lease();
}

PBD_TEST(PbdPeerWait, AReadyIndexAtTheTopOfItsRangeKeepsTheExitGateClosed)
{
	lobby_test_state::sample_document test(456);
	pbd::test::peer_wait_fixture(test.directory).exit_gate_far_ready_index();
}

PBD_TEST(PbdPeerWait, AStopDuringTheStartWaitEndsTheSessionBeforeTheLauncherEndsTheGame)
{
	lobby_test_state::sample_document test(459);
	pbd::test::peer_wait_fixture(test.directory).stop_during_wait(pbd::test::peer_wait_fixture::held_wait::start, test.directory);
}

PBD_TEST(PbdPeerWait, AStopDuringAnInputHoldEndsTheSessionBeforeTheLauncherEndsTheGame)
{
	lobby_test_state::sample_document test(460);
	pbd::test::peer_wait_fixture(test.directory).stop_during_wait(pbd::test::peer_wait_fixture::held_wait::input, test.directory);
}

PBD_TEST(PbdPeerWait, AStopAtTheSegmentBarrierEndsTheSessionBeforeTheLauncherEndsTheGame)
{
	lobby_test_state::sample_document test(461);
	pbd::test::peer_wait_fixture(test.directory).stop_during_wait(pbd::test::peer_wait_fixture::held_wait::segment, test.directory);
}

PBD_TEST(PbdPeerWait, AStopAtTheExitGateEndsTheSessionBeforeTheLauncherEndsTheGame)
{
	lobby_test_state::sample_document test(462);
	pbd::test::peer_wait_fixture(test.directory).stop_during_wait(pbd::test::peer_wait_fixture::held_wait::exit_gate, test.directory);
}

#ifdef _WIN32
PBD_TEST(PbdPeerWait, AParkedOwnerSendsTheSessionEnd)
{
	lobby_test_state::sample_document test(449);
	pbd::test::peer_wait_fixture(test.directory).parked_owner_sends_the_end();
}
#endif

PBD_TEST(PbdPeerWait, LoadingCoverAndMuteEndAtTheVsFrame)
{
	lobby_test_state::sample_document test(447);
	pbd::test::peer_wait_fixture(test.directory).loading_cover_and_mute();
}

PBD_TEST(PbdPeerWait, FastReplayPublicationUsesTheCurrentMatch)
{
	lobby_test_state::sample_document test(448);
	pbd::test::peer_wait_fixture(test.directory).fast_replay_publication();
}

PBD_TEST(PbdPeerWait, StartWaitPreservesReadinessFaultAndCallbackOwnership)
{
	using control = pbd::test::peer_wait_fixture::start_control;
	for (const auto value : {control::ready, control::fault, control::stop, control::recovery})
	{
		lobby_test_state::sample_document test(445);
		pbd::test::peer_wait_fixture(test.directory).start_wait_control(value);
	}
}

PBD_TEST(PbdPeerWait, AnEndingWithAFailedAcknowledgementStillEndsTheStart)
{
	lobby_test_state::sample_document test(446);
	{
		std::ofstream file(test.directory / "set-command-1.json", std::ios::binary);
		file << R"({"schema":"pbd-set-contract-1","serial":1,"sessionId":"session-test","setId":"set-test","type":"end_set","reason":"left"})";
		pbd::test::check(file.good());
	}
	std::filesystem::create_directory(test.directory / "set-event-1.json");
	pbd::test::peer_wait_fixture(test.directory).end_unacknowledged_start();
}

PBD_TEST(PbdPeerWait, AnEmptyLobbyRetainsTheProtectedRecoveryBudget)
{
	lobby_test_state::sample_document test(442);
	pbd::test::peer_wait_fixture(test.directory).recovery_budget();
}

PBD_TEST(PbdPeerWait, QuitEligibilityPrecedesTheShutdownDrain)
{
	for (const bool window_close : {true, false})
	{
		lobby_test_state::sample_document test(443);
		pbd::test::peer_wait_fixture(test.directory).quit_after_drain(window_close);
		const auto event = test.read(1);
		pbd::test::check(pbd::set_channel::detail::is(event.find("type"), "leave"));
		pbd::test::check(pbd::set_channel::detail::is(event.find("action"), "leave_seat"));
		pbd::test::check(pbd::set_channel::detail::is(event.find("cause"), window_close ? "window_closed" : "start_select"));
	}
}

PBD_TEST(PbdPeerWait, ShutdownPreservesNeutralEndDecisions)
{
	using control = pbd::test::peer_wait_fixture::quit_control;
	for (const auto value : {control::silent, control::peer_end, control::guard, control::invalidation, control::lobby_end, control::waiting})
	{
		lobby_test_state::sample_document test(444);
		pbd::test::peer_wait_fixture(test.directory).neutral_quit(value);
		if (value == control::waiting)
			pbd::test::check(pbd::set_channel::detail::is(test.read(1).find("action"), "peer_wait"));
	}
}

PBD_TEST(PbdPeerTiming, AutomaticZeroUsesTheSmallestMeasuredRoundTrip)
{
	lobby_test_state::sample_document test(454);
	pbd::test::peer_wait_fixture(test.directory).automatic_zero_delay();
}

PBD_TEST(PbdPeerWait, ZeroSessionDelaySkipsOnlyTheFreshInputWait)
{
	lobby_test_state::sample_document test(453);
	pbd::test::peer_wait_fixture(test.directory).fresh_input_wait_at_zero_delay();
}

PBD_TEST(PbdPeerTiming, BothClocksAgreeAcrossPlayerPings)
{
	lobby_test_state::sample_document test(451);
	pbd::test::peer_wait_fixture(test.directory).timing_at_player_pings();
}

PBD_TEST(PbdPeerTiming, HalfRateReportRemainsBehindAndGrantsVblanks)
{
	lobby_test_state::sample_document test(452);
	pbd::test::peer_wait_fixture(test.directory).timing_report_catchup();
}

#ifdef _WIN32
PBD_TEST(PbdTickHold, APlayersGameIsNeverHeldForTheTickProbes)
{
	lobby_test_state::sample_document test(459);
	pbd::test::peer_wait_fixture(test.directory).tick_probe_hold();
}
#endif

PBD_TEST(PbdCorrectedRow, AGameThatDoesNotAskForSyscallTimingKeepsNone)
{
	lobby_test_state::sample_document test(459);
	pbd::test::peer_wait_fixture(test.directory).corrected_row_without_syscall_timing();
}

PBD_TEST(PbdWatchEnd, AClosedWindowStopsTheWatchAndAnEarlierGuardKeepsItsName)
{
	using first_end = pbd::test::peer_wait_fixture::watch_end;
	for (const auto first : {first_end::window_closed, first_end::guard_then_window_closed})
	{
		lobby_test_state::sample_document test(459);
		const auto report = pbd::test::peer_wait_fixture(test.directory).end_watch(test.directory, first);
		const bool closed = first == first_end::window_closed;
		pbd::test::check(pbd::set_channel::detail::is(report.find("type"), closed ? "stopped" : "refused"));
		pbd::test::check(pbd::set_channel::detail::is(report.find("reason"), closed ? "window_closed" : "emulation_generation_changed"));
	}
}

PBD_TEST(PbdWatchEnd, AWindowClosedDuringTheInputWaitStopsTheWatchUnlessTheSessionEndedFirst)
{
	for (const bool writer_failed_first : {false, true})
	{
		lobby_test_state::sample_document test(460);
		const auto report = pbd::test::peer_wait_fixture(test.directory).close_waiting_watch(test.directory, writer_failed_first);
		pbd::test::check(pbd::set_channel::detail::is(report.find("type"), writer_failed_first ? "refused" : "stopped"));
		pbd::test::check(pbd::set_channel::detail::is(report.find("reason"), writer_failed_first ? "output_failed" : "window_closed"));
	}
}

PBD_TEST(PbdPeerTiming, ABoundaryCountsOnlyWithItsInputs)
{
	lobby_test_state::sample_document test(474);
	pbd::test::peer_wait_fixture(test.directory).a_boundary_counts_with_its_inputs();
}

PBD_TEST(PbdPeerWait, ASegmentRefusesAFrameCounterOutOfReach)
{
	lobby_test_state::sample_document test(475);
	pbd::test::peer_wait_fixture(test.directory).segment_counter_stays_in_reach();
}

PBD_TEST(PbdPeerWait, ABarrierFollowsAPcThatHasLeftItAgain)
{
	for (const bool first_lost : {false, true})
	{
		lobby_test_state::sample_document test(478);
		pbd::test::peer_wait_fixture(test.directory).a_barrier_follows_a_pc_that_left_it(first_lost);
	}
}

#ifdef _WIN32
PBD_TEST(PbdPeerWait, AFloodedPortStillReturnsToTheWatches)
{
	lobby_test_state::sample_document test(476);
	pbd::test::peer_wait_fixture(test.directory).a_flooded_port_returns_to_the_watches(test.directory);
}
#endif

PBD_TEST(PbdSessionHistory, AWatchRefusesAHoleNoPlayersGameCouldMake)
{
	lobby_test_state::sample_document test(477);
	pbd::test::peer_wait_fixture(test.directory).watch_refuses_a_long_hole(test.directory);
}

PBD_TEST(PbdPeerInput, AWordTheOtherPcHasNotSentIsPredictedUntilItArrives)
{
	// A press held across the other PC's stall, and a press that begins while it is behind.
	for (const auto& [before, after] : {std::pair<u16, u16>{0x2000, 0x2000}, std::pair<u16, u16>{0, 0x2000}})
	{
		lobby_test_state::sample_document test(463);
		pbd::test::peer_wait_fixture(test.directory).unsent_words_stay_predicted(before, after);
	}
}

PBD_TEST(PbdSessionHistory, AWatchOutlastsItsInputScript)
{
	lobby_test_state::sample_document test(459);
	pbd::test::peer_wait_fixture(test.directory).watch_outlasts_its_script();
}

PBD_TEST(PbdSessionHistory, ALiveWatchInTheSharedReplayGameRollsItsHistory)
{
	lobby_test_state::sample_document test(465);
	pbd::test::peer_wait_fixture(test.directory).live_watch_in_the_replay_game_rolls_its_history();
}

PBD_TEST(PbdSessionHistory, ALiveWatchInTheSharedReplayGameIsRecordedPastTheReplaysLastRow)
{
	lobby_test_state::sample_document test(465);
	pbd::test::peer_wait_fixture(test.directory).live_watch_in_the_replay_game_writes_past_the_replays_last_row();
}

PBD_TEST(PbdBootStop, ASessionWithoutAPeerEndsOnTheLaunchersStop)
{
	lobby_test_state::sample_document test(464);
	pbd::test::peer_wait_fixture(test.directory).session_without_peer_answers_stop(test.directory);
}

PBD_TEST(PbdBootStop, PracticeEndsOnTheLaunchersStopAsExitPracticeDoes)
{
	{
		lobby_test_state::sample_document test(466);
		pbd::test::peer_wait_fixture(test.directory).practice_ends_on_the_launchers_stop(test.directory, 16, false);
	}
	lobby_test_state::sample_document test(467);
	pbd::test::peer_wait_fixture(test.directory).practice_ends_on_the_launchers_stop(test.directory, 17, true);
}
