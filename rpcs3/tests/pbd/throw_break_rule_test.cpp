// The throw break rule's own parts: what each probe reads and leaves alone, the escape windows of a move, the words a tick must have
// and the settings two PCs agree on.
#include "throw_break_cases.h"
#include "Emu/PBD/core/peer/pbd_peer_announcements.h"
#include "Emu/PBD/core/practice/pbd_throw_break_record.h"
#include "Emu/PBD/emulator/rollback/pbd_throw_break_view.h"

#include <map>

using namespace throw_fixture;

PBD_TEST(PbdThrowBreakRule, TheDirectionViewRestoresTheWholeConfirmedWord)
{
	port_record record{};
	constexpr u32 forward = 0x00400001;
	u32 fields = forward;
	const auto read = [&]
	{
		return std::optional{fields};
	};
	const auto write = [&](u32 value)
	{
		fields = value;
		return true;
	};
	const auto unavailable = []
	{
		return std::optional<u32>{};
	};
	check(direction_view(record, true, unavailable, write) && !record.view_written && fields == forward);
	check(!direction_view(record, true, read, write) && record.view_written && fields == 0);
	check(std::string_view(direction_view(record, false, unavailable, write)) == "throw_break_view_unreadable");
	fields = 1;
	check(std::string_view(direction_view(record, false, [&]
			  {
				  return std::optional{fields};
			  },
			  write)) == "throw_break_view_changed");
	check(record.view_written && fields == 1);
	fields = 0;
	check(!direction_view(record, false, read, write) && !record.view_written && fields == forward);
}

PBD_TEST(PbdThrowBreakRule, AWatchedGameLetsGoOfTheLastGamesPressesOutsideABattle)
{
	// The next game's select names no L yet, while a break button of the last battle is still held.
	std::array<port_record, 2> last{};
	last[1].stepped = true;
	last[1].lookahead = 2;
	last[1].escape.used_held = 2;
	for (const bool battle : {false, true})
	{
		std::array<port_record, 2> row{};
		for (u32 port = 0; port < 2; ++port)
			carry(row[port], &last[port], 500, history_start(true, battle, 500, 0));
		check((take_recorded(row, &last, {}, true) != nullptr) == battle);
	}
	check(history_start(false, false, 500, 480) == 480 && history_start(false, true, 500, 480) == 480, "the players keep their barrier");
}

PBD_TEST(PbdThrowBreakRule, ARecordedRuleChangeCannotSplitAPendingPress)
{
	using json = pbd::json::json_value;
	const auto old = json::object({{"version", json::number(2)}, {"left", json::number(3)}, {"right", json::number(0)}});
	const auto legacy = read_record(&old);
	check(legacy.has_value());
	std::array<port_record, 2> last{}, row{};
	check(!take_recorded(last, nullptr, *legacy, true));
	last[0].escape.used_held = 1;
	carry(row[0], &last[0], 500);
	check(!take_recorded(row, &last, *legacy, true));
	check(says(take_recorded(row, &last, {{3, 0}}, true), "throw_break_lookahead_change_pending"));
}

PBD_TEST(PbdThrowBreakRule, TheNextSegmentNeedsNoInputFromTheLastBattle)
{
	port_record last;
	last.stepped = last.gate_open = true;
	last.held = last.stock = one;
	last.ahead = 3;
	for (const u32 first : {5001u, 5040u})
	{
		check(lookahead_arrived(last, first, 3, [&](u32 tick)
			{
				return tick == first + 3;
			},
			first));
		check(!lookahead_arrived(last, first, 3, [](u32)
			{
				return false;
			},
			first));
		port_record menu;
		carry(menu, &last, first, first);
		check(!menu.previous_known && !menu.previous_held);
		const u32 late = first + 65536;
		check(lookahead_arrived(menu, late, 3, [&](u32 tick)
			{
				return tick == late + 3;
			}));
		// A pause inside a segment still needs the word from its last step.
		port_record paused;
		carry(paused, &last, first + 1, first);
		check(paused.previous_known && paused.previous_held == one);
		check(!lookahead_arrived(paused, first + 2, 3, [&](u32 tick)
			{
				return tick == first + 5;
			}));
	}
}

PBD_TEST(PbdThrowBreakRule, OnlyTheInputUpdatesProbesBelongToTheRule)
{
	check(std::is_sorted(input_hook_sites.begin(), input_hook_sites.end()) && input_hook_sites[0] == scan_entry && input_hook_sites[1] == scan_exit &&
			  input_hook_sites[2] == latch_entry && input_hook_sites[3] == word_load,
		"the scan's entry and exit, the latch entry and the word load");
	check(is_input_hook(word_load) && is_input_hook(latch_entry) && is_input_hook(scan_entry) && is_input_hook(scan_exit) && !is_input_hook(0xed1e0) &&
			  !is_input_hook(0xecfb8),
		"nothing else");
	check(slot_of(0) == 0x10099fb4 && slot_of(1) == 0x10099fb8, "the ports' slots");
	check(side_of(side_0) == 0u && side_of(side_1) == 1u, "the two fighters");
	check(!side_of(side_0 + 4) && !side_of(0) && !side_of(side_1 + pbd::replay_memory::actor_stride), "nothing else is a fighter");
	check(word_buttons(0x1) == one && word_buttons(0x2) == two && word_buttons(0x4) == three && word_buttons(0x8) == four &&
			  word_buttons(0xf) == escape_buttons,
		"buttons 1 to 4 in the word");
}

PBD_TEST(PbdThrowBreakRule, TemporaryActorsKeepStockTiming)
{
	// Actor initialization reaches the same latch routine for objects outside the live fighter records.
	for (const u32 address : {0x425db740u, 0x425da650u, side_0 + 4, side_1 + pbd::replay_memory::actor_stride, 0u, 0xfffffff0u})
	{
		u32 reads = 0;
		const auto byte = [&](u32, auto&)
		{
			++reads;
			return false;
		};
		check(!read_actor_checked(byte, address), "only a live fighter can own a rule probe");
		check(reads == 0, "unrecognized addresses are rejected before any memory access");
	}
}

PBD_TEST(PbdThrowBreakRule, UnknownPortsKeepStockTiming)
{
	memory g;
	for (const u32 address : {side_0, side_1})
		for (const u16 port : {u16{2}, u16{0xffff}})
		{
			g.put16(address + actor_field::port, port);
			check(!read_actor_checked(g, address), "an unknown port cannot select a fighter's rule history");
		}
}

PBD_TEST(PbdThrowBreakRule, UnlistedMovesKeepStockTimingInEverySession)
{
	for (const u16 port : {u16{0}, u16{1}})
		for (u32 delay = 0; delay <= max_lookahead; ++delay)
			for (u32 mode = 0; mode < 3; ++mode)
			{
				memory g;
				const u32 address = port ? side_1 : side_0;
				g.put16(address + actor_field::port, port);
				g.put32(address + actor_field::moveset, 0x20000000);
				g.put32(address + actor_field::move_moveset, 0x21000000);
				g.put32(address + actor_field::move, 0x21001234);
				g.put32(address + actor_field::life, 0x00910000);
				g.put32(address + actor_field::previous_held, one);
				g.put32(slot_of(port), both | pad_back);
				const auto checksum = g.checksum();
				std::array<port_record, 2> row{};
				auto& record = row[port];
				record.previous_known = record.previous_gate_open = true;
				record.previous_ahead = static_cast<u8>(delay);
				record.previous_step = 99;
				session_state session;
				if (mode == 0)
					session.configure_peer(setting::on, true, delay);
				else if (mode == 1)
				{
					session.configure_practice(setting::on);
					row[0].practice_delay = static_cast<u8>(delay);
				}
				else
				{
					session.configure_playback(true);
					check(!take_recorded(row, nullptr, {{delay, delay}}, true), "the recorded settings are usable");
				}
				const auto no_span = [](u32, u32)
				{
					return move_span{};
				};
				const auto no_word = [](u16, u32) -> std::optional<u16>
				{
					check(false, "an unreadable move never requests input ahead");
					return std::nullopt;
				};
				const auto ahead = session.lookahead_of(row);
				const auto plan = at_word_load(g, address, *read_actor_checked(g, address), port, 100, ahead, row, false, no_span, no_word);
				check(!plan.needed() && plan.stock == (both | pad_back) && plan.escape.empty(),
					"an unknown move keeps the stock word without carrying escape guesses");
				take_plan(record, plan);
				note_step(record, *read_actor_checked(g, address), both | pad_back);
				check(!check_latch_entry(
						  g, address, *read_actor_checked(g, address), record, {both | pad_back, two | pad_back}),
					"the stock latch continues");
				check(g.checksum() == checksum, "the rule makes no guest writes");
				auto pending = row;
				pending[port].escape.base = 99;
				pending[port].escape.early[0][0] = 1;
				const auto copy = at_word_load(g, address, *read_actor_checked(g, address), port, 100, ahead, pending, false, no_span, no_word);
				if (ahead[port])
					check(copy.masked == one && copy.slot == (two | pad_back) && !copy.use.reads(), "an unreadable recovery cannot repeat a known break");
				pending[port].bank_rule = true;
				pending[port].escape.used_held = 2;
				pending[port].escape.queued = 4;
				const auto old = at_word_load(g, address, *read_actor_checked(g, address), port, 100, ahead, pending, false, no_span, no_word);
				check(!old.needed() && old.escape.empty(), "version 2 clears pending guesses at an unknown move");
				port_record next;
				carry(next, &record, 101);
				check(next.previous_known && next.previous_stock == (both | pad_back) && next.escape.empty(),
					"the next step starts from the actual stock input");
			}
}

PBD_TEST(PbdThrowBreakRule, EachHookReadsItsFighterOnce)
{
	memory guest;
	guest.put16(side_1 + actor_field::port, 1);
	guest.put32(slot_of(1), pad_back);
	guest.put32(side_1 + actor_field::life, 1);
	unsigned reads = 0;
	const auto read = [&](u32 at, auto& value)
	{
		++reads;
		return guest(at, value);
	};
	const auto spans = [](u32, u32)
	{
		return move_span{};
	};
	const auto words = [](u16, u32)
	{
		return std::optional<u16>{};
	};
	std::array<port_record, 2> row{};
	const auto load = read_actor_checked(read, side_1);
	check(load && reads == 8);
	const auto plan = at_word_load(read, side_1, *load, 1, 8, {}, row, false, spans, words);
	check(reads == 10 && plan.stock == pad_back && !plan.needed());
	take_plan(row[1], plan);
	guest.put32(side_1 + actor_field::life, 0);
	const auto latch = read_actor_checked(read, side_1);
	check(latch && reads == 18);
	note_step(row[1], *latch, 0);
	check(!check_latch_entry(read, side_1, *latch, row[1], {0, 0}));
	check(reads == 18 && !row[1].gate_open && row[1].stock == pad_back);
}

