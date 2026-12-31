#include "failing_allocations.h"
#include "peer_match_fixture.h"
#include "Emu/PBD/emulator/peer/pbd_peer_boundary_steps.h"
#include "Emu/PBD/emulator/rollback/pbd_rollback_tick_dispatch.h"
#include "Emu/PBD/core/display/pbd_settings_controller.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/input/pbd_controller_mapper.h"
#include "Emu/PBD/core/peer/pbd_set_delay.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <new>
#include <optional>
#include <utility>
#include <vector>

using namespace pbd;
using namespace pbd::session_runtime;
using pbd::test::check;
using pbd::test::peer_match_fixture;
using pbd::test::round_call_memory;

namespace
{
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

	constexpr u32 break_first = 16, break_knockout = 40, break_lockstep = 43, break_fight = 280, break_end = 330;
	constexpr u16 punch = 0x0010, kick = 0x0020, skip = 0x0040, hold = 0x0080, tap = 0x0100, back = 0x8000;

	// The pad at each boundary. `lead` is the lockstep lead, which places the presses around the round's first tick.
	u16 break_sample(u32 b, u32 lead)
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
		lobby_test_state::sample_document test;
		const round_call_memory memory;
		peer_match_fixture session(test.directory);
		auto& engine = session.engine();
		auto& match = session.match();
		auto& playback = session.playback();
		engine.rows.inputs.resize(1024);
		engine.rows.extend(playback.match_replay.requested);
		match.peer.role = set.role;
		match.peer.live.enabled = true;
		match.peer.delay.input_delay = set.delay;
		match.peer.prediction.arrival_delay = 2;
		engine.round_lifecycle = true;
		match.peer.rtt.ring_count = 8;
		std::fill_n(match.peer.rtt.ring.begin(), 8, set.round_trip_us);
		engine.throw_break.configure_peer(set.rule ? throw_break::setting::on : throw_break::setting::off, true, set.delay);
		session_runtime::refresh_delay_floor(match.peer.delay, match.peer.role, engine.throw_break);
		match.peer.delay.choice.locked = set.locked;
		// The delay the round call applies: never below the floor, and none in a locked set.
		const u32 next = next_delay > 3 ? next_delay : set.locked ? set.delay :
		                                                            std::max(next_delay, match.peer.delay.choice.floor);
		const u32 transit = std::clamp<u32>(static_cast<u32>(std::ceil((set.round_trip_us / 2.0 + 8000.0) / frame_period_us)), 1, 6);
		const u32 lead = std::max(set.delay, engine.throw_break.peer_lookahead[set.role] + transit);
		const u32 called = break_fight - set.call_early; // the tick the round call counts to
		std::vector<u16> ran(break_end), sent_word(1024);
		std::vector<u32> sent_at(1024, ~u32{0});
		match.peer.prediction.use_arrived = true;
		match.peer.confirmation.scan_from = break_first;
		engine.carried.last_fight_index = break_first - 1;
		for (u32 index = break_first; index < break_end; ++index)
		{
			auto call = session.make_boundary();
			// What the game holds when this boundary is entered: the round call counts one per update and the update that
			// reads 169 is the first of the fight.
			if (next_delay <= 3 && index == break_knockout)
				match.peer.delay.choice.pending = next_delay + 1;
			const bool fighting = index <= break_knockout || index >= break_fight;
			const bool counting = set.call_seen && index + 169 >= called && index < break_fight;
			vm::write32(round_call_memory::scene, 17);
			vm::write32(round_call_memory::pending, fighting ? 5 : counting ? 4 :
																			  3);
			vm::write32(round_call_memory::counter, counting || (set.call_seen && fighting) ? index + 169 - called : 0);
			engine.rows.claim_match(index) = 1;
			engine.next_index = index;
			engine.rows.peer_remote_arrival.claim(index) = static_cast<s32>(index); // the round's end rests on known words
			engine.rows.entry_sampled.claim(index) = 1;
			engine.rows.entry_sample.claim(index) = break_sample(index, lead);
			auto& row = engine.rows.claim_sample(index);
			row.entry_seen = true;
			call.choose_peer_input(index, row);
			ran[index] = row.raw[set.role];
			// The tick record: a boundary entered after a fight update is a fight boundary.
			if (index <= break_knockout || index > break_fight)
				engine.carried.last_fight_index = index;
			call.peer().assign_phase_delay(index, row, index < match.peer.window_begin || call.readiness().phase_lockstep(index));
			if (next_delay <= 3)
				check(
					match.peer.delay.input_delay == (index + 169 < called ? set.delay : next), "the delay changes only at the round call, to an allowed value");
			peer_message::input_message packet;
			call.peer().append_outgoing_inputs(packet, index);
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
			check(ran[index] == engine.rows.live_inputs[index] && sent_at[index] != ~u32{0} && sent_word[index] == ran[index],
				"the tick runs the word the other PC was sent for it");
		}
		check(match.peer.live.entry_merged == 0 && match.peer.live.forced == 0);

