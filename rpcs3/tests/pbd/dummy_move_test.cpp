#include "pbd_test.h"

#include "Emu/PBD/core/practice/pbd_dummy_move_channel.h"
#include "Emu/PBD/core/practice/pbd_dummy_move_input.h"
#include "Emu/PBD/core/practice/pbd_dummy_move_store.h"
#include "Emu/PBD/core/practice/pbd_practice_store.h"

#include <array>
#include <optional>

using pbd::test::check;

PBD_TEST(PbdDummyMove, EachContactChoosesOneOfItsMoves)
{
	using namespace pbd::practice::dummy_move;
	const auto lookup = [](u32 id) -> std::optional<variant_info>
	{
		if (id == 7)
			return variant_info{1, 1};
		if (id == 12)
			return variant_info{2, 2};
		return {};
	};
	scheduler player;
	settings configured;
	const auto unchanged = player.rng;
	check(!player.applied_contact(100, contact::guard, configured, lookup) && player.rng == unchanged,
		"Off consumes no random values and has no pending move");
	configured.after_guard = {source::moves, 0, {7, 12}};
	bool first = false, second = false;
	for (u32 frame = 101; frame < 201; ++frame)
	{
		check(player.applied_contact(frame, contact::guard, configured, lookup), "each new block chooses a move");
		const auto selected = *player.pending;
		check(selected.id == 7 || selected.id == 12, "selection stays within the selected rows");
		check(selected.variant == (selected.id == 12 ? 1u : 0u), "native categories two and four use variant one");
		first |= selected.id == 7;
		second |= selected.id == 12;
		const auto state = player.rng;
		check(!player.applied_contact(frame, contact::guard, configured, lookup) && player.rng == state,
			"repeated callbacks for the same contact do not choose twice");
	}
	check(first && second, "both selected moves occur in repeated reactions");
	configured.after_hit = {source::recording, 3};
	check(player.applied_contact(201, contact::hit, configured, lookup) && player.pending->slot == 3,
		"after being hit independently uses its recorded slot");
	configured.after_guard.ids.push_back(20);
	const auto state = player.rng;
	check(!player.applied_contact(300, contact::guard, configured, lookup) && player.rng == state,
		"a stale character selection is refused before random selection");
}

PBD_TEST(PbdDummyMove, AReactionWaitsForItsCountAndTheRecovery)
{
	using namespace pbd::practice::dummy_move;
	using pbd::practice::contact_counted;
	const auto lookup = [](u32 id) -> std::optional<variant_info>
	{
		return id == 7 ? std::optional<variant_info>{variant_info{1, 1}} : std::nullopt;
	};
	const reaction move{source::moves, 0, {7}};
	const settings configured{move, move};
	// One contact that the dummy recovers from at `earliest`; whether the reaction was armed for it.
	scheduler player;
	const auto contact_at = [&](u32 counter, contact kind, const gate& when, u32 earliest)
	{
		const bool armed = player.applied_contact(counter, kind, configured, lookup, when);
		player.recovered(earliest);
		player.advance(earliest);
		return armed;
	};

	const gate two_hits{contact_counted::hits, 2};
	check(!contact_at(100, contact::guard, two_hits, 112) && player.seen == 0, "a block does not count toward Hits");
	check(!contact_at(200, contact::hit, two_hits, 215) && player.seen == 1, "the first hit of two does not react");
	check(contact_at(300, contact::hit, two_hits, 315) && player.seen == 0, "the second hit reacts and the count starts again");
	check(!contact_at(400, contact::hit, two_hits, 415) && player.seen == 1, "so the next hit is the first of two again");

	player.reset();
	const gate three_blocks{contact_counted::blocks, 3};
	check(!contact_at(100, contact::guard, three_blocks, 112) && !contact_at(200, contact::guard, three_blocks, 212) && player.seen == 2,
		"two blocks of three");
	check(!contact_at(300, contact::hit, three_blocks, 320) && player.seen == 2, "a hit between them does not count toward Blocks");
	check(contact_at(400, contact::guard, three_blocks, 412) && player.seen == 0, "the third block reacts");

	// Every impact inside a string counts; an excluded contact cannot cancel a response already due.
	player.reset();
	const gate one_hit{contact_counted::hits, 1};
	check(!player.applied_contact(100, contact::guard, configured, lookup, one_hit), "a blocked first hit is not a counted hit");
	player.recovered(112);
	check(player.applied_contact(108, contact::hit, configured, lookup, one_hit) && player.pending,
		"the first hit counts even while still recovering from the block");
	player.reset();
	const gate one_block{contact_counted::blocks, 1};
	check(player.applied_contact(100, contact::guard, configured, lookup, one_block), "a block arms a Blocks reaction");
	check(player.applied_contact(108, contact::hit, configured, lookup, one_block) && player.pending,
		"a hit later in the same string keeps the counted block's reaction due");
	player.reset();
	const gate two_either{contact_counted::either, 2};
	check(!player.applied_contact(100, contact::guard, configured, lookup, two_either) &&
			  player.applied_contact(110, contact::guard, configured, lookup, two_either),
		"the second block of a string reaches After 2");
	player.advance(110 + series_gap_frames + 1);
	check(player.seen == 0, "recovery after a due response starts the count again");
	check(!player.applied_contact(400, contact::guard, configured, lookup, two_either), "the next block is the first of two again");
	check(player.applied_contact(410, contact::hit, configured, lookup, two_either), "a hit can supply the second counted contact");

	player.reset();
	player.applied_contact(100, contact::guard, configured, lookup, one_block);
	player.recovered(90);
	player.advance(105);
	check(player.seen == 1, "a recovery read before the contact belongs to the stun it ended");
	player.reset();
	check(player.seen == 0 && !player.pending, "Restart clears a partial count and its recovery wait");
	check(!player.applied_contact(100, contact::guard, configured, lookup, two_either), "the same frame after Restart is the first new contact");
	check(player.applied_contact(110, contact::guard, configured, lookup, two_either), "the new second contact arms a response");
	player.reset();
	check(!player.pending && player.seen == 0, "Restart also clears an already armed response");
	check(gate{} == gate{contact_counted::either, 1}, "the defaults react after every contact");
}