PBD_TEST(PbdThrowBreakRule, AScanRestoresThePortOfTheOriginalLoad)
{
	memory guest;
	guest.put16(side_0 + actor_field::port, 1);
	std::array<port_record, 2> row{};
	const auto fighter = read_actor_checked(guest, side_0);
	check(fighter && fighter->port == 1);
	const auto plan = at_word_load(guest, side_0, *fighter, 1, 8, {}, row, false, [](u32, u32)
		{
			return move_span{};
		},
		[](u16, u32)
		{
			return std::optional<u16>{};
		});
	take_plan(row[1], plan);
	guest.put16(side_0 + actor_field::port, 0);
	const auto entry = loaded_port(row, side_0);
	check(entry == 1u && !loaded_port(row, side_1) && !loaded_port(row, 0));
	check(row[1].can_latch(side_0) && !row[1].can_latch(side_1) && row[0].can_latch(side_1),
		"an actor that bypassed the load cannot claim the other actor's plan");
	row[*entry].saved_buttons = 0x4567;
	guest.put16(side_0 + actor_field::port, 0xffff);
	const auto exit = loaded_port(row, side_0);
	check(exit == 1u && row[*exit].saved_buttons == u16{0x4567} && !row[0].saved_buttons);
	std::array<port_record, 2> next{};
	carry(next[1], &row[1], 9);
	check(!loaded_port(next, side_0));
}

PBD_TEST(PbdThrowBreakRule, AFightersFieldsAreReadInTheirOwnWidth)
{
	memory guest;
	// Side 1 holds the word 0x00000101 at actor_field::controller in every snapshot; the game reads its first byte.
	guest.put32(side_1 + actor_field::controller, 0x00000101);
	guest.put32(side_1 + actor_field::port, 0x0001ffff);
	guest.put32(side_1 + actor_field::frame, 0x000c7777);
	guest.put32(side_1 + actor_field::move, 0x2170f0b4);
	guest.put32(side_1 + actor_field::moveset, 0x216aa4c0);
	guest.put32(side_1 + actor_field::move_moveset, 0x2162df00);
	guest.put32(side_1 + actor_field::life, 0x008f8ccc);
	guest.put8(side_1 + actor_field::input_facing, 1);
	actor_view view = *read_actor_checked(guest, side_1);
	check(view.human && view.port == 1 && view.frame == 12 && view.move == 0x2170f0b4, "u8 controller, u16 port and frame, u32 move");
	check(view.moveset == 0x216aa4c0 && view.move_moveset == 0x2162df00 && view.gate_open && view.facing == 1, "both movesets; life; facing");
	guest.put8(side_1 + actor_field::controller, 1);
	check(!read_actor_checked(guest, side_1)->human, "a computer fighter never arms");
	guest.put32(side_1 + actor_field::life, 0);
	check(!read_actor_checked(guest, side_1)->gate_open, "life 0 closes the gate");
}

PBD_TEST(PbdThrowBreakRule, TheFieldsNameTheHeldAndTheChangedDirection)
{
	// The step's direction fields: direction_held holds 1 << the held direction's numpad digit; direction_changed the digit
	// it changed to, 1 when it did not, and 0x20 when it came back to neutral.
	check(numpad(0, 0) == 5 && numpad(forward, 0) == 6 && numpad(pad_back, 0) == 4 &&
			  numpad(up | forward, 0) == 9 && numpad(pad_down | pad_back, 0) == 1,
		"facing right");
	check(numpad(forward, 1) == 4 && numpad(pad_back, 1) == 6 && numpad(pad_down | forward, 1) == 1,
		"facing left the stick turns round");
	check(direction_fields(forward, forward, 0, 0x20, 0) == (0x40u << 16 | 0x40), "forward pressed: held and changed");
	check(direction_fields(forward, 0, forward, 0x40, 0) == (0x40u << 16 | 0x1), "forward still held: no change");
	check(direction_fields(0, 0, forward, 0x40, 0) == (0x20u << 16 | 0x20), "back to neutral");
	check(direction_fields(0, 0, 0, 0x20, 0) == (0x20u << 16 | 0x1), "neutral still");
	check(direction_fields(pad_back, 0, no_fresh_mark, 0x10, 0) == (0x10u << 16 | 0x10),
		"a frame without fresh presses reads as a change");
	check(direction_fields(pad_back | two, pad_back, two, 0x20, 0) == (0x10u << 16 | 0x10), "buttons do not count");
	check(direction_fields(pad_back, pad_back, 0, 0x20, 1) == (0x40u << 16 | 0x40),
		"facing left, the left stick is forward");
}

PBD_TEST(PbdThrowBreakVersionTwo, AMovesWindowsComeFromItsCancels)
{
	moveset_def set;
	set.sequences = {{59, {2, 2, 2, 3}}, {30, {1, 1, 2}}};
	set.groups = {{automatic(-1, 30), tech_roll(-1, 60, 69, 0x1003), on(0, 0x2, -1, 60, 69)}, {group_jump(0)}};
	cancel_def skipped = on(0, 0x1, -1, 1, 30);
	skipped.option = moves::option_skipped;
	cancel_def compound = break_cancel(break_class::both, -1, 1, 15, 15);
	compound.requirements = {{145, 0}, {108, 0}};
	cancel_def unread_landing = automatic(-1, 40);
	unread_landing.extra = 0x90;
	cancel_def escape = on(0, 0x3, -1, 2, 3);
	escape.extra = 0x1ad6; // a grab's class, with bit 0x10
	set.moves = {
		{1, {on(0, 0x2, -1, 1, 15), on(0, 0x2003, -1, 1, 15)}},
		{1, {automatic(0, 20), skipped}},
		{1, {break_cancel(break_class::one, -1, 1, 15, 15)}},
		{1, {break_cancel(break_class::one, -1, 1, 15, 1), break_cancel(break_class::one, -1, 91, 99, 100), automatic(0, 140)}},
		{1, {compound}},
		{1, {group_jump(0), on(0, 0x2, -1, 1, 5)}},
		{1, {on(0x8007, 0, -1, 18, 65), on(0x8008, 0, -1, 1, 20)}},
		{1, {}},
		{1, {group_jump(1)}},
		{1, {on(moves::group_return, 0, -1, 1, 1)}},
		{1, {on(0x0040, 0x2005, -1, 1, 10), on(0x0410, 0, -1, 59, 61), on(0x03de, 0, -1, 10, 28)}},
		{1, {unread_landing, escape, tech_roll(-1, 97, 106), on(0, 0x4000, -1, 5, 9)}},
	};
	const layout lay = lay_out(set);
	const auto span = [&](u32 move)
	{
		return recording_v2::span_of_move(lay.banks, lay.moves[1][move], layout::base[1]);
	};
	const auto window_at = [](const move_span& s, u32 at)
	{
		return s.windows.at(at);
	};
	move_span s = span(0);
	check(s.readable && s.count == 1 && window_at(s, 0).first == 1 && window_at(s, 0).last == 15 && window_at(s, 0).buttons == 0x3 &&
			  !window_at(s, 0).directions,
		"button cancels with the same frames share a window: 2, and 1+2 held with one fresh");
	s = span(1);
	check(s.readable && !s.count, "an automatic cancel and a skipped one read nothing");
	s = span(2);
	check(
		s.count == 1 && window_at(s, 0).breaks && window_at(s, 0).buttons == 0x3, "a break cancel reads the latch: 1 and 2, though the loader marks it unread");
	s = span(3);
	check(s.count == 1 && window_at(s, 0).breaks && window_at(s, 0).first == 1 && window_at(s, 0).last == 99,
		"a chain stage's break windows read as one: the latch runs between them");
	s = span(4);
	check(s.count == 1 && window_at(s, 0).breaks && window_at(s, 0).last == 15, "a break id beside another requirement");
	s = span(5);
	check(s.readable && s.count == 3 && window_at(s, 0).landing && window_at(s, 0).first == 60 && !window_at(s, 1).landing &&
			  window_at(s, 1).first == 60 && window_at(s, 2).first == 1,
		"group cancels count, and the walk returns after the group");
	s = span(6);
	check(s.count == 2 && window_at(s, 0).buttons == 0x3 && window_at(s, 1).buttons == 0x3 && !window_at(s, 0).directions,
		"a sequence reads the buttons of its presses from the command history");
	check(window_at(s, 0).sequence && window_at(s, 0).first == 1 && window_at(s, 0).last == 65 && window_at(s, 1).sequence &&
			  window_at(s, 1).first == 1 && !span(0).windows[0].sequence,
		"from the first frame its history reaches in the move: 18 - 58 and 1 - 29 are before frame 1");
	s = span(7);
	check(s.readable && !s.count, "a move without cancels");
	check(!span(8).readable, "a group that jumps again is not a move");
	check(!span(9).readable, "a group return outside a group is not a move");
	s = span(10);
	check(s.count == 3 && window_at(s, 0).directions && window_at(s, 0).buttons == 0x5 && window_at(s, 1).directions && !window_at(s, 1).buttons &&
			  window_at(s, 2).directions && window_at(s, 2).first == 10,
		"chickens, a fresh back and a held direction read the directions");
	s = span(11);
	check(s.count == 3 && !window_at(s, 0).landing && window_at(s, 0).buttons == 0x3 && window_at(s, 1).landing && window_at(s, 2).buttons == 0xf,
		"an unread landing reads nothing; a grab's class is no landing; a tech roll is; nothing fresh reads every button");
	check(s.follow_up == 3 && !span(0).follow_up, "a pair's cancel: the move can start a pair up to its last frame");
	{
		moveset_def late;
		late.sequences = {{59, {2, 2, 3}}};
		cancel_def automatic_pair = automatic(-1, 30);
		automatic_pair.extra = 0x1800;
		cancel_def skipped_pair = follow_up(1, 90, 91);
		skipped_pair.option = moves::option_skipped;
		late.moves = {{1, {follow_up(1, 20, 45), automatic_pair, skipped_pair, on(0x8007, 0, -1, 70, 80)}}};
		const layout laid = lay_out(late);
		const move_span later = recording_v2::span_of_move(laid.banks, laid.moves[1][0], layout::base[1]);
		check(later.follow_up == 44, "or up to the frame before its target commits; an automatic pair counts, a skipped one not");
		check(later.count == 2 && later.windows[1].sequence && later.windows[1].first == 12, "a sequence in 70..80 with 59 frames reads from 12");
	}
	{
		moveset_def open;
		open.moves = {{1, {on(0, 0x2, -1, 1, 15)}}};
		const layout unterminated = lay_out(open, false);
		check(!recording_v2::span_of_move(unterminated.banks, unterminated.moves[1][0], layout::base[1]).readable, "a requirement list without its end");
	}
	{
		memory banks;
		banks.put32(0x21000000 + move_field::cancels, 0x21100000);
		for (u32 at = 0; at <= moves::max_cancels; ++at)
			banks.put32(0x21100000 + at * cancel_field::bytes + cancel_field::requirements, 0x21200000);
		banks.put16(0x21200000, moves::requirement_end);
		check(!recording_v2::span_of_move(banks, 0x21000000, 0x21000000).readable, "a cancel list without its end");
	}
	{
		moveset_def many;
		move_def move{1};
		for (u16 at = 0; at < 30; ++at)
			move.cancels.push_back(on(0, 0x1, -1, at, at));
		many.moves = {move};
		const layout crowded = lay_out(many);
		check(!recording_v2::span_of_move(crowded.banks, crowded.moves[1][0], layout::base[1]).readable, "more windows than a span keeps");
	}
	check(moves::code_buttons(0) == 0 && moves::code_buttons(0x2003) == 0x3 && moves::code_buttons(0x0050) == 0x5 && moves::code_buttons(0x4001) == 0xf,
		"a code's buttons: fresh, held and released nibbles, or all four");
}