		if (next_delay <= 3)
		{
			check(set.locked == (match.peer.delay.choice.pending != 0), "a locked set leaves the queued change unapplied");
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
} // namespace

PBD_TEST(PbdPeerDelay, ZeroDelayLeadsBetweenRoundsAndDropsTheLeadBeforeTheFight)
{
	for (const u32 rtt : {10000u, 43000u, 49000u, 68000u, 125000u})
		for (const u32 role : {0u, 1u})
			play_round_break({.delay = 0, .round_trip_us = rtt, .role = role});
}

PBD_TEST(PbdPeerDelay, ZeroDelayLeadDrainsInTheFightWithoutARoundCall)
{
	for (const u32 rtt : {10000u, 43000u, 68000u, 125000u})
		for (const u32 role : {0u, 1u})
			play_round_break({.delay = 0, .round_trip_us = rtt, .role = role, .call_seen = false});
}

PBD_TEST(PbdPeerDelay, ZeroDelayLeadReturnsAfterARoundCallThatEndsEarly)
{
	for (const u32 rtt : {10000u, 43000u, 68000u})
		play_round_break({.delay = 0, .round_trip_us = rtt, .call_early = 20});
}

PBD_TEST(PbdPeerDelay, ChangingDelayAcrossRoundsNeverRewritesSentInput)
{
	for (const u32 role : {0u, 1u})
		for (const u32 delay : {0u, 1u, 2u, 3u})
			play_round_break({.delay = delay, .round_trip_us = role ? 150000u : 100000u, .role = role}, 3 - delay);
}

PBD_TEST(PbdPeerDelay, ADelayedSetKeepsItsScheduleThroughTheRoundCall)
{
	for (const u32 delay : {1u, 2u, 3u, 5u})
		for (const u32 rtt : {43000u, 83000u})
			play_round_break({.delay = delay, .round_trip_us = rtt});
}

// With the throw-break rule on, a seat's escapes read its word L ticks ahead, so a change at the round call never goes below
// the opening lookahead: below it the word would not be fixed when an escape is read.
PBD_TEST(PbdPeerDelay, ALoweredRoundDelayKeepsTheThrowBreakLookahead)
{
	for (const u32 role : {0u, 1u})
		for (const u32 lowered : {0u, 1u})
			play_round_break({.delay = 2, .round_trip_us = role ? 150000u : 100000u, .role = role, .rule = true}, lowered);
}

// A Ranked set keeps its delay: a change queued for the round call is never applied.
PBD_TEST(PbdPeerDelay, ALockedSetNeverAppliesAStep)
{
	for (const u32 role : {0u, 1u})
		play_round_break({.delay = 2, .round_trip_us = 100000, .role = role, .locked = true}, 0);
}

namespace
{
	// Per-seat delay through a fight with no set channel, as in a friend room: each boundary's pad passes the production
	// filter (the shortcut and the in-game menu's request land there), the input choice and the assignment run as play runs
	// them, and every word sent is checked against what the tick then runs. `asks` are the menu's requests by boundary.
	struct seat_steps
	{
		std::vector<u16> ran;
		std::vector<u32> delay_at;
		u32 first = 16, end = 0, fills_before = 0, fills = 0, redundant = 0;
	};