PBD_TEST(PbdDummyMove, AppliedContactsCountAcrossStrings)
{
	using namespace pbd::practice::dummy_move;
	contact_batch contacts;
	contacts.applied(100, true);
	contacts.applied(100, true);
	check(contacts.take() == std::array<u32, 2>{0, 1}, "a repeated block callback is counted once");
	contacts.applied(100, true);
	check(contacts.take() == std::array<u32, 2>{}, "a repeated boundary cannot count that block again");
	contacts.applied(108, true);
	contacts.applied(116, false);
	check(contacts.take() == std::array<u32, 2>{1, 1}, "later hits and blocks of the same string count separately");
	check(contacts.take() == std::array<u32, 2>{}, "contacts are consumed once per boundary");
	contacts = {};
	contacts.applied(100, true);
	check(contacts.take()[1] == 1, "a restart can reuse the old frame counter");

	using namespace pbd::practice;
	reaction_counter counter;
	counter.applied(false, contact_counted::blocks, 2);
	check(counter.seen == 1 && !counter.ready(), "one block waits for the second");
	counter.applied(true, contact_counted::blocks, 2);
	check(counter.seen == 1 && !counter.due, "a hit between the blocks is excluded");
	counter.applied(false, contact_counted::blocks, 2);
	check(counter.due && counter.seen == 2, "the second block of the string makes the reaction due");
	counter.applied(true, contact_counted::blocks, 2);
	check(counter.due && counter.seen == 2, "another hit cannot clear a due reaction");
	check(counter.ready() && !counter.due && counter.seen == 0, "the recovery frame consumes it and resets the count");
	check(!counter.ready(), "recovery never repeats the reaction");
}

PBD_TEST(PbdDummyMove, TheDummyActsOnTheFirstFrameItsReactionLeavesIt)
{
	using namespace pbd::practice::dummy_move;
	contact_batch contacts;
	contacts.terminal(90, 1, 20);
	check(!contacts.earliest && !contacts.free_next(90), "a reading before any contact says nothing");
	contacts.applied(100, true);
	contacts.terminal(100, 1, 30);
	check(!contacts.earliest, "a reading on the contact's own frame belongs to the move the contact interrupted");
	// The block reaction runs from cursor 1 on frame 101; its standing end command's window opens on cursor 19, frame 119.
	for (u32 frame = 101; frame < 118; ++frame)
	{
		contacts.terminal(frame, frame - 100, 19);
		check(contacts.earliest == 119u && !contacts.free_next(frame), "block stun");
	}
	contacts.terminal(118, 18, 19);
	check(contacts.free_next(118), "the word chosen after frame 118 plays on frame 119, the first one the dummy can act on");
	check(!contacts.free_next(119), "a reading the frame that ran last did not renew says nothing");
	contacts.terminal(125, 25, 19);
	check(contacts.earliest == 125u && contacts.free_next(125), "inside the window the dummy can act on every frame");
	check(contacts.take() == std::array<u32, 2>{0, 1} && contacts.free_next(125), "taking the contacts keeps the reading");
	contacts.applied(126, false);
	check(!contacts.earliest && !contacts.free_next(125), "the next contact clears it");
	// A crouching dummy hit on frame 200 is free on 242. No reading comes for it, and the attacker's next move starts on 225.
	contacts = {};
	contacts.crouch_reaction(200, 242);
	check(!contacts.free_next(300), "move data without its contact says nothing");
	contacts.applied(200, false);
	contacts.crouch_reaction(199, 220);
	check(!contacts.free_next(240), "move data of another contact says nothing");
	check(contacts.crouch_reaction(200, 242) && !contacts.crouch_reaction(200, 242));
	check(!contacts.free_next(240) && contacts.free_next(241), "the word chosen after frame 241 plays on frame 242");
	contacts.applied(241, false);
	check(!contacts.free_next(241) && !contacts.free_next(300), "a follow-up that lands in time clears it");
	contacts = {};
	contacts.terminal(127, 1, 2);
	check(!contacts.earliest, "a Restart clears the contact the reading needs");
}