PBD_TEST(PbdThrowBreakRule, AnIncompleteMoveDoesNotReplaceItsEscapeWindows)
{
	auto escape = on(0, 0x2003, -1, 3, 11, 12);
	escape.extra = pair_class;
	moveset_def set;
	set.moves = {{1, {escape}}};
	const auto lay = lay_out(set);
	const u32 move = lay.moves[1][0], bank = layout::base[1];
	const u32 buttons = read32(lay.banks, move + move_field::cancels) + cancel_field::buttons;
	for (const bool legacy : {false, true})
	{
		span_cache cache;
		bool missing = true;
		const auto read = [&](u32 at, auto& value)
		{
			if (at == buttons && missing)
			{
				check(sizeof(value) == 2);
				missing = false;
				return false;
			}
			return lay.banks(at, value);
		};
		check(!cache.get(read, move, bank, legacy).readable && !missing);
		const auto span = cache.get(read, move, bank, legacy);
		check(span.readable && span.count == 1 && span.windows[0].buttons == 3);
		if (!legacy)
			check(break_at(span, 11, false).buttons == both);
	}
}

PBD_TEST(PbdThrowBreakRule, AMovesWindowsAreReadOncePerGame)
{
	moveset_def set;
	set.moves = {{1, {tech_roll(-1, 50, 59)}}, {1, {break_cancel(break_class::two, -1, 10, 23, 24)}}};
	layout lay = lay_out(set);
	span_cache spans;
	const u32 first = lay.moves[1][0], second = lay.moves[1][1];
	check(spans.get(lay.banks, first, layout::base[1], true).windows[0].first == 50 && spans.get(lay.banks, second, layout::base[1]).windows[0].first == 10,
		"each move's own span");
	check(spans.get(lay.banks, first, layout::base[1]).count == 0, "a version change cannot reuse the old landing window");
	check(spans.get(lay.banks, first, layout::base[1], true).count == 1);
	// The cache answers from what it read while the game lasts, and reads again after a match start or end.
	lay.banks.put16(layout::base[1] + 0x10000 + cancel_field::first, 45);
	check(spans.get(lay.banks, first, layout::base[1], true).windows[0].first == 50, "kept within the game");
	spans.clear();
	check(spans.get(lay.banks, first, layout::base[1], true).windows[0].first == 45, "read again after a match change");
	check(!spans.get(lay.banks, 0, layout::base[1]).readable && !spans.get(lay.banks, first, 0).readable, "no move or no moveset, no span");
}

PBD_TEST(PbdThrowBreakVersionTwo, OnlyAHeldPlayersEscapeWindowsReadAhead)
{
	move_span span;
	span.readable = true;
	span.count = 4;
	span.windows[0] = {1, 4, 0x2, false, false, false};
	span.windows[1] = {18, 19, 0x3, false, false, false};
	span.windows[2] = {10, 23, 0x3, false, true, false};
	span.windows[3] = {43, 52, 0xf, false, false, true};
	actor_view held{.human = true, .frame = 3, .move = 0x21401000, .moveset = 0x21000000, .move_moveset = 0x21400000, .gate_open = true};
	check(recording_v2::escapes_at(held, span, false, recording_v2::hold_status::held, 0).buttons == two && !recording_v2::escapes_at(held, span, false, recording_v2::hold_status::held, 0).directions, "frame 3: the tackle's 2");
	held.frame = 5;
	check(!recording_v2::escapes_at(held, span, false, recording_v2::hold_status::held, 0).any(), "between windows nothing");
	held.frame = 18;
	check(recording_v2::escapes_at(held, span, false, recording_v2::hold_status::held, 0).buttons == both, "two windows at once");
	held.frame = 45;
	check(!recording_v2::escapes_at(held, span, false, recording_v2::hold_status::held, 0).any() && recording_v2::escapes_at(held, span, true, recording_v2::hold_status::held, 0).buttons == escape_buttons,
		"a tech roll keeps the delay, unless the developer switch counts it");
	actor_view own = held;
	own.move_moveset = own.moveset;
	own.frame = 3;
	check(!recording_v2::escapes_at(own, span, false, recording_v2::hold_status::held, 0).any(), "the fighter's own moves never move an input");
	own.frame = 12;
	check(recording_v2::escapes_at(own, span, false, recording_v2::hold_status::held, 0).buttons == both, "but a break window does, for a mirror match that may share one moveset");
	actor_view computer = held;
	computer.human = false;
	computer.frame = 3;
	check(!recording_v2::escapes_at(computer, span, false, recording_v2::hold_status::held, 0).any(), "computer fighters never");
	move_span chicken;
	chicken.readable = true;
	chicken.count = 1;
	chicken.windows[0] = {1, 10, 0x5, true, false, false};
	held.frame = 4;
	check(recording_v2::escapes_at(held, chicken, false, recording_v2::hold_status::held, 0).buttons == (one | three) && recording_v2::escapes_at(held, chicken, false, recording_v2::hold_status::held, 0).directions,
		"a chicken reads directions");
	held.facing = 2;
	check(!recording_v2::escapes_at(held, chicken, false, recording_v2::hold_status::held, 0).directions, "a facing the step's table does not cover moves no direction");
	check(!recording_v2::escapes_at(held, move_span{}, false, recording_v2::hold_status::held, 0).any(), "an unreadable move moves nothing");

	// A press that arrives late misses where a window other than a sequence reads its button; a sequence counts it from the
	// command history.
	held.facing = 0;
	held.frame = 18;
	check(recording_v2::escapes_at(held, span, false, recording_v2::hold_status::held, 0).timed == both, "the reversal's 1+2 and the break read their buttons now");
	move_span lock;
	lock.readable = true;
	lock.count = 2;
	lock.windows[0] = {1, 60, 0x3, false, false, false, true};
	lock.windows[1] = {50, 52, 0x4, false, false, false, false};
	check(recording_v2::escapes_at(held, lock, false, recording_v2::hold_status::held, 0).buttons == both && !recording_v2::escapes_at(held, lock, false, recording_v2::hold_status::held, 0).timed, "a sequence alone");
	held.frame = 51;
	check(recording_v2::escapes_at(held, lock, false, recording_v2::hold_status::held, 0).timed == three, "beside a button window");
	// While the hold can go on, all four buttons, but for the L frames before a landing option.
	held.frame = 30;
	check(recording_v2::escapes_at(held, span, false, recording_v2::hold_status::continuing, 6).buttons == escape_buttons && !recording_v2::escapes_at(held, span, false, recording_v2::hold_status::continuing, 6).timed &&
			  recording_v2::escapes_at(held, span, false, recording_v2::hold_status::continuing, 6).continuing && !recording_v2::escapes_at(held, span, false, recording_v2::hold_status::held, 6).any(),
		"between windows, while the holder can start another pair");
	held.frame = 18;
	check(recording_v2::escapes_at(held, span, false, recording_v2::hold_status::continuing, 6).continuing && !recording_v2::escapes_at(held, span, false, recording_v2::hold_status::held, 6).continuing, "in a window too");
	held.frame = 30;
	held.frame = 36;
	check(recording_v2::escapes_at(held, span, false, recording_v2::hold_status::continuing, 6).buttons == escape_buttons && !recording_v2::escapes_at(held, span, false, recording_v2::hold_status::continuing, 7).any() &&
			  !recording_v2::escapes_at(held, span, false, recording_v2::hold_status::continuing, 7).continuing,
		"a press must not reach the landing option at 43 by its copy");
	held.frame = 45;
	check(recording_v2::escapes_at(held, span, true, recording_v2::hold_status::continuing, 6).buttons == escape_buttons && !recording_v2::escapes_at(held, span, false, recording_v2::hold_status::continuing, 6).any(),
		"nor after it, unless the developer switch counts tech rolls");
	own.frame = 30;
	check(!recording_v2::escapes_at(own, span, false, recording_v2::hold_status::continuing, 6).any(), "never in the fighter's own moves");
}