	seat_steps play_seat_steps(u32 role, u32 delay, const std::function<u16(u32)>& pad, const std::vector<std::pair<u32, u32>>& asks,
		u32 end = 240, const std::function<void(u32, session_runtime::peer_state&)>& before = {},
		std::vector<peer_message::input_message>* sent = nullptr)
	{
		lobby_test_state::sample_document test;
		const round_call_memory memory;
		peer_match_fixture session(test.directory);
		auto& engine = session.engine();
		auto& match = session.match();
		auto& playback = session.playback();
		engine.rows.inputs.resize(1024);
		engine.rows.extend(playback.match_replay.requested);
		match.lobby.set.reset();
		match.peer.role = role;
		match.peer.live.enabled = true;
		match.peer.delay.input_delay = delay;
		match.peer.prediction.arrival_delay = 2;
		match.peer.delay.opponent_delay = 3;
		engine.throw_break.configure_peer(throw_break::setting::off, true, std::nullopt);
		engine.throw_break.apply_delays(role, delay, 3);
		session_runtime::refresh_delay_floor(match.peer.delay, match.peer.role, engine.throw_break);
		seat_steps out;
		out.end = end;
		out.ran.resize(end);
		out.delay_at.resize(end);
		std::vector<u16> sent_word(1024);
		std::vector<u32> sent_at(1024, ~u32{0});
		for (u32 index = out.first; index < end; ++index)
		{
			auto call = session.make_boundary();
			for (const auto& [at, value] : asks)
				if (at == index)
					set_delay::request(value);
			if (index == out.first + 8)
				out.fills_before = match.peer.live.fills;
			engine.rows.claim_match(index) = 1;
			engine.next_index = index;
			engine.rows.entry_sampled.claim(index) = 1;
			engine.rows.entry_sample.claim(index) = call.peer().filter_local_sample(pad(index), index);
			if (before)
				before(index, match.peer);
			auto& row = engine.rows.claim_sample(index);
			row.entry_seen = true;
			call.choose_peer_input(index, row);
			out.ran[index] = row.raw[role];
			call.peer().assign_phase_delay(index, row, false);
			out.delay_at[index] = match.peer.delay.input_delay;
			peer_message::input_message packet;
			call.peer().append_outgoing_inputs(packet, index);
			if (sent)
				sent->push_back(packet);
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
		set_delay::take_request();
		return out;
	}

	// The run of distinct words, in order: a change of the pad is never lost or reordered when it runs.
	std::vector<u16> changes(const std::vector<u16>& words, u32 from, u32 to)
	{
		std::vector<u16> out;
		for (u32 t = from; t < to; ++t)
			if (out.empty() || out.back() != words[t])
				out.push_back(words[t]);
		return out;
	}

	void check_no_change_lost(const seat_steps& run, const std::function<u16(u32)>& pad, u32 opening_delay)
	{
		std::vector<u16> pads(run.end);
		for (u32 b = run.first; b < run.end; ++b)
			pads[b] = pad(b);
		const auto played = changes(run.ran, run.first + opening_delay, run.end), pressed = changes(pads, run.first, run.end);
		check(played == pressed,
			"every change of the pad runs, in order");
	}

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
PBD_TEST(PbdPeerDelay, AMidFightRaiseRepeatsOneSteadyFrame)
{
	for (const u32 role : {0u, 1u})
		for (const u32 delay : {1u, 2u})
		{
			const auto run = play_seat_steps(role, delay, busy_then_held, {{30, delay + 1}});
			u32 landed = 0;
			for (u32 b = run.first; b < run.end && !landed; ++b)
				if (run.delay_at[b] != delay)
					landed = b;
			check(landed == 61 && run.delay_at[landed] == delay + 1, "the raise waits for a steady pad");
			check(run.fills == run.fills_before + 1, "exactly one tick is filled");
			const u32 filled = landed + delay;
			check(run.ran[filled - 1] == 0x0080 && run.ran[filled] == 0x0080 && run.ran[filled + 1] == 0x0080,
				"the filled tick repeats a held frame");
			for (u32 b = landed; b < run.end; ++b)
				check(run.delay_at[b] == delay + 1);
			check_no_change_lost(run, busy_then_held, delay);
		}
}

// A lower during a fight lands where the queue is settled; a changed sample keeps the old lead and a repeated one is dropped,
// one frame at a time, and nothing is filled or lost.
PBD_TEST(PbdPeerDelay, AMidFightLowerDropsOnlyARepeatedSample)
{
	for (const u32 role : {0u, 1u})
	{
		const auto run = play_seat_steps(role, 3, every_fourth, {{40, 1}});
		check(run.delay_at[39] == 3 && run.delay_at[run.end - 1] == 1, "the delay steps down to the request");
		for (u32 b = 41; b < run.end; ++b)
			check(run.delay_at[b] <= run.delay_at[b - 1] && run.delay_at[b] + 1 >= run.delay_at[b - 1], "one frame per boundary");
		check(run.fills == run.fills_before, "a lower fills nothing");
		check(run.redundant >= 2, "repeated samples are what a lower drops");
		check_no_change_lost(run, every_fourth, 3);
	}
}

PBD_TEST(PbdPeerDelay, BothSeatsPlayEveryChangeUntilRepeatsDrainAManualDecrease)
{
	const auto pad = [](u32 b) -> u16
	{
		if (b < 200)
			return b % 2 ? punch : kick;
		return b < 202 ? punch : hold;
	};
	for (const u32 role : {0u, 1u})
	{
		std::vector<peer_message::input_message> sent;
		const auto run = play_seat_steps(role, 3, pad, {{40, 1}}, 210, {}, &sent);
		check(run.delay_at[40] == 2 && run.delay_at[200] == 2 && run.delay_at[201] == 1);
		check_no_change_lost(run, pad, 3);
		for (u32 b = 40; b < 200; ++b)
			check(run.ran[b + 3] == pad(b), "each change keeps the old lead");
		check(run.redundant == 2 && run.ran[203] == hold, "the next press uses the new lead");

		lobby_test_state::sample_document test;
		peer_match_fixture other(test.directory);
		other.match().peer.role = 1 - role;
		other.match().peer.prediction.use_arrived = true;
		auto& rows = other.engine().rows;
		rows.inputs.resize(1024);
		rows.extend(false);
		rows.peer_remote_arrival.fill(-1);
		for (u32 t = run.first; t < run.end; ++t)
		{
			auto& packet = sent[t - run.first];
			packet.sync.boundary = t;
			other.queue_message(packet, t);
			check(other.poll(t) && rows.peer_remote_arrival[t] >= 0);
			check(other.make_boundary().readiness().remote_row_word(t, t) == run.ran[t]);
		}
	}
}

// A press carried from a dropped sample joins the next assigned one, so a raise waits until none is pending: the filled frame
// then copies a frame that ran, and the carried press is not doubled.
PBD_TEST(PbdPeerDelay, ARaiseWaitsWhileAnEdgeIsCarried)
{
	const auto run = play_seat_steps(0, 1, [](u32) -> u16
		{
			return 0x0080;
		},
		{{40, 2}}, 120, [](u32 index, session_runtime::peer_state& peer)
		{
			if (index == 40)
				peer.live.edge_carry = 0x0010;
		});
	check(run.delay_at[40] == 1 && run.delay_at[41] == 1, "no raise while the press is carried, nor on the frame it ran in");
	check(run.delay_at[42] == 2 && run.fills == run.fills_before + 1, "then one steady frame is repeated");
	check(run.ran[41] == 0x0090 && run.ran[42] == 0x0080 && run.ran[43] == 0x0080 && run.ran[44] == 0x0080,
		"the carried press runs once");
}

// Crossing delay 0 moves the assignment between the boundary and the input choice, in both directions, without fixing a
// tick twice.
PBD_TEST(PbdPeerDelay, ZeroAndOneSwapMidFightWithoutAssigningATickTwice)
{
	for (const u32 role : {0u, 1u})
	{
		const auto run = play_seat_steps(role, 1, every_fourth, {{40, 0}, {120, 1}});
		u32 zero_at = 0, one_at = 0;
		for (u32 b = run.first; b < run.end; ++b)
		{
			if (!zero_at && run.delay_at[b] == 0)
				zero_at = b;
			if (zero_at && !one_at && run.delay_at[b] == 1)
				one_at = b;
		}
		check(zero_at == 40 && one_at == 121, "both changes land: the raise on the first steady pad");
		check_no_change_lost(run, every_fourth, 1);
	}
}

// A friend room has no set channel; with per-seat delay Select + Triangle and the in-game menu still change the delay, and
// neither reaches the game.
PBD_TEST(PbdPeerDelay, FriendRoomSeatModeStepsWithoutASetChannel)
{
	const auto run = play_seat_steps(0, 1, [](u32 b) -> u16
		{
			return b >= 50 && b <= 52 ? 0x0110 : 0;
		},
		{{100, 3}});
	check(run.delay_at[49] == 1 && run.delay_at[60] == 2, "Select + Triangle steps the delay");
	check(run.delay_at[99] == 2 && run.delay_at[run.end - 1] == 3, "the menu's request lands");
	for (u32 t = run.first; t < run.end; ++t)
		check(run.ran[t] == 0, "neither Select nor the shortcut's Triangle reaches the game");
}

namespace
{
	// One datagram's delay word through the receive path.
	bool observe_delay_word(peer_match_fixture& session, u32 word, u64 send_us, u32 at)
	{
		peer_message::input_message m;
		m.sync.delay_announce = word;
		m.sync.send_us = send_us;
		m.sync.boundary = at;
		session.queue_message(m, at);
		return session.poll(at);
	}
} // namespace

// The opening of a per-seat set: each role decides and applies its own delay at the same boundary, and both set the same
// throw-break pair; role 1 never adopts role 0's opening byte.
PBD_TEST(PbdPeerDelay, SeatDelaysApplyEachOwnDelayAtTheOpening)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& match = session.match();
	auto& playback = session.playback();
	engine.rows.inputs.resize(128);
	engine.rows.extend(playback.match_replay.requested);
	auto call = session.make_boundary();
	std::array<std::array<u32, 2>, 2> pairs{};
	for (const u32 role : {0u, 1u})
	{
		const u32 own = role ? 3 : 1, other = role ? 1 : 3;
		match.peer.role = role;
		match.peer.delay.opponent_delay = other;
		match.peer.delay.opening = delay_opening::deciding;
		match.peer.delay.forced = static_cast<s32>(own);
		match.peer.delay.announce = 0;
		match.peer.delay.opening = delay_opening::deciding;
		match.peer.delay.input_delay = 4;
		engine.throw_break.configure_peer(throw_break::setting::on, true, std::nullopt);
		const u32 apply = 40;
		session_runtime::tick_dispatch tick{call, apply, engine.rows.claim_sample(apply)};
		bool correction = false;
		check(!session_runtime::peer_boundary_steps{tick, correction}.auto_input_delay() && match.peer.delay.opening == delay_opening::decided && match.peer.delay.input_delay == own,
			"each seat applies its own delay");
		pairs[role] = engine.throw_break.peer_lookahead;
		check(match.peer.delay.choice.floor == 1, "a safe load can lower either seat to one");
		if (role == 1)
		{
			// Role 0's opening byte arrives after this seat decided: nothing changes, and it is not a bad announcement.
			match.peer.delay.announce = 0;
			check(observe_delay_word(session, set_delay::report(2, 1), 10, apply) && !match.peer.fault && match.peer.delay.announce == 0,
				"role 1 adopted role 0's opening");
		}
	}
	check(pairs[0] == std::array<u32, 2>{1, 3} && pairs[1] == std::array<u32, 2>{1, 3}, "both PCs set the same throw-break pair");
}

PBD_TEST(PbdPeerDelay, RankedReportsAreComparedInTheAgreedInterval)
{
	lobby_test_state::sample_document test;
	const round_call_memory memory;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& peer = session.match().peer;
	auto& delay = peer.delay;
	engine.rows.inputs.resize(1024);
	engine.rows.extend(session.playback().match_replay.requested);
	engine.rows.peer_remote_arrival.fill(-1);
	peer.live.enabled = true;
	delay.input_delay = 3;
	delay.choice.locked = true;
	delay.samples.policy = set_delay::auto_policy{};
	for (u64 i = 1; i <= 30; ++i)
		delay.samples.observe(i * 100'000, i, 40'000, true);
	auto call = session.make_boundary();
	auto link = call.peer();
	auto& segments = engine.session.segments;
	segments.number = 5;
	segments.scene = 17;
	vm::write32(round_call_memory::scene, 17);
	vm::write32(round_call_memory::pending, 4);
	vm::write32(round_call_memory::counter, 16);
	vm::write32(game_address::round_ordinal, 1);
	const u32 carrier = set_delay::round_exchange::carrier_at(100);
	engine.round_lifecycle = false;
	link.round_delay(100, true);
	check(!delay.round.carrier);
	engine.round_lifecycle = true;
	peer.phase.fight_start = carrier;
	link.round_delay(100, true);
	check(!delay.round.carrier);
	peer.phase.fight_start = 0;
	link.round_delay(100, true);
	check(delay.round.carrier == carrier && delay.round.local.code == 5);
	peer_message::input_message m;
	m.segment.number = segments.number;
	m.segment.scene = segments.scene;
	m.sync.boundary = carrier + 1;
	m.sync.send_us = 30;
	m.sync.delay_announce = set_delay::report(0, 2);
	session.queue_message(m, carrier);
	check(session.poll(carrier) && delay.input_delay == 3 && !delay.mismatch);
	// A newer report overtook the vote. Its delay is right for the sender's tick.
	m.sync.boundary = carrier;
	m.sync.send_us = 20;
	m.sync.delay_announce = set_delay::with_offers(set_delay::report(0, 3), 6, 0);
	m.count = 1;
	m.inputs[0] = {carrier, 0};
	session.queue_message(m, carrier);
	check(session.poll(carrier) && delay.round.remote == 6u);
	link.round_delay(carrier + 1, true);
	link.round_delay(carrier + 1, true);
	check(delay.input_delay == 2 && delay.steps == 1 && !delay.mismatch && delay.remote_reported == 3);
	check(observe_delay_word(session, set_delay::report(0, 3), 40, carrier + 2) && delay.mismatch == 1);

	// At a load the old report can also be the newest one we have yet received.
	segments.scene = supported_game::scene::pre_battle_load;
	segments.index = 500;
	segments.number++;
	link.apply_delay_offer(500, {5, 1}, 5);
	check(delay.input_delay == 1 && delay.remote_reported == 2);
	check(observe_delay_word(session, set_delay::report(0, 2), 50, 499) && delay.mismatch == 1 && delay.remote_reported == 2);
	check(observe_delay_word(session, set_delay::report(0, 2), 60, 500) && delay.mismatch == 2 && !peer.fault);
}

PBD_TEST(PbdPeerDelay, APartialSharedIncreaseCannotLeaveTheManualFloorAboveTheAgreement)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& peer = session.match().peer;
	peer.live.enabled = true;
	peer.delay.input_delay = 1;
	auto call = session.make_boundary();
	call.peer().apply_delay_offer(10, {7, 3}, 6);
	check(peer.delay.input_delay == 2 && peer.delay.floor == 2 && peer.delay.choice.floor == 2);
	peer.delay.choice.set(2, 2);
	check(!peer.delay.choice.pending && !peer.delay.choice.manual);
}

// The queue is longer than the delay after an agreed decrease, or because the phase before needed a longer one.
static void keep_every_changed_input(bool decrease)
{
	lobby_test_state::sample_document test;
	const round_call_memory memory;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& peer = session.match().peer;
	auto& rows = engine.rows;
	rows.inputs.resize(1024);
	rows.extend(false);
	peer.live.enabled = true;
	peer.delay.choice.locked = true;
	peer.delay.input_delay = decrease ? 3 : 1;
	peer.rtt.ring_count = 8;
	std::fill_n(peer.rtt.ring.begin(), 8, 10'000u);
	constexpr u32 carrier = 160;
	if (decrease)
		peer.delay.round = {1, carrier, {5, 1}, 5};
	peer.live.assigned_through = carrier + 3;
	auto call = session.make_boundary();
	auto link = call.peer();
	for (u32 t = carrier - 16; t <= carrier + 3; ++t)
	{
		rows.live_inputs.claim(t) = 0;
		rows.live_fixed.claim(t) = 1;
	}
	for (u32 i = 1; i <= 134; ++i)
	{
		const u32 index = carrier + i;
		engine.next_index = index;
		auto& row = rows.claim_sample(index);
		row.entry_seen = true;
		rows.entry_sampled.claim(index) = 1;
		rows.entry_sample.claim(index) = i <= 130 && i % 2 ? punch : kick;
		call.choose_peer_input(index, row);
		for (u32 pass = 0; pass < 2; ++pass)
		{
			link.round_delay(index, i < 60);
			link.assign_phase_delay(index, row, i < 60);
			peer_message::input_message packet;
			link.append_outgoing_inputs(packet, index);
			for (u32 k = 0; k < packet.count; ++k)
			{
				const auto [t, word] = packet.inputs[k];
				const bool alternating = t > carrier + 3 && t <= carrier + 133;
				const u16 expected = alternating && (t - carrier - 3) % 2 ? punch : kick;
				check(word == (t <= carrier + 3 ? 0 : expected));
			}
		}
		check(rows.live_inputs[index] == row.raw[peer.role]);
	}
	check(peer.delay.steps == (decrease ? 1u : 0u) && peer.delay.input_delay == 1);
	check(peer.live.assigned_through == carrier + 135 && !peer.live.forced);
}

PBD_TEST(PbdPeerDelay, ACarrierDecreasePreservesEveryAlternatingSampleAndEveryResend)
{
	keep_every_changed_input(true);
}

PBD_TEST(PbdPeerDelay, ALongerQueueFromThePhaseBeforeKeepsEveryAlternatingSample)
{
	keep_every_changed_input(false);
}

PBD_TEST(PbdPeerDelay, LoggingDoesNotChooseTheOwnedInput)
{
	const pbd::test::guest_memory memory{game_address::input_ring & ~0xffffu};
	vm::write16(game_address::input_ring, punch);
	vm::write32(game_address::input_ring_written, 1);
	for (const bool logging : {false, true})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto& peer = session.match().peer;
		peer.live.enabled = true;
		peer.role = peer.delay.input_delay = 0;
		if (logging)
			check(peer.file.open(pbd::env::to_utf8(test.directory / "transport.jsonl")));
		auto& rows = session.engine().rows;
		auto& row = rows.claim_sample(0);
		session.make_boundary().choose_peer_input(0, row);
		check(rows.entry_sampled[0] && rows.entry_sample[0] == punch);
		check(rows.live_fixed[0] && rows.live_inputs[0] == punch && row.raw[0] == punch);
	}
}

namespace
{
	// A live Versus seat with the Esc menu open. The keyboard and controller both reach the window as this word.
	struct delay_menu
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session{test.directory};
		settings_menu::model model;
		settings_menu::controller menu;
		const bool claimed = settings_menu::claim().exchange(true);
		const u16 previous = controllers::settings::menu_word().exchange(0);