PBD_TEST(PbdDummyMove, AReactionPlaysItsCommandIntoTheRecoveryBuffer)
{
	using namespace pbd::practice::dummy_move;
	pbd::move_list::command command;
	command.samples = {{0, 0x0100, 0}, {0x2000, 0x0201, 0}, {0x2010, 0x0301, 0}, {0, 0x1000, 0}};
	const auto words = command_words(command);
	check(words && words->size() == 21 && (*words)[0] == 0x2000 && (*words)[2] == 0x2010,
		"the stock duration bytes expand exactly and demonstration leading neutral is removed");
	input_player player;
	check(player.arm(*words, 1), "a validated command can target the dummy port");
	player.recovery(100, 10, 20);
	player.boundary(100, true, true);
	check(!player.input(1), "the motion waits until the stock recovery buffer can receive it");
	player.boundary(102, true, true);
	check(player.input(1) == 0x2000 && !player.input(0), "directional setup leaves the live player's port alone");
	player.boundary(103, true, true);
	check(player.input(1) == 0x2000, "a two-frame direction stays held for two advancing frames");
	player.boundary(104, true, true);
	check(player.input(1) == 0x2010, "the attack follows its native directional setup");
	player.boundary(105, true, true);
	check(player.input(1) == 0x2010 && player.position == 2, "the first attack stays buffered until the game accepts it");
	player.boundary(106, false, false);
	check(player.input(1) == 0 && player.position == 2, "pause blanks input and consumes no command frame");
	player.boundary(106, false, true);
	check(player.input(1) == 0x2010, "resume keeps the buffered input");
	player.accepted = true;
	player.boundary(107, true, true);
	check(player.position == 3 && player.input(1) == 0x2010, "accepted playback advances at native update cadence");
	player.stop();
	check(!player.input(1), "completion releases the dummy input route");
	command.samples[0][1] = 0x0102;
	check(!command_words(command), "unknown native sample flags are refused");
	command.samples[0] = {0x0800, 0x0100, 0};
	check(!command_words(command), "a game menu input can never become a dummy command");
}

PBD_TEST(PbdDummyMove, TheLaunchersListHasEveryFieldItReads)
{
	using namespace pbd::practice::dummy_move;
	const picker_catalog catalog{"test-9-26", 9, 26, {{7, "Example move", "1,2", true, 1}}};
	const settings selected{{source::moves, 0, {7}}, {source::off}};
	const auto status = pbd::json::json_parser(picker_status(catalog, selected, 13)).parse();
	const auto* moves = status.value ? status.value->find("moves") : nullptr;
	check(moves && moves->items.size() == 1 && status.value->find("playerRow") &&
			  status.value->find("reactions") && status.value->find("ack") && status.value->find("error"),
		"the launcher refuses a list with a field missing");
}

PBD_TEST(PbdDummyMove, ReactionsSurviveAProfilesReload)
{
	using namespace pbd::practice_store;
	using namespace pbd::practice::dummy_move;
	profile saved;
	saved.dummies[9].reactions = {{source::moves, 0, {7, 12}}, {source::recording, 4}};
	saved.dummies[13].reactions = {{source::off}, {source::moves, 0, {21}}};
	const auto decoded = parse_profile(serialize(saved, "test"));
	check(decoded.value && decoded.value->dummies == saved.dummies, "reaction settings survive per-character profile reload");
	check(!read_settings(nullptr), "an older profile has no reaction settings");
	const auto invalid = pbd::json::json_parser(
		R"({"afterGuard":{"source":"moves","ids":[7,7]},"afterHit":{"source":"off"}})")
	                         .parse();
	check(invalid.value && !read_settings(&*invalid.value), "duplicate selected rows are refused");
}

PBD_TEST(PbdDummyMove, ALongRecordedLeadInStillReachesTheAttack)
{
	pbd::practice::dummy_move::input_player player;
	std::vector<std::uint16_t> words(720, 0x2000);
	words.push_back(0x0010);
	check(player.arm(words, 1));
	player.recovery(0, 0, 0);
	for (unsigned frame = 0; frame <= 720; ++frame)
	{
		check(!player.stale(frame, 600));
		player.boundary(frame, true, true);
		check(player.input(1) == words[frame]);
	}
	check(player.stale(1321, 600));
	check(!player.stale(1321, UINT32_MAX));
	player.accepted = true;
	check(!player.stale(1321, 600));
}