PBD_TEST(PbdThrowBreakVersionTwo, AHoldContinuesWhileTheThrowerCanStartAPair)
{
	// Side 0 held in the mount, which the thrower's pair gave it; side 1 the thrower, in the mount that started the pair,
	// which can start another pair in frames 1..44.
	const world w = mount_chain_world();
	guest g;
	g.banks = &w.lay.banks;
	memory& m = g.state;
	m.put32(side_0 + actor_field::moveset, layout::base[0]);
	m.put32(side_0 + actor_field::move_moveset, layout::base[1]);
	m.put32(side_0 + actor_field::move, w.lay.moves[1][1]);
	m.put16(side_0 + actor_field::move_class, reaction_class);
	m.put32(side_1 + actor_field::moveset, layout::base[1]);
	m.put32(side_1 + actor_field::move_moveset, layout::base[1]);
	m.put32(side_1 + actor_field::move, w.lay.moves[1][9]);
	m.put16(side_1 + actor_field::move_class, pair_class);
	m.put16(side_1 + actor_field::frame, 30);
	span_cache spans;
	const auto span_of = [&](u32 move, u32 moveset)
	{
		return spans.get(g, move, moveset, true);
	};
	const auto continues = [&](u32 address = side_0)
	{
		return recording_v2::hold_continues(g, address, *read_actor_checked(g, address), span_of);
	};
	check(span_of(w.lay.moves[1][9], layout::base[1]).follow_up == 44 && span_of(w.lay.moves[1][10], layout::base[1]).follow_up == 17,
		"a pair's last frame, or the frame before its target commits");
	check(continues(), "the thrower's mount can still start a pair");
	m.put16(side_1 + actor_field::frame, 44);
	check(continues(), "up to its last such frame");
	m.put16(side_1 + actor_field::frame, 45);
	check(!continues(), "not after it");
	m.put16(side_1 + actor_field::frame, 30);
	m.put32(side_1 + actor_field::move, w.lay.moves[1][12]);
	check(!continues(), "a thrower's move without a pair");
	m.put32(side_1 + actor_field::move, w.lay.moves[1][9]);
	m.put16(side_0 + actor_field::move_class, pair_class);
	check(!continues(), "a pair the held fighter started itself (a reversal)");
	m.put16(side_0 + actor_field::move_class, 0);
	check(!continues(), "a move the held fighter committed itself (an escape, a restart, a fall)");
	m.put16(side_0 + actor_field::move_class, reaction_class);
	m.put16(side_0 + actor_field::queued_class, 0);
	check(continues(), "+0x310 is the queued move's class, 0 once the reaction runs: never read");
	// The reaction outlasts the move that gave it: the thrower has gone on to a move of its own that can start a pair (a walk
	// or a throw attempt), committed from a cancel that starts none.
	m.put16(side_1 + actor_field::move_class, 0x0080);
	check(!continues(), "a holder that left the move whose pair gave the reaction");
	m.put16(side_1 + actor_field::move_class, 0x0213);
	check(!continues(), "nor any other class");
	m.put16(side_1 + actor_field::move_class, pair_class);
	m.put32(side_1 + actor_field::move_moveset, layout::base[0]);
	check(!continues(), "a thrower in another moveset's move");
	m.put32(side_1 + actor_field::move_moveset, layout::base[1]);
	m.put32(side_0 + actor_field::move_moveset, layout::base[0]);
	check(!continues(), "a fighter in its own moves");
	m.put32(side_0 + actor_field::move_moveset, layout::base[1]);
	const auto held = read_actor_checked(g, side_0);
	check(held && continues() && !recording_v2::hold_continues(g, side_0 + 4, *held, span_of), "no other address is a fighter");
	// Side 1 held by side 0 reads side 0's move.
	check(!continues(side_1), "the thrower is not held");
}

PBD_TEST(PbdThrowBreakRule, CalibrationGuardReactionsAreNotEscapeWindows)
{
	// Two guard reactions in the attacker's table (moves 572 and 748) are not escape windows: their cancels read
	// requirements and time, never input, and table ownership alone proves no grab.
	cancel_def guard = automatic(-1, 1);
	guard.requirements = {{135, 4}, {32938, 32768}, {32939, 0}, {32931, 0}, {189, 0}, {32843, 1}};
	guard.last = 2;
	guard.extra = 0x2400;
	moveset_def set;
	set.moves = {{1, {guard}}, {1, {guard}}, {1, {automatic(0, 44)}}};
	set.moves[2].cancels[0].extra = pair_class;
	const layout lay = lay_out(set);
	guest g;
	g.banks = &lay.banks;
	for (const u32 address : {side_0, side_1})
	{
		g.state.put32(address + actor_field::moveset, address == side_0 ? layout::base[0] : layout::base[1]);
		g.state.put32(address + actor_field::move_moveset, layout::base[1]);
		g.state.put32(address + actor_field::life, 0x00910000);
	}
	g.state.put32(side_1 + actor_field::move, lay.moves[1][2]);
	g.state.put16(side_1 + actor_field::move_class, pair_class);
	g.state.put16(side_1 + actor_field::frame, 1);
	g.state.put16(side_0 + actor_field::move_class, 0x2400);
	span_cache spans;
	const auto span_of = [&](u32 move, u32 moveset)
	{
		return spans.get(g, move, moveset);
	};
	const auto no_source = [](u16, u32) -> std::optional<u16>
	{
		check(false, "a guard reaction must never request a future word");
		return std::nullopt;
	};
	for (const u32 move : {lay.moves[1][0], lay.moves[1][1]})
	{
		g.state.put32(side_0 + actor_field::move, move);
		check(span_of(move, layout::base[1]).readable && !span_of(move, layout::base[1]).count, "the guard has no input window");
		for (u32 delay = 1; delay <= max_lookahead; ++delay)
		{
			std::array<port_record, 2> row{};
			row[0].previous_known = true;
			row[0].previous_ahead = static_cast<u8>(delay);
			row[0].previous_step = 99;
			for (u16 frame = 1; frame <= 30; ++frame)
			{
				g.state.put16(side_0 + actor_field::frame, frame);
				check(!recording_v2::hold_continues(g, side_0, *read_actor_checked(g, side_0), span_of), "class 0x2400 is not the pair's 0x1f57 reaction");
				const step_plan plan = at_word_load(g, side_0, *read_actor_checked(g, side_0), 0, 100, {delay, delay}, row, false, span_of, no_source);
				check(!plan.refusal && !plan.use.reads() && !plan.writes() && !plan.view, "ordinary guarding keeps its delayed input");
			}
		}
	}
}

PBD_TEST(PbdThrowBreakRule, ReactionsWithCommandsKeepTheDelayExceptInOldRecordings)
{
	// A recovery that sets the guard, a group that also lends its direction to the fallback stance scan,
	// and a hit reaction with a button command. The opponent's bank owns all three.
	auto guard = on(0x0002, 0, -1, 1, 255);
	guard.requirements = {{0x8073, 0x3029}};
	guard.extra = 0x2400;
	auto down = on(0x000e, 0, -1, 9, 255);
	down.requirements = {{78, 0}};
	down.extra = 0x0080;
	moveset_def set;
	set.groups = {{down}};
	set.moves = {{1, {guard}}, {1, {group_jump(0)}}, {1, {on(0, 0x100f, -1, 1, 17)}}};
	const layout lay = lay_out(set);
	guest g;
	g.banks = &lay.banks;
	auto& m = g.state;
	m.put32(side_0 + actor_field::moveset, layout::base[0]);
	m.put32(side_0 + actor_field::move_moveset, layout::base[1]);
	m.put32(side_0 + actor_field::life, 0x00910000);
	m.put16(side_0 + actor_field::queued_class, reaction_class);
	m.put16(side_1 + actor_field::move_class, pair_class);
	m.put32(side_1 + actor_field::move_moveset, layout::base[1]);
	span_cache cache;
	bool old_rule = false;
	const auto spans = [&](u32 move, u32 bank)
	{
		return cache.get(g, move, bank, old_rule);
	};
	for (u32 delay = 1; delay <= max_lookahead; ++delay)
	{
		using json = pbd::json::json_value;
		const auto old = json::object({{"version", json::number(2)}, {"left", json::number(delay)}, {"right", json::number(0)}});
		const auto recorded = read_record(&old);
		check(recorded && record_json(*recorded).find("version")->text == "2");
		session_state peer;
		peer.configure_peer(setting::on, true, delay);
		for (u32 index = 0; index < 3; ++index)
		{
			const bool button = index == 2;
			const u16 stock = index == 1 ? held_mask(pad_back) : 0;
			const u16 later = button ? two : held_mask(index ? pad_back : pad_back | pad_down);
			m.put32(slot_of(0), stock);
			m.put32(side_0 + actor_field::move, lay.moves[1][index]);
			m.put16(side_0 + actor_field::move_class, index == 0 ? 0x0401 : index == 1 ? 0x0058 :
																						 0x00dc);
			m.put16(side_0 + actor_field::frame, index == 1 ? 54 : 11);
			for (const bool legacy : {true, false})
			{
				std::array<port_record, 2> row{};
				old_rule = legacy;
				check(!take_recorded(row, nullptr, legacy ? *recorded : peer.recorded(), false));
				row[0].previous_known = row[0].previous_gate_open = true;
				row[0].previous_ahead = static_cast<u8>(delay);
				row[0].previous_step = 99;
				u32 reads = 0;
				const auto words = [&](u16 port, u32 tick) -> std::optional<u16>
				{
					check(!port && (tick == 100 + delay || tick == 99 + delay));
					++reads;
					return tick == 100 + delay ? later : stock;
				};
				const auto plan = at_word_load(g, side_0, *read_actor_checked(g, side_0), 0, 100, {delay, 0}, row, false, spans, words);
				const auto absent = [](u16, u32) -> std::optional<u16>
				{
					return std::nullopt;
				};
				const auto tail = at_word_load(g, side_0, *read_actor_checked(g, side_0), 0, 100, {delay, 0}, row, false, spans, absent);
				if (legacy)
				{
					check(says(tail.refusal, "throw_break_source_missing"));
					check(!plan.refusal && reads == 2 && plan.use.reads());
					if (button)
						check(plan.slot == two && plan.early == two);
					else
						check(plan.view == (index ? 0x00100001u : 0x00020002u), "held back instead of fresh back, or early down-back");
				}
				else
					check(!reads && !plan.needed() && !plan.held_move && !tail.refusal, "an ordinary command must never borrow input from a later step");
			}
		}
		check(record_json(peer.recorded()).find("version")->text == "3");
	}
}