		delay_menu()
		{
			set_delay::reset();
			auto& match = session.match();
			auto& engine = session.engine();
			match.lobby.set.reset();
			engine.rows.inputs.resize(128);
			engine.rows.extend(session.playback().match_replay.requested);
			match.peer.live.enabled = true;
			match.peer.role = 0;
			auto& delay = match.peer.delay;
			delay.opening = delay_opening::decided;
			delay.input_delay = 2;
			delay.opponent_delay = delay.floor = 1;
			delay.samples.policy = set_delay::auto_policy{1, 2, true};
			engine.throw_break.configure_peer(throw_break::setting::on, true, {});
			engine.throw_break.apply_delays(0, 2, 1);
			refresh_delay_floor(delay, 0, engine.throw_break);
			publish_delay_board(match);
			model.online = true;
			settings_menu::set_delay_board(model, set_delay::load(), false);
			menu.show(0, true);
		}

		~delay_menu()
		{
			controllers::settings::menu_word().store(previous);
			settings_menu::claim().store(claimed);
			set_delay::reset();
		}

		void press(controllers::action direction, u32 target)
		{
			controllers::settings::menu_sample buttons{controllers::canonical({controllers::bit(direction)})};
			buttons.publish();
			check(menu.poll(model, controllers::settings::menu_word().load(), 8) == settings_menu::effect::delay);
			check(model.delay.value == target);
			set_delay::request(model.delay.value);
		}