PBD_TEST(PbdThrowBreakRule, AHoldCanRestartOrContinueButCannotLendItsTimingToRecovery)
{
	// A paired reaction ends in a mount. The mount can restart or switch guards without another pair commit.
	// A landing command and a return to stance are exits, even if a later reaction uses this bank again.
	auto restart = on(0, 0x2003, 1, 1, 255);
	restart.extra = 0x0401;
	moveset_def set;
	set.moves = {{1}, {1, {restart, on(0, 0x2001, 2, 1, 255), tech_roll(3, 60, 68)}}, {1, {on(0, 0x2002, 1, 1, 255)}},
		{1, {on(0x0010, 0, -1, 1, 255)}}};
	layout lay = lay_out(set);
	const auto& moves = lay.moves[1];
	const u32 end = read32(lay.banks, moves[0] + move_field::cancels);
	lay.banks.put16(end + cancel_field::target, 1);
	lay.banks.put32(end + cancel_field::extra, read32(lay.banks, end + 2 * cancel_field::bytes + cancel_field::extra));
	guest g;
	g.banks = &lay.banks;
	auto& m = g.state;
	m.put32(side_0 + actor_field::moveset, layout::base[0]);
	m.put32(side_0 + actor_field::move_moveset, layout::base[1]);
	m.put32(side_0 + actor_field::life, 0x00910000);
	m.put16(side_0 + actor_field::frame, 5);
	span_cache cache;
	const auto spans = [&](u32 move, u32 bank)
	{
		return cache.get(g, move, bank);
	};
	const auto words = [](u16, u32) -> std::optional<u16>
	{
		return 0;
	};
	const auto step = [&](const port_record& before, u32 index, u16 entry, u32 tick)
	{
		m.put32(side_0 + actor_field::move, moves[index]);
		m.put16(side_0 + actor_field::move_class, entry);
		std::array<port_record, 2> row{};
		carry(row[0], &before, tick);
		const auto plan = at_word_load(g, side_0, *read_actor_checked(g, side_0), 0, tick, {3, 0}, row, false, spans, words);
		check(!plan.refusal);
		take_plan(row[0], plan);
		note_step(row[0], *read_actor_checked(g, side_0), 0);
		return row[0];
	};
	const auto given = step({}, 0, reaction_class, 50);
	const auto mount = step(given, 1, 0x0080, 51);
	check(!given.use.reads() && mount.held_move && !mount.use.reads(), "the list end led into the mount guard");
	const auto again = step(mount, 1, 0x0401, 52);
	check(again.held_move && !again.use.reads(), "a restart preserves the hold without advancing guard");
	port_record pause;
	carry(pause, &again, 53);
	const auto shifted = step(pause, 2, 0x0080, 54);
	check(shifted.held_move && !shifted.use.reads() && !step(shifted, 2, 0x0080, 55).use.reads(), "a switch of mount guard after a skipped step");
	check(!step(given, 3, 0x0080, 51).use.reads(), "the old hold has no link to this move");
	check(!step(mount, 3, 0x0090, 52).use.reads(), "a landing ends the hold");
	check(!step(mount, 3, 0x0401, 52).use.reads(), "a crouch recovery and a hold restart have the same class");
	check(!step(mount, 2, 0x00dc, 52).use.reads(), "a hit is not a switch of guard");
	check(!step(step(mount, 3, 0x0058, 52), 2, 0x0080, 53).use.reads(), "no hold remains after a block");
}

PBD_TEST(PbdThrowBreakVersionTwo, CalibrationTargetMovesHaveEscapeWindows)
{
	// The intended targets: one fighter's follow-up hold (move 494) and another's hold with break and direction windows
	// (move 1099). A wrong button in the follow-up hold restarts the same foreign move with class 0x0401; its windows still
	// read input without the pair's class marker.
	moveset_def set;
	set.moves = {{1, {on(0, 0x2001, 0, 1, 11), on(0, 0x2002, 0, 1, 11), on(0, 0x2008, 0, 1, 11), on(0, 0x2004, 2, 1, 11)}},
		{1, {break_cancel(break_class::both, 2, 1, 15, 1), on(0x000e, 0, 2, 1, 30), on(0x8001, 0, 2, 1, 30), on(0x8002, 0, 2, 1, 30)}},
		{1, {}, true}};
	const layout lay = lay_out(set);
	actor_view held{.human = true, .frame = 11, .move = lay.moves[1][0], .moveset = layout::base[0], .move_moveset = layout::base[1], .gate_open = true};
	const move_span follow_up = recording_v2::span_of_move(lay.banks, held.move, held.move_moveset);
	check(follow_up.readable && recording_v2::escapes_at(held, follow_up, false, recording_v2::hold_status::held, 3).buttons == escape_buttons,
		"the follow-up hold reads the right and lockout buttons");
	held.frame = 12;
	check(!recording_v2::escapes_at(held, follow_up, false, recording_v2::hold_status::held, 3).any(), "the follow-up hold's window closes after frame 11");
	held.move = lay.moves[1][1];
	const move_span break_hold = recording_v2::span_of_move(lay.banks, held.move, held.move_moveset);
	check(break_hold.readable && recording_v2::escapes_at(held, break_hold, false, recording_v2::hold_status::held, 3).buttons == both &&
			  recording_v2::escapes_at(held, break_hold, false, recording_v2::hold_status::held, 3).directions,
		"the second hold's break and direction windows are recognized");
	held.frame = 30;
	check(!recording_v2::escapes_at(held, break_hold, false, recording_v2::hold_status::held, 3).buttons && recording_v2::escapes_at(held, break_hold, false, recording_v2::hold_status::held, 3).directions,
		"the held-down window outlasts the break window");
	held.frame = 31;
	check(!recording_v2::escapes_at(held, break_hold, false, recording_v2::hold_status::held, 3).any(), "ordinary directions after frame 30 keep their delay");
}

PBD_TEST(PbdThrowBreakRule, APortReadsAheadByItsAppliedDelay)
{
	check(lookahead(true, true, 3u) == 3, "the applied delay");
	check(lookahead(false, true, 3u) == 0, "rule off");
	check(lookahead(true, false, 3u) == 0, "a word not at hand that many ticks ahead");
	check(lookahead(true, true, std::nullopt) == 0, "zero until the agreed delay is applied");
	check(lookahead(true, true, 0u) == 0 && lookahead(true, true, 6u) == 6, "delay 0 changes nothing; the full delay");

	std::array<port_record, 2> row{};
	session_state peer;
	peer.configure_peer(setting::on, true, std::nullopt);
	check(peer.on && !peer.applied && peer.lookahead_of(row) == std::array<u32, 2>{0, 0},
		"an automatic delay, or a fixed one below 4: 0 until input_delay_applied");
	peer.apply_delay(2);
	check(peer.lookahead_of(row) == std::array<u32, 2>{2, 2}, "then the applied delay, for both ports");
	peer.apply_delay(1);
	check(peer.lookahead_of(row) == std::array<u32, 2>{1, 1}, "a later application is followed, down as well");
	session_state fixed;
	fixed.configure_peer(setting::on, true, 4u);
	check(fixed.applied && fixed.lookahead_of(row) == std::array<u32, 2>{4, 4}, "a delay fixed at configure applies at once");
	session_state no_phase;
	no_phase.configure_peer(setting::on, false, 4u);
	check(no_phase.lookahead_of(row) == std::array<u32, 2>{0, 0}, "without the phase delay and the entry sample, nothing");
	session_state peer_default;
	peer_default.configure_peer(setting::unset, true, 3u);
	check(!peer_default.on && peer_default.lookahead_of(row) == std::array<u32, 2>{0, 0}, "a peer session runs it only when asked");
	check(peer.on && !peer.tech_rolls && !peer_default.on, "asked for, it runs; tech rolls keep the delay");

	session_state practice;
	practice.configure_practice(setting::unset);
	check(!practice.on && !practice.tech_rolls, "Practice runs it only when asked");
	practice.configure_practice(setting::on);
	row[0].practice_delay = 3;
	row[1].practice_delay = 3;
	check(practice.lookahead_of(row) == std::array<u32, 2>{3, 0}, "Practice: the player's port by its delay, never the dummy's");
	row[0].practice_delay = 0;
	check(practice.lookahead_of(row) == std::array<u32, 2>{0, 0}, "a Practice word that did not wait");
	practice.configure_practice(setting::off);
	row[0].practice_delay = 3;
	check(practice.lookahead_of(row) == std::array<u32, 2>{0, 0}, "switched off");

	check(read_setting(nullptr) == setting::unset && read_setting("") == setting::unset, "unset");
	check(read_setting("1") == setting::on && read_setting("0") == setting::off && read_setting("yes") == setting::invalid,
		"1, 0 and nothing else");
}

PBD_TEST(PbdThrowBreakRule, AbsentSwitchKeepsTheRuleOff)
{
	constexpr u32 basis = 0x811c9dc5;
	for (const char* text : {static_cast<const char*>(nullptr), ""})
	{
		for (u8 delay = 0; delay <= 6; ++delay)
		{
			std::array<port_record, 2> row{};
			row[0].practice_delay = row[1].practice_delay = delay;
			row[0].lookahead = row[1].lookahead = delay;
			session_state peer;
			peer.configure_peer(read_setting(text), true, std::nullopt);
			peer.apply_delay(delay);
			check(!peer.on && peer.lookahead_of(row) == std::array<u32, 2>{},
				"an absent switch leaves peer input at its ordinary delay");
			check(!peer.recorded().any() && peer.options_digest(basis) == basis && !peer.match_changed(true),
				"an absent switch adds no recording rule, digest change or match-start refusal");
			session_state practice;
			practice.configure_practice(read_setting(text));
			check(!practice.on && practice.lookahead_of(row) == std::array<u32, 2>{},
				"an absent switch leaves Practice input at its ordinary delay");
		}
	}
}

PBD_TEST(PbdThrowBreakRule, AMatchNeverStartsBeforeTheDelayIsApplied)
{
	session_state peer;
	peer.configure_peer(setting::on, true, std::nullopt);
	check(says(peer.match_changed(true), "throw_break_lookahead_unset"), "a match before the delay is applied");
	check(!peer.match_changed(false), "leaving a match is no start");
	peer.apply_delay(3);
	peer.movesets_checked = true;
	check(!peer.match_changed(true) && !peer.movesets_checked, "a match after it; its movesets are compared again");
}