		void sample(u32 index, bool lockstep)
		{
			auto& engine = session.engine();
			auto call = session.make_boundary();
			auto link = call.peer();
			engine.next_index = index;
			engine.rows.entry_sample.claim(index) = link.filter_local_sample(0, index);
			engine.rows.entry_sampled.claim(index) = 1;
			link.assign_phase_delay(index, engine.rows.claim_sample(index), lockstep);
			settings_menu::set_delay_board(model, set_delay::load(), set_delay::request_waiting());
		}
	};
} // namespace

PBD_TEST(PbdPeerDelay, TheFirstBackAfterSettingsIsFrozenForBothPlayers)
{
	using namespace pbd::pad_bits;
	const pbd::test::guest_memory memory{game_address::input_ring & ~0xffffu};
	delay_menu seat;
	auto call = seat.session.make_boundary();
	// The fixture starts with two ticks of throw-break lookahead. At zero delay the first lockstep
	// sample must also have zero lookahead to land on tick zero.
	seat.session.match().peer.delay.input_delay = 0;
	seat.session.engine().throw_break.apply_delays(0, 0, 1);
	auto& rows = seat.session.engine().rows;
	const bool active = controllers::settings::active().exchange(false);
	const auto effect = seat.menu.poll(seat.model, circle, 8);
	settings_menu::release_pad(seat.menu.previous);
	vm::write16(game_address::input_ring, circle | left);
	vm::write32(game_address::input_ring_written, 1);
	auto& row = rows.claim_sample(0);
	call.choose_peer_input(0, row);
	settings_menu::release_pad(0);
	controllers::settings::active().store(active);
	check(effect == settings_menu::effect::close);
	check(rows.entry_sample[0] == left && rows.live_fixed[0] && rows.live_inputs[0] == left && row.raw[0] == left);
	check(call.peer().outgoing_input(0, 0) == left);
}

PBD_TEST(PbdPeerDelay, AClaimedMenuRaisesTheSeatAndRetiresAutoAcrossSets)
{
	delay_menu seat;
	seat.press(controllers::right, 3);
	seat.sample(76, false);
	auto& delay = seat.session.match().peer.delay;
	check(delay.input_delay == 3 && delay.steps == 1 && delay.choice.manual && !delay.choice.pending);
	check(!set_delay::request_waiting() && seat.model.delay.value == 3);
	delay.samples.next_set();
	auto call = seat.session.make_boundary();
	seat.session.engine().next_index = 77;
	check(call.peer().delay_offer(true).code == set_delay::keep_seat);
	check(seat.session.engine().throw_break.peer_lookahead == std::array<u32, 2>{2, 1});
}