PBD_TEST(PbdThrowBreakRule, BothPcsMustPlayTheSameRule)
{
	session_state peer;
	peer.configure_peer(setting::on, true, std::nullopt);
	peer.apply_delay(3);
	constexpr u32 basis = 0x811c9dc5u;
	check(peer.options_digest(basis) == 0xc30150feu, "version 3 at three frames on both sides");
	// A legacy playback flag cannot add a landing rule to a live game's record or digest.
	peer.tech_rolls = true;
	check(peer.options_digest(basis) == 0xc30150feu && peer.recorded() == lookahead_setting{{3, 3}});
	pbd::peer_announcements::session_digests current, legacy;
	current.options.take(1, peer.options_digest(basis));
	legacy.options.take(1, 0x1fd928f9u);
	current.receive(legacy.message());
	legacy.receive(current.message());
	check(says(current.mismatch(), "session_options_mismatch") && says(legacy.mismatch(), "session_options_mismatch"),
		"both peers refuse different rules even at the same delay");
	u32 version_1 = basis;
	for (const u32 byte : {0x54u, 0x42u, 3u, 3u})
		version_1 = (version_1 ^ byte) * 0x01000193u;
	check(peer.options_digest(basis) != version_1, "and the rule's version, so a build of the whole-word rule refuses at the start");
	session_state other;
	other.configure_peer(setting::on, true, 2u);
	check(other.options_digest(basis) != peer.options_digest(basis), "another L hashes differently");
	session_state off;
	off.configure_peer(setting::off, true, 3u);
	session_state zero;
	zero.configure_peer(setting::on, true, 0u);
	check(off.options_digest(basis) == basis && zero.options_digest(basis) == basis && !off.match_changed(true),
		"rule off and L = 0 play as stock and hash as stock");
	session_state practice;
	practice.configure_practice(setting::on);
	check(!practice.match_changed(true) && practice.options_digest(basis) == basis, "Practice has no other peer");
}

PBD_TEST(PbdThrowBreakRule, OneBankForBothFightersIsASharedMoveset)
{
	memory guest;
	check(!shared_moveset(guest), "no movesets loaded yet");
	guest.put32(side_0 + actor_field::moveset, 0x2162df00);
	guest.put32(side_1 + actor_field::moveset, 0x216aa4c0);
	check(!shared_moveset(guest), "two fighters run their own banks");
	guest.put32(side_1 + actor_field::moveset, 0x2162df00);
	check(shared_moveset(guest), "one bank for both fighters");
}

PBD_TEST(PbdThrowBreakRule, AStepComparesWithTheLastStepThatRan)
{
	port_record first{}, second{}, third{}, fourth{};
	carry(first, nullptr, 10);
	check(!first.previous_known, "no row before: unknown");
	first.practice_word = two;
	first.stock = held_mask(two | pad_back);
	first.ahead = 3;
	first.use.mask = both;
	first.held_move = 0x21401000;
	first.escape.base = 10;
	first.escape.early[1] = {0x03, 0, 0, 0};
	note_step(first, {true, 0, 1, 0, 0, 0, false, 0}, one);
	check(first.stepped && first.held == one && !first.gate_open, "the step, its gate and what it held");
	carry(second, &first, 11);
	check(second.previous_known && second.previous_step == 10 && !second.previous_gate_open &&
			  second.previous_held == one && second.previous_practice_word == two &&
			  second.previous_stock == held_mask(two | pad_back) && second.previous_ahead == 3 &&
			  second.previous_read,
		"the tick before, with its gate, held mask, Practice word, stock word, L and whether it read ahead");
	check(second.held_move == first.held_move && second.escape == first.escape && !settled(second), "the hold and the presses the rule tracks");
	// Tick 11 does not step (a paused simulation); tick 12 still compares with tick 10.
	carry(third, &second, 12);
	check(third.previous_known && third.previous_step == 10 &&
			  third.previous_stock == held_mask(two | pad_back) && third.previous_read &&
			  third.escape == first.escape,
		"across ticks without a step");
	note_step(third, {true, 0, 2, 0, 0, 0, true, 0}, both);
	third.stock = held_mask(forward);
	third.escape = {};
	carry(fourth, &third, 13);
	check(fourth.previous_step == 12 && fourth.previous_gate_open && fourth.previous_held == both && fourth.previous_stock == held_mask(forward) &&
			  !fourth.previous_read && settled(fourth) && settled_after(third, 12),
		"the newest step; with nothing tracked, settled");
	check(fourth.held_move == first.held_move, "the hold survives a skipped input step");

	port_record record{};
	record.practice_word = one;
	check(practice_word_at(record, 12, 12) == one && !practice_word_at(record, 12, 10), "this tick's word; no earlier step known");
	record.previous_known = true;
	record.previous_step = 10;
	record.previous_practice_word = two;
	check(practice_word_at(record, 12, 10) == two && !practice_word_at(record, 12, 11), "the previous step's word, and no other tick's");
}

PBD_TEST(PbdThrowBreakRule, TheLatchEntryFindsWhatTheWordLoadPlanned)
{
	moveset_def set;
	set.moves = {{0, {on(0, 0x2, -1, 1, 10)}}, {1, {break_cancel(break_class::both, 2, 1, 10, 1)}}};
	const layout lay = lay_out(set);
	guest g;
	g.banks = &lay.banks;
	memory& m = g.state;
	// Side 1 on port 1, in the hold (move 1 of the opponent's moveset, 1+2 in 1..10) at frame 5. L is 3.
	m.put32(side_1 + actor_field::controller, 0x00000101);
	m.put16(side_1 + actor_field::port, 1);
	m.put32(side_1 + actor_field::moveset, layout::base[0]);
	m.put32(side_1 + actor_field::move_moveset, layout::base[1]);
	m.put32(side_1 + actor_field::move, lay.moves[1][1]);
	m.put16(side_1 + actor_field::move_class, reaction_class);
	m.put16(side_1 + actor_field::frame, 5);
	m.put32(side_1 + actor_field::life, 0x00910000);
	std::array<port_record, 2> row{};
	port_record& record = row[1];
	std::map<u32, u16> words;
	const auto held_at = [&](u16 port, u32 source) -> std::optional<u16>
	{
		const auto found = words.find(source);
		return port == 1 && found != words.end() ? std::optional<u16>{found->second} : std::nullopt;
	};
	span_cache spans;
	const auto span_of = [&](u32 move, u32 moveset)
	{
		return spans.get(g, move, moveset);
	};
	const std::array<u32, 2> ahead{0, 3};
	const auto prepare = [&](u16 stock, u16 previous_stock, u32 previous_held, escape_state escape = {})
	{
		row = {};
		record.previous_known = record.previous_gate_open = true;
		record.previous_step = 99;
		record.previous_ahead = 3;
		record.previous_stock = previous_stock;
		record.escape = escape;
		m.put32(slot_of(1), stock);
		m.put32(side_1 + actor_field::previous_held, previous_held);
	};
	const auto plan_at = [&](u32 tick)
	{
		return at_word_load(g, side_1, *read_actor_checked(g, side_1), 1, tick, ahead, row, false, span_of, held_at);
	};
	// The step loads what the plan left, and the latch entry checks it.
	const auto step_and_check = [&](const step_plan& p, std::optional<step_registers> registers = std::nullopt)
	{
		take_plan(record, p);
		if (p.slot)
			m.put32(slot_of(1), *p.slot);
		if (p.previous_held)
			m.put32(side_1 + actor_field::previous_held, *p.previous_held);
		const u16 held = static_cast<u16>(read32(g, slot_of(1)));
		const step_registers loaded = registers.value_or(step_registers{held, static_cast<u16>(held & ~read32(g, side_1 + actor_field::previous_held))});
		note_step(record, *read_actor_checked(g, side_1), loaded.held);
		return check_latch_entry(g, side_1, *read_actor_checked(g, side_1), record, loaded);
	};

	// Neither a missing direction in the stock slot nor an unknown previous word permits a substitution.
	prepare(pad_back, 0, 0);
	words = {{102, 0}, {103, one}};
	for (const u32 missing : {slot_of(1), side_1 + actor_field::previous_held})
	{
		const auto read = [&](u32 at, auto& value)
		{
			return at != missing && g(at, value);
		};
		const auto failed = at_word_load(read, side_1, *read_actor_checked(read, side_1), 1, 100, ahead, row, false, span_of, held_at);
		take_plan(record, failed);
		check(!failed.actor && !failed.needed() && !record.loaded() && read32(g, slot_of(1)) == pad_back);
	}
	const auto intact = plan_at(100);
	check(intact.actor == side_1 && intact.stock == pad_back && intact.slot == (pad_back | one));
	check(!step_and_check(intact) && record.stock == pad_back);

	// 2 pressed now (in the word 3 ticks ahead): it fires, and is noted for its copy at word 103.
	words = {{102, held_mask(pad_down)}, {103, held_mask(two | pad_down)}};
	const u16 stock = held_mask(start_button | forward);
	prepare(stock, stock, stock);
	step_plan plan = plan_at(100);
	check(!plan.refusal && plan.port == 1 && plan.stock == stock && plan.held_move && plan.early == two, "the press counts from the word ahead");
	check(plan.use.mask == both && plan.use.source == 103 && plan.use.word == two && plan.use.uses_previous && plan.use.previous_source == 102 &&
			  plan.use.previous_word == 0,
		"the step used buttons 1 and 2 of words 103 and 102, not their directions");
	check(plan.slot == u16{held_mask(start_button | forward | two)} && !plan.previous_held, "the slot holds it, with the stock directions");
	check(plan.escape.base == 100 && plan.escape.early[1] == std::array<u8, 4>{0x03, 0, 0, 0} && !plan.escape.used_held, "word 103 is due in the stock words");
	check(!step_and_check(plan), "the latch entry finds the planned word, with 2 pressed");
	prepare(stock, stock, stock);
	check(says(step_and_check(plan, step_registers{stock, 0}), "throw_break_model_mismatch"), "the step loaded the stock word");
	prepare(stock, stock, stock);
	check(says(step_and_check(plan, step_registers{0, 0}), "throw_break_model_mismatch"), "a blanked word outside Practice");
	m.put32(game_mode, practice_mode);
	prepare(stock, stock, stock);
	check(!step_and_check(plan, step_registers{0, 0}), "Practice blanks the word under its input display controls");
	m.put32(game_mode, 0);
	prepare(stock, stock, stock);
	{
		step_plan moved = plan;
		take_plan(record, moved);
		m.put32(side_1 + actor_field::previous_held, held_mask(two));
		const u16 held = static_cast<u16>(*moved.slot);
		note_step(record, *read_actor_checked(g, side_1), held);
		check(says(check_latch_entry(g, side_1, *read_actor_checked(g, side_1), record, {held, 0}), "throw_break_model_mismatch"),
			"+0x6c4 set by something else (input mode 0)");
	}

	// Word 103 rises in the stock words at tick 103: it is the copy of the press used at 100, so it is held but not fresh.
	words = {{105, held_mask(two)}, {106, held_mask(two)}};
	escape_state used;
	used.base = 102;
	used.early[1] = {0x01, 0, 0, 0};
	prepare(held_mask(two), 0, 0, used);
	record.previous_step = 102;
	plan = plan_at(103);
	check(plan.masked == two && !plan.early && plan.escape.used_held == 0x2 && plan.escape.early[1] == std::array<u8, 4>{}, "the copy is masked");
	check(!plan.slot && plan.previous_held == u32{two}, "+0x6c4 holds 2 already, so the step does not press it");
	check(!step_and_check(plan), "and the latch entry finds it held, not pressed");
	// Outside every window the copy is masked all the same.
	m.put32(side_1 + actor_field::move, lay.moves[0][0]);
	m.put32(side_1 + actor_field::move_moveset, layout::base[0]);
	m.put16(side_1 + actor_field::move_class, 0x80);
	prepare(held_mask(two), 0, 0, used);
	record.previous_step = 102;
	plan = plan_at(103);
	check(plan.masked == two && !plan.use.reads() && plan.slot == u16{0} && !plan.held_move, "a copy reaching the fighter's own move");
	// Another press, which did not fire ahead, fires as it arrives in the fighter's own move.
	prepare(held_mask(two), 0, 0);
	record.previous_step = 102;
	plan = plan_at(103);
	check(!plan.masked && !plan.missed && !plan.slot && !plan.previous_held && !plan.use.reads(), "a stock press in the fighter's own move: nothing written");
	// In a window it was made before the window opened: too early, it misses, held as A holds it and never fresh.
	m.put32(side_1 + actor_field::move, lay.moves[1][1]);
	m.put32(side_1 + actor_field::move_moveset, layout::base[1]);
	m.put16(side_1 + actor_field::move_class, reaction_class);
	prepare(held_mask(two), 0, 0);
	record.previous_step = 102;
	words = {{105, held_mask(two)}, {106, held_mask(two)}};
	plan = plan_at(103);
	check(plan.missed == two && !plan.masked && !plan.early && plan.escape.used_held == 0x2 && !plan.slot && plan.previous_held == u32{two},
		"a stock press in a window misses: held, not pressed");
	check(!step_and_check(plan), "and the latch entry finds it so");
	prepare(held_mask(two), 0, 0);
	record.previous_step = 102;
	words = {{105, 0}, {106, 0}};
	plan = plan_at(103);
	check(plan.missed == two && plan.slot == u16{0} && !plan.previous_held, "released in A: not held either");
	// A frame without fresh presses: the press ahead is used up, as offline.
	words = {{102, 0}, {103, held_mask(one)}};
	prepare(0, 0, no_fresh_mark);
	plan = plan_at(100);
	check(plan.use.no_fresh && plan.early == one && plan.escape.early[0] == std::array<u8, 4>{0x03, 0, 0, 0} && !plan.previous_held,
		"the game's no-fresh frame keeps its mark");

	// Refusals.
	words = {{102, 0}};
	prepare(0, 0, 0);
	check(says(plan_at(100).refusal, "throw_break_source_missing"), "a word not fixed yet is never guessed");
	words = {{103, 0}};
	check(says(plan_at(100).refusal, "throw_break_source_missing"), "nor the previous step's");
	words = {{102, 0}, {103, 0}};
	record.previous_known = false;
	check(!plan_at(100).needed(), "a window whose previous step is not held keeps stock timing");
	prepare(0, 0, 0);
	record.previous_ahead = 2;
	check(!plan_at(100).use.reads() && !plan_at(100).refusal, "the first step with a new L tracks from there");
	prepare(0, 0, 0);
	check(!at_word_load(g, side_1, *read_actor_checked(g, side_1), 0, 100, ahead, row, false, span_of, held_at).needed(), "another port's slot keeps stock timing");
	check(!at_word_load(g, side_1, *read_actor_checked(g, side_1), 0, 100, std::array<u32, 2>{0, 0}, row, false, span_of, held_at).refusal, "without L nothing is read");
	check(!at_word_load(g, side_1, *read_actor_checked(g, side_1), 1, 100, std::array<u32, 2>{3, 0}, row, false, span_of, held_at).use.reads(), "L of the other port");

	// A step the word load did not see.
	prepare(0, 0, 0);
	check(!check_latch_entry(g, side_1, *read_actor_checked(g, side_1), record, {0, 0}) && !record.use.reads() && record.escape.empty() && record.ahead == 0,
		"a window step from another source keeps stock timing and starts a fresh history");
	m.put32(side_1 + actor_field::move, lay.moves[0][0]);
	m.put32(side_1 + actor_field::move_moveset, layout::base[0]);
	prepare(held_mask(forward), 0, 0);
	check(!check_latch_entry(g, side_1, *read_actor_checked(g, side_1), record, {held_mask(forward), 0}) && record.stock == held_mask(forward),
		"a step that needed nothing still leaves its stock word for the next");
}

PBD_TEST(PbdThrowBreakRule, TheThrowersInputIsNeverReadAhead)
{
	// The thrower runs its own moves, whose cancels read input (follow-ups, the d/f+2 of a lift): nothing is read ahead or
	// written for it at any frame, whatever its words ahead hold.
	moveset_def set;
	set.moves = {{0, {on(0, 0x2, -1, 15, 65), on(0x0010, 0x3, -1, 1, 70), on(0x8007, 0, -1, 1, 70)}}};
	set.sequences = {{30, {1, 1, 2}}};
	const layout lay = lay_out(set);
	guest g;
	g.banks = &lay.banks;
	memory& m = g.state;
	m.put16(side_0 + actor_field::port, 0);
	m.put32(side_0 + actor_field::moveset, layout::base[0]);
	m.put32(side_0 + actor_field::move_moveset, layout::base[0]);
	m.put32(side_0 + actor_field::move, lay.moves[0][0]);
	m.put32(side_0 + actor_field::life, 0x00910000);
	span_cache spans;
	const auto span_of = [&](u32 move, u32 moveset)
	{
		return spans.get(g, move, moveset);
	};
	const auto held_at = [](u16, u32 source) -> std::optional<u16>
	{
		return static_cast<u16>(source % 3 ? held_mask(two | pad_back) : held_mask(one | forward));
	};
	std::array<port_record, 2> row{};
	row[0].previous_known = row[0].previous_gate_open = true;
	row[0].previous_ahead = 6;
	for (u16 frame = 0; frame <= 80; ++frame)
	{
		m.put16(side_0 + actor_field::frame, frame);
		m.put32(slot_of(0), held_mask(frame % 2 ? two : 0));
		row[0].previous_step = 99 + frame;
		row[0].previous_stock = held_mask(frame % 2 ? 0 : two);
		const step_plan plan = at_word_load(g, side_0, *read_actor_checked(g, side_0), 0, 100 + frame, std::array<u32, 2>{6, 6}, row, false, span_of, held_at);
		check(!plan.refusal && !plan.use.reads() && !plan.writes() && !plan.view && !plan.early && !plan.held_move && plan.escape.empty(),
			"the thrower's own moves are never moved");
	}
}

PBD_TEST(PbdThrowBreakRule, LockstepWaitsForBothWordsAhead)
{
	// Every lockstep row waits for the word L past it and the word L past its previous step, against which its presses
	// count, because a window may open only after the boundary.
	std::vector<u32> in{23};
	const auto arrived = [&](u32 source)
	{
		return listed(in, source);
	};
	port_record before;
	before.stepped = true;
	before.held_move = 0x21401000;
	check(!lookahead_arrived(before, 20, 3, arrived), "row 20 reads words 23 and 22; 22 has not arrived");
	in.push_back(22);
	check(lookahead_arrived(before, 20, 3, arrived), "both in");
	before.stepped = false;
	before.previous_known = true;
	before.previous_step = 15;
	check(!lookahead_arrived(before, 20, 3, arrived), "after a pause the previous step is 15: word 18");
	in.push_back(18);
	check(lookahead_arrived(before, 20, 3, arrived), "all in");
	check(lookahead_arrived(port_record{}, 20, 3, arrived), "even an unknown previous step waits for this row's source");
	in.clear();
	check(!lookahead_arrived(port_record{}, 20, 3, arrived), "a new window cannot bypass the wait");
	check(lookahead_arrived(before, 20, 0, [](u32)
			  {
				  return false;
			  }),
		"L 0 waits for nothing");
}

PBD_TEST(PbdThrowBreakRule, OnlyFinalWordsSurviveUntilTheNextStepOfTheSameHistory)
{
	port_record last;
	last.stepped = true;
	last.ahead = 2;
	for (u32 tick = 16; tick < 100; ++tick)
	{
		port_record row;
		carry(row, &last, tick);
		retain_comparison(row, tick, [&](u32 source) -> std::optional<u16>
			{
				check(source == 17 && tick >= 17 && tick <= 19);
				return tick == 19 ? std::optional<u16>{one} : std::nullopt;
			});
		check(row.previous_comparison.has_value() == (tick >= 19));
		last = row;
	}
	const auto arrived = [](u32 source)
	{
		return source == 102 || source == 103;
	};
	check(lookahead_arrived(last, 100, 2, arrived));
	check(!lookahead_arrived(last, 100, 3, arrived));
	lookahead_use use;
	const auto next = read_word_ahead(use, escape_view{both}, last, 0, 100, 2,
		[](u16, u32 source) -> std::optional<u16>
		{
			check(source == 102);
			return both;
		});
	check(next && next->pressed == two && sources_usable(use, arrived));
	last.stepped = true;
	last.ahead = 3;
	port_record changed;
	carry(changed, &last, 101);
	check(changed.previous_step == 100 && !changed.previous_comparison);
	port_record reset;
	last.stepped = false;
	carry(reset, &last, 101, 101);
	check(!reset.previous_known && !reset.previous_comparison);
}