PBD_TEST(PbdPeerDelay, ALowerMenuChoiceWaitsForBothSeatsAtTheNextSafeLoad)
{
	delay_menu seat;
	seat.press(controllers::left, 1);
	auto& delay = seat.session.match().peer.delay;
	auto& engine = seat.session.engine();
	const std::array<u32, 2> opening{2, 1};
	for (u32 tick = 76; tick < 80; ++tick)
	{
		seat.sample(tick, tick >= 78);
		check(seat.model.delay.value == 1 && set_delay::load().target == 1 && delay.choice.pending == 2);
		check(delay.input_delay == 2 && !delay.steps && engine.throw_break.peer_lookahead == opening);
	}
	auto call = seat.session.make_boundary();
	auto link = call.peer();
	engine.next_index = 80;
	check(!link.delay_offer(false).code);
	auto& escape = engine.rows.claim_sample(79).throw_break[1].escape;
	escape.queued = 1;
	check(!link.delay_offer(true).code);
	escape.queued = 0;
	const auto load = link.delay_offer(true);
	check(load.code == 1);
	link.apply_delay_offer(80, load, 0);
	check(delay.input_delay == 2 && delay.choice.pending == 2 && engine.throw_break.peer_lookahead == opening);
	delay.samples.next_set();
	link.apply_delay_offer(100, link.delay_offer(true), set_delay::keep_seat);
	check(delay.input_delay == 1 && delay.steps == 1 && !delay.choice.pending && delay.choice.manual);
	check(set_delay::load().target == 1 && set_delay::load().current == 1 && delay.floor == 1);
	check(engine.throw_break.recorded().lookahead == std::array<u32, 2>{1, 1});
	check(link.delay_offer(true).code == set_delay::keep_seat);
}

PBD_TEST(PbdPeerDelay, ReturningToTheOpeningBeforeOneSampleIsStillAManualChoice)
{
	delay_menu seat;
	seat.press(controllers::right, 3);
	seat.press(controllers::left, 2);
	seat.sample(76, false);
	auto& delay = seat.session.match().peer.delay;
	check(delay.input_delay == 2 && !delay.steps && delay.choice.manual && !delay.choice.pending);
	delay.samples.next_set();
	seat.session.engine().next_index = 77;
	auto call = seat.session.make_boundary();
	check(call.peer().delay_offer(true).code == set_delay::keep_seat);
}

PBD_TEST(PbdPeerDelay, AStaleMenuRequestCannotMoveALockedSeat)
{
	delay_menu seat;
	auto& delay = seat.session.match().peer.delay;
	delay.choice.locked = true;
	publish_delay_board(seat.session.match());
	set_delay::request(3);
	seat.sample(76, false);
	check(delay.input_delay == 2 && !delay.choice.manual && !delay.choice.pending);
	check(seat.model.delay.locked && seat.model.delay.value == 2);
}

PBD_TEST(PbdPeerDelay, ARequestJustBeforeTheBarrierDoesNotWaitAnotherGame)
{
	delay_menu seat;
	auto& engine = seat.session.engine();
	engine.next_index = 80;
	engine.rows.claim_sample(79);
	set_delay::request(1);
	auto call = seat.session.make_boundary();
	auto link = call.peer();
	const auto load = link.delay_offer(true);
	check(load.code == 1 && !set_delay::request_waiting());
	// A newer choice cannot amend an offer already sent, but must survive its application.
	set_delay::request(2);
	link.apply_delay_offer(80, load, set_delay::keep_seat);
	check(engine.throw_break.recorded().lookahead == std::array<u32, 2>{1, 1});
	seat.sample(80, true);
	check(seat.session.match().peer.delay.input_delay == 2 && seat.model.delay.value == 2);
	check(engine.throw_break.recorded().lookahead == std::array<u32, 2>{1, 1});
}

PBD_TEST(PbdPeerDelay, ALoadMovesBothLookaheadsTogetherAndKeepsAManualSeat)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& peer = session.match().peer;
	auto& delay = peer.delay;
	engine.rows.inputs.resize(128);
	engine.rows.extend(session.playback().match_replay.requested);
	engine.next_index = 80;
	auto& port = engine.rows.claim_sample(79).throw_break[1];
	peer.live.enabled = true;
	peer.role = 1;
	delay.input_delay = delay.floor = 3;
	delay.opponent_delay = 2;
	delay.samples.policy = set_delay::auto_policy{0, 2, true};
	engine.throw_break.configure_peer(throw_break::setting::on, true, {});
	engine.throw_break.apply_delays(peer.role, 3, 2);
	for (u64 i = 1; i <= 30; ++i)
		delay.samples.observe(i * 100'000, i, 40'000, false);
	auto call = session.make_boundary();
	auto link = call.peer();
	port.escape.queued = 1;
	check(!link.delay_offer(true).code, "old L still owns a press");
	port.escape.queued = 0;
	check(!link.delay_offer(false).code, "no later-round L on the watcher's game stream");
	const auto offer = link.delay_offer(true);
	check(offer.code == 1 && offer.floor == 0);
	link.apply_delay_offer(80, offer, set_delay::keep_seat);
	check(delay.input_delay == 1 && delay.floor == 0 && delay.choice.floor == 1);
	check(engine.throw_break.recorded().lookahead == std::array<u32, 2>{2, 1});
	delay.choice.set(1, 3);
	check(delay.choice.round(true, delay.input_delay) && delay.input_delay == 3);
	const auto manual = link.delay_offer(true);
	check(manual.code == set_delay::keep_seat);
	link.apply_delay_offer(100, manual, 1);
	check(delay.input_delay == 3 && delay.opponent_delay == 1);
	check(engine.throw_break.recorded().lookahead == std::array<u32, 2>{1, 1});
}

// A locked set (Ranked): the other seat's reports and its lead are checked once this seat's delay applies, and only
// counted.
PBD_TEST(PbdPeerDelay, ALockedSetCountsTheOtherSeatsDelayAndLead)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& match = session.match();
	auto& playback = session.playback();
	engine.rows.inputs.resize(128);
	engine.rows.extend(playback.match_replay.requested);
	match.peer.delay.choice.locked = true;
	match.peer.delay.input_delay = 2;
	check(observe_delay_word(session, set_delay::report(0, 2), 10, 20) && match.peer.delay.mismatch == 0 && match.peer.delay.remote_reported == 3);
	check(observe_delay_word(session, set_delay::report(0, 0), 20, 21) && match.peer.delay.mismatch == 1 && !match.peer.fault,
		"another delay is counted and the set goes on");
	check(observe_delay_word(session, set_delay::report(0, 1), 15, 22) && match.peer.delay.mismatch == 1, "an older report is not read");
	match.peer.delay.choice.locked = false;
	check(observe_delay_word(session, set_delay::report(0, 0), 30, 23) && match.peer.delay.mismatch == 1, "an unlocked set checks nothing");
	match.peer.delay.choice.locked = true;
	auto call = session.make_boundary();
	bool correction = false;
	const auto lead_at = [&](u32 index, s32 newest)
	{
		session_runtime::tick_dispatch tick{call, index, engine.rows.claim_sample(index)};
		session_runtime::peer_boundary_steps steps{tick, correction};
		steps.lockstep = false;
		match.peer.sync.remote_boundary = index;
		match.peer.sync.remote_boundary_us = 1;
		match.peer.confirmation.remote_newest = newest;
		steps.check_locked_lead();
		return match.peer.delay.lead_short;
	};
	check(lead_at(40, 42) == 0 && lead_at(41, 42) == 0, "one short boundary is not counted");
	check(lead_at(42, 43) == 1 && lead_at(43, 44) == 2, "two or more in a row are");
	check(lead_at(44, 46) == 2 && lead_at(45, 46) == 2, "a full lead starts the run again");
}

PBD_TEST(PbdPeerDelay, LockstepQueuesLookaheadBeforeItsNetworkTransit)
{
	for (const u32 delay : {0u, 1u, 3u, 5u, 6u})
		for (const u32 rtt : {40000u, 68000u, 83000u, 125000u})
			for (const bool rule : {false, true})
				for (const u32 role : {0u, 1u})
				{
					lobby_test_state::sample_document test;
					peer_match_fixture session(test.directory);
					auto& engine = session.engine();
					auto& match = session.match();
					auto& playback = session.playback();
					engine.rows.inputs.resize(256);
					engine.rows.extend(playback.match_replay.requested);
					match.peer.role = role;
					match.peer.live.enabled = true;
					match.peer.delay.input_delay = delay;
					match.peer.rtt.ring_count = 8;
					std::fill_n(match.peer.rtt.ring.begin(), 8, rtt);
					engine.throw_break.configure_peer(rule ? throw_break::setting::on : throw_break::setting::off, true, delay);
					const u32 transit = std::clamp<u32>(static_cast<u32>(std::ceil((rtt / 2.0 + 8000.0) / frame_period_us)), 1, 6);
					const u32 ahead = engine.throw_break.peer_lookahead[role];
					const u32 queued = std::max(delay, ahead + transit);
					std::array<u32, 256> sent_at;
					sent_at.fill(~u32{0});
					auto call = session.make_boundary();
					for (u32 index = 16; index < 64; ++index)
					{
						engine.rows.entry_sampled.claim(index) = 1;
						const u16 word = index % 2 ? 0x10 : 0x80;
						engine.rows.entry_sample.claim(index) = word;
						call.peer().assign_phase_delay(index, engine.rows.claim_sample(index), true);
						check(match.peer.phase.lock_delay == ahead + transit);
						check(match.peer.live.assigned_through == index + queued);
						check(engine.rows.live_fixed[index + queued] && engine.rows.live_inputs[index + queued] == word);
						check(engine.throw_break.peer_lookahead[role] == ahead && match.peer.delay.input_delay == delay);
						peer_message::input_message packet;
						call.peer().append_outgoing_inputs(packet, index);
						for (u32 k = 0; k < packet.count; ++k)
							sent_at[packet.inputs[k].tick] = std::min(sent_at[packet.inputs[k].tick], index);
						// The other PC's word t + L must have been sent at least one transit allowance before t.
						if (index >= 16 + queued)
							check(throw_break::lookahead_arrived(engine.rows.sample_at(index - 1).throw_break[1 - role], index, ahead,
								[&](u32 source)
								{
									return sent_at[source] <= index - transit;
								}));
					}
					const u32 fixed_through = *match.peer.live.assigned_through;
					for (u32 index = 64; index <= fixed_through; ++index)
					{
						const u16 fixed = engine.rows.live_inputs[index];
						engine.rows.entry_sampled.claim(index) = 1;
						engine.rows.entry_sample.claim(index) = 0;
						call.peer().assign_phase_delay(index, engine.rows.claim_sample(index), false);
						check(engine.rows.live_inputs[index] == fixed);
					}
					check(match.peer.delay.input_delay == delay && engine.throw_break.peer_lookahead[role] == ahead);
				}
}