PBD_TEST(PbdThrowBreakRule, OnlyTheInputAStepUsedIsCompared)
{
	lookahead_use use;
	use.mask = both;
	use.source = 103;
	use.word = two;
	use.uses_previous = true;
	use.previous_source = 102;
	use.previous_word = 0;
	check(!mispredicted(use, held_mask(two | forward), 0), "the buttons it used; the stick is not compared");
	check(!mispredicted(use, held_mask(two | three | start_button), held_mask(four)), "nor buttons 3 and 4, Start or Select");
	check(mispredicted(use, held_mask(one | two), 0), "another button it used");
	check(mispredicted(use, 0, 0), "a release");
	check(mispredicted(use, two, two), "the previous word too, against which the press counts");
	use.mask = static_cast<u16>(both | direction_bits);
	use.word = held_mask(two | pad_back);
	check(mispredicted(use, held_mask(two | forward), 0) && !mispredicted(use, held_mask(two | pad_back | three), 0),
		"while a window reads the stick, the stick too");
	use = {};
	check(!mispredicted(use, held_mask(pad_back), held_mask(two)), "a step that read nothing ahead");
}

PBD_TEST(PbdThrowBreakRule, OnlyStartAndSelectMayBeMasked)
{
	check(keeps_fight_buttons(0x0800) && keeps_fight_buttons(0x0100) && keeps_fight_buttons(0x0900) && keeps_fight_buttons(0),
		"Start and Select");
	check(!keeps_fight_buttons(0x0060) && !keeps_fight_buttons(0x0080) && !keeps_fight_buttons(0x2000), "anything a fighter reads");
}

PBD_TEST(PbdThrowBreakRule, AStepIsConfirmedOnlyWithItsWordsFromAhead)
{
	std::map<u32, u16> arrived{{10, held_mask(two)}, {13, held_mask(two | forward)}};
	const auto usable = [&](u32 t)
	{
		return arrived.count(t) != 0;
	};
	const auto received = [&](u32 t) -> std::optional<u16>
	{
		const auto found = arrived.find(t);
		return found != arrived.end() ? std::optional<u16>{found->second} : std::nullopt;
	};
	const lookahead_use stock{};
	check(sources_usable(stock, usable) && !known_misprediction(stock, received), "a stock row reads nothing ahead");
	lookahead_use window;
	window.mask = both;
	window.source = 13;
	window.word = two;
	window.uses_previous = true;
	window.previous_source = 12;
	window.previous_word = 0;
	check(!sources_usable(window, usable), "a window step waits for the previous step's word too");
	check(!known_misprediction(window, received), "the word that has arrived is the one it ran, in the bits it used");
	window.word = 0;
	check(known_misprediction(window, received), "a word that has arrived and differs is wrong at once, before the other arrives");
	window.word = two;
	arrived[12] = held_mask(one);
	check(sources_usable(window, usable) && known_misprediction(window, received), "and so is the previous step's");
	arrived[12] = held_mask(pad_back | three | start_button);
	check(!known_misprediction(window, received), "bits it did not use change nothing");

	// Rows 20..25: 23 reads word 30, which has not arrived.
	std::array<lookahead_use, 6> rows{};
	rows[2] = window;
	rows[3].mask = both;
	rows[3].source = 30;
	const auto use_at = [&](u32 t) -> const lookahead_use&
	{
		return rows[t - 20];
	};
	check(first_unconfirmed(20, 26, use_at, usable) == 23, "the first row whose words from ahead are not all usable");
	check(first_unconfirmed(20, 22, use_at, usable) == 22, "or the first whose own word is not, if that comes first");
	check(first_unconfirmed(24, 26, use_at, usable) == 26, "rows that read nothing ahead wait for nothing more");
	arrived[30] = 0;
	check(first_unconfirmed(20, 26, use_at, usable) == 26, "once the word arrives");
}

PBD_TEST(PbdThrowBreakRule, RoundEndWaitsForUnannouncedWindowSource)
{
	// A round transition can introduce a window after a step that did not read ahead. The remote word at 4191 is
	// present, but the word at 4192 arrives later over the link; the boundary must wait before any guest substitution.
	port_record before;
	before.stepped = true;
	before.ahead = 1;
	std::vector<u32> in{4190, 4191};
	const auto arrived = [&](u32 source)
	{
		return listed(in, source);
	};
	check(!lookahead_arrived(before, 4191, 1, arrived), "the first possible window waits for source 4192");
	in.push_back(4192);
	check(lookahead_arrived(before, 4191, 1, arrived), "the delayed word admits the tick");
	before.stepped = false;
	before.previous_known = true;
	before.previous_step = 4187;
	check(!lookahead_arrived(before, 4191, 1, arrived), "a pause also waits for the previous step's source 4188");
	in.push_back(4188);
	check(lookahead_arrived(before, 4191, 1, arrived), "both words are final after the pause");
}

PBD_TEST(PbdThrowBreakRule, EachRoundPlaysWithItsRecordedDelay)
{
	lookahead_rounds rounds;
	check(!rounds.any() && rounds.at(0) == lookahead_setting{} && rounds.at(500) == lookahead_setting{}, "no record: L 0, as before the rule");
	check(rounds.add(0, {{3, 3}}) && rounds.add(90, {{2, 2}, true}) && rounds.add(200, {{3, 3}}), "the game start, then each round");
	check(rounds.any() && rounds.at(0).lookahead[0] == 3 && rounds.at(89).lookahead[1] == 3 && rounds.at(90) == lookahead_setting{{2, 2}, true} &&
			  rounds.at(199).tech_rolls && rounds.at(200) == lookahead_setting{{3, 3}},
		"each input runs with the setting of the round it is in");
	check(!rounds.add(150, {{3, 3}}) && !rounds.add(300, {{7, 3}}), "a round out of order, or an L past the largest delay");
	check(rounds.add(200, {{1, 1}}) && rounds.at(250).lookahead[0] == 1, "a second value for the same input replaces the first");
	lookahead_rounds zeros;
	check(zeros.add(0, {}) && !zeros.any(), "L 0 everywhere reads nothing ahead");
}

PBD_TEST(PbdThrowBreakRule, PlaybackFollowsTheRecordedRule)
{
	session_state state;
	state.configure_playback(true);
	std::array<port_record, 2> row{};
	row[0].lookahead = 3;
	row[1].lookahead = 2;
	check(state.on && state.playback && state.lookahead_of(row) == std::array<u32, 2>{3, 2},
		"playback follows the recording, and a shared moveset only logs there, as in the players' games");
	state.configure_playback(false);
	check(!state.on && state.lookahead_of(row) == std::array<u32, 2>{}, "a recording without the rule plays as stock");
}

PBD_TEST(PbdThrowBreakRule, OnlyAnAppliedDelayIsRecorded)
{
	session_state peer;
	peer.configure_peer(setting::on, true, std::nullopt);
	check(peer.recorded() == lookahead_setting{}, "before the delay is applied nothing is recorded");
	peer.apply_delay(4);
	check(peer.recorded() == lookahead_setting{{4, 4}}, "the applied delay, both sides");
	peer.apply_delay(0);
	check(!peer.recorded().any(), "L 0 records as before the rule");
	session_state off;
	off.configure_peer(setting::off, true, 3);
	check(!off.recorded().any(), "the rule off records nothing");
}

PBD_TEST(PbdThrowBreakRule, AFixedDelayIsTheLookaheadOfBothSides)
{
	for (u32 delay = 0; delay <= max_lookahead + 1; ++delay)
		for (const bool fixed_ahead : {false, true})
		{
			session_state state;
			state.configure_peer(setting::on, fixed_ahead, delay);
			check(state.peer_lookahead == std::array<u32, 2>{lookahead(true, fixed_ahead, delay), lookahead(true, fixed_ahead, delay)});
		}
}

PBD_TEST(PbdThrowBreakRule, OrdinaryDirectionsAndButtonsNeverNeedAFutureWord)
{
	moveset_def set;
	set.moves = {{0, {on(0, 0x2002, 2, 1, 255)}}, {1, {break_cancel(break_class::one, 2, 1, 15, 1), on(0xe, 0, 2, 1, 30)}}, {0}};
	const world w(set);
	const auto no_word = [](u16, u32) -> std::optional<u16>
	{
		return std::nullopt;
	};
	for (const bool shared : {false, true})
		for (u32 delay = 1; delay <= max_lookahead; ++delay)
			for (const u16 entry : std::initializer_list<u16>{0x58, 0x80, 0x5b, 0xdc, 0xde, 0xdf, 0x401, 0x1ad6})
			{
				auto c = base_of(w);
				c.shared = shared;
				auto f = start(c);
				const bool own = entry == pair_class;
				commit(c, f, own ? 0 : 1, 4, entry);
				span_cache cache;
				const auto spans = [&](u32 move, u32 bank)
				{
					return cache.get(f.g, move, bank);
				};
				std::array<port_record, 2> rows{};
				auto& row = rows[0];
				row.previous_known = row.previous_gate_open = true;
				row.previous_ahead = static_cast<u8>(delay);
				row.previous_step = 41;
				for (const u16 old : numpad_table[0])
					for (const u16 way : numpad_table[0])
					{
						row.previous_stock = held_mask(old);
						f.g.state.put32(slot_of(0), held_mask(way | both | three));
						// A different previous_held can be legitimate even with no press in flight.
						f.g.state.put32(side_0 + actor_field::previous_held, held_mask(old | one));
						const auto plan = at_word_load(f.g, side_0, *read_actor_checked(f.g, side_0), 0, 42, {delay, 0}, rows, true, spans, no_word);
						check(!plan.needed() && !plan.held_move && plan.escape.empty(), "no writes or missing source on movement, block or hit");
					}
			}
}

PBD_TEST(PbdThrowBreakRule, ADelayedHeldButtonCannotRiseAgainAfterTheWindow)
{
	// In the last step of the window a button held at the ordinary delay is already up
	// at the player's pad. Its return to the ordinary word must not create a new edge.
	const world w = throw_world({{1, 4, 4, break_class::two}});
	for (u32 delay = 2; delay <= max_lookahead; ++delay)
	{
		auto c = base_of(w, 30);
		c.samples = timeline({{0, one, c.grab + 3}});
		const auto result = run(online(c, delay, delay));
		check(result.fired()[0] == 1 && !result.committed(2), "one held punch, no second rising edge");
	}
}