PBD_TEST(PbdPeerDelay, EnteringSelectAtHighLatencySendsTheWholeLeadInOrder)
{
	lobby_test_state::sample_document test;
	const round_call_memory memory;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& peer = session.match().peer;
	engine.rows.inputs.resize(256);
	engine.rows.extend(session.playback().match_replay.requested);
	peer.live.enabled = true;
	peer.delay.input_delay = 2;
	peer.rtt.ring_count = 8;
	std::fill_n(peer.rtt.ring.begin(), 8, 800'000u);
	auto call = session.make_boundary();
	vm::write32(supported_game::subscene_address, supported_game::scene::nothing_pending);
	u32 next = 99;
	for (u32 index = 99; index <= 101; ++index)
	{
		vm::write32(round_call_memory::scene, index == 99 ? 17u : supported_game::scene::character_select);
		engine.next_index = index;
		engine.rows.entry_sampled.claim(index) = 1;
		engine.rows.entry_sample.claim(index) = index == 99 ? punch : kick;
		auto& row = engine.rows.claim_sample(index);
		row.entry_seen = true;
		call.peer().assign_phase_delay(index, row, true);
		check(peer.live.assigned_through == index + (index == 99 ? 6u : 25u));
		peer_message::input_message packet;
		call.peer().append_outgoing_inputs(packet, index);
		check(packet.count == peer_message::max_inputs);
		for (u32 k = 0; k < packet.count; ++k)
		{
			const auto [tick, word] = packet.inputs[k];
			check(tick <= next);
			if (tick == next)
				++next;
			if (tick >= 105)
				check(word == (tick < 125 ? punch : kick));
		}
	}
	check(next == 127 && peer.delay.input_delay == 2);
}

PBD_TEST(PbdPeerDelay, SkippedTicksKeepTheWordSentWhileAPanelHeldTheBoundary)
{
	// A segment start skips to the other PC's boundary. A panel that is open there sends the skipped ticks before the phase delay
	// fixes them. They must not change afterwards, whatever the player holds.
	lobby_test_state::sample_document test;
	const round_call_memory memory;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& match = session.match();
	engine.rows.inputs.resize(1024);
	engine.rows.extend(session.playback().match_replay.requested);
	engine.session.enabled = true;
	match.peer.live.enabled = true;
	match.peer.delay.input_delay = match.peer.prediction.arrival_delay = 2;
	auto call = session.make_boundary();
	constexpr u32 skipped = 209;
	unsigned copies = 0;
	std::vector<std::optional<u16>> sent(1024);
	const auto send = [&](u32 boundary)
	{
		peer_message::input_message packet;
		call.peer().append_outgoing_inputs(packet, boundary);
		for (u32 k = 0; k < packet.count; ++k)
		{
			if (packet.inputs[k].tick == skipped)
				++copies;
			auto& first = sent.at(packet.inputs[k].tick);
			check(!first || *first == packet.inputs[k].value, "a word that was sent never changes");
			first = packet.inputs[k].value;
		}
	};
	const auto run = [&](u32 index)
	{
		engine.next_index = index;
		engine.rows.entry_sampled.claim(index) = 1;
		engine.rows.entry_sample.claim(index) = punch;
		auto& row = engine.rows.claim_sample(index);
		row.raw[match.peer.role] = engine.rows.live_inputs[index];
		call.peer().assign_phase_delay(index, row, true);
		send(index);
		row.entry_seen = true;
	};
	for (u32 index = 100; index < 200; ++index)
		run(index);
	// Keep the gap within one packet so the held send reaches the last skipped tick.
	engine.next_index = skipped + 1;
	send(skipped);
	check(copies == 1 && sent[skipped] == 0);
	run(skipped + 1);
	check(copies == 2);
	run(skipped + 2);
	check(copies == 3);
}

PBD_TEST(PbdPeerDelay, AutomaticZeroUsesTheSmallestMeasuredRoundTrip)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& match = session.match();
	match.peer.delay.opening = delay_opening::deciding;
	match.peer.role = 0;
	auto call = session.make_boundary();
	const u32 index = 30;
	session_runtime::tick_dispatch tick{call, index, engine.rows.claim_sample(0)};
	bool correction = false;
	session_runtime::peer_boundary_steps steps{tick, correction};
	check(!match.peer.delay.allow_auto_zero, "automatic delay needs launcher permission by default");
	const auto decide = [&](u32 rtt, u32 samples, bool allowed, s32 forced = -1)
	{
		match.peer.delay.announce = 0;
		match.peer.delay.opening = delay_opening::deciding;
		match.peer.delay.allow_auto_zero = allowed;
		match.peer.delay.forced = forced;
		match.peer.rtt.ring_count = samples;
		std::fill(match.peer.rtt.ring.begin(), match.peer.rtt.ring.end(), rtt);
		check(!steps.auto_input_delay());
		return match.peer.delay.announce - 1;
	};
	// Every delay the rule can give, with the round trips in microseconds that lead to it.
	struct band
	{
		u32 first, last, delay, delay_where_zero_is_allowed;
	};
	constexpr std::array<band, 4> rule{{{0, 49'999, 1, 0}, {50'000, 58'668, 1, 1}, {58'669, 92'002, 2, 2}, {92'003, ~u32{0}, 3, 3}}};
	for (const auto& [first, last, delay, zero_allowed] : rule)
	{
		for (u32 rtt = first; rtt <= std::min(last, 250'000u); rtt += 97)
			check(decide(rtt, 8, false) == delay && decide(rtt, 8, true) == zero_allowed);
		for (const u32 samples : {8u, 9u, 128u, 5'000u})
			for (const u32 rtt : {first, last})
				check(decide(rtt, samples, false) == delay && decide(rtt, samples, true) == zero_allowed);
		for (const u32 samples : {0u, 1u, 7u})
			for (const bool allowed : {false, true})
				check(decide(first, samples, allowed) == 1, "too few round trips to judge the path");
	}
	for (const s32 forced : {0, 1, 5})
		for (const bool allowed : {false, true})
			check(decide(1'000, 8, allowed, forced) == static_cast<u32>(forced));
	// A median inflated by boundary polling cannot hide a low smallest RTT.
	match.peer.delay.announce = 0;
	match.peer.delay.forced = -1;
	std::fill(match.peer.rtt.ring.begin(), match.peer.rtt.ring.end(), 100'000);
	match.peer.rtt.ring[0] = 49'999;
	for (const bool allowed : {false, true})
	{
		match.peer.delay.announce = 0;
		match.peer.delay.allow_auto_zero = allowed;
		check(!steps.auto_input_delay() && match.peer.delay.announce == (allowed ? 1u : 2u));
	}
}

PBD_TEST(PbdPeerDelay, TheOpeningDelayIsDecidedWithoutAllocating)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& match = session.match();
	match.peer.delay.opening = delay_opening::deciding;
	match.peer.role = 0;
	auto call = session.make_boundary();
	session_runtime::tick_dispatch tick{call, 30, session.engine().rows.claim_sample(0)};
	bool correction = false;
	session_runtime::peer_boundary_steps steps{tick, correction};
	match.peer.rtt.ring_count = 8;
	std::fill(match.peer.rtt.ring.begin(), match.peer.rtt.ring.end(), 60'000);
	for (const s32 forced : {1, -1})
	{
		match.peer.delay.announce = 0;
		match.peer.delay.forced = forced;
		bool failed = false;
		try
		{
			const pbd::test::failing_allocations short_of_memory;
			failed = steps.auto_input_delay();
		}
		catch (const std::bad_alloc&)
		{
			failed = true;
		}
		check(!failed && match.peer.delay.announce == (forced < 0 ? 3u : 2u));
	}
}
