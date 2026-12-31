#include "pbd_test.h"

#include "Emu/PBD/core/practice/pbd_practice_punish.h"
#include "Emu/PBD/core/practice/pbd_practice_display_model.h"
#include "Emu/PBD/core/practice/pbd_punish_recovery.h"

#include <map>

namespace
{
	namespace frames = pbd::practice::frames;
	namespace punish = pbd::practice::punish;
	using frames::contact;
	using frames::tick;
	using pbd::test::check;
	using punish::label;

	frames::readiness_reading free_at(tick cursor)
	{
		frames::readiness_reading reading;
		reading.free = cursor;
		return reading;
	}

	// Dummy commits at 100, active at 114..115, takes its first input at 139. A block frees P1 at 126.
	struct exchange
	{
		frames::calculator data;
		punish::watch verdict;
		punish::popup word;
		punish::popup::recovery before{120, 37, 16, 0};

		exchange()
		{
			attack(100);
		}
		void attack(tick at)
		{
			word.commit(at, 120, data.latest[1]);
			data.commit_reading(1, 120, at, 1, free_at(40), true, 16, 15);
		}
		void block()
		{
			word.dummy_contact(114, contact::block);
			data.applied_contact(1, contact::block, 114);
			data.commit_reading(0, 220, 115, 1, free_at(12), false);
			before.contact = 1;
		}
		void strike(tick at = 136, contact kind = contact::hit, bool blockable = false)
		{
			data.commit_reading(0, 130, at - 9, 1, free_at(30), true, 11, 10);
			data.boundary(at);
			word.player_contact(at, data.displayed()[1], before);
			data.applied_contact(0, kind, at, frames::outcome_label::none, 0x0512, blockable);
		}
		bool see(tick at = 136)
		{
			const auto& out = data.displayed();
			word.boundary(at, out[0], verdict.boundary(out[0], out[1], at));
			return word.visible();
		}
	};
} // namespace

PBD_TEST(PbdPracticePunishPopup, BothAttackDataTypesRequireTheTrainingFrameDisplay)
{
	for (auto type : {1u, 2u})
	{
		check(punish::enabled(type, true));
		check(!punish::enabled(type, false));
	}
	check(!punish::enabled(0, true) && !punish::enabled(3, true) && !punish::enabled(~0u, true));
}

PBD_TEST(PbdPracticePunishPopup, BlockAndWhiffUseTheSameContactBeforeInputBoundary)
{
	for (bool blocked : {false, true})
	{
		for (tick at : {136u, 139u, 140u})
		{
			exchange sample;
			if (blocked)
				sample.block();
			sample.before.cursor = at - 99;
			sample.strike(at);
			check(sample.see(at) == (at <= 139));
		}
	}
	exchange missing;
	missing.block();
	missing.strike();
	missing.word.boundary(136, missing.data.latest[0], {});
	check(!missing.word.visible(), "a block needs the verdict");
	exchange late;
	late.block();
	late.strike();
	punish::result result;
	result.outcome = punish::verdict::late;
	late.word.boundary(136, late.data.latest[0], result);
	check(!late.word.visible());
}

PBD_TEST(PbdPracticePunishPopup, StartupActiveAndTradesInEitherOrder)
{
	for (tick at : {110u, 114u, 115u, 116u})
	{
		exchange sample;
		sample.before.cursor = at - 99;
		sample.strike(at);
		check(sample.see(at) == (at == 116));
	}
	for (bool first : {true, false})
	{
		exchange sample;
		if (first)
			sample.word.dummy_contact(136, contact::hit);
		sample.strike();
		if (!first)
			sample.word.dummy_contact(136, contact::hit);
		check(!sample.see());
	}
}

PBD_TEST(PbdPracticePunishPopup, HitStunBlockStunAndThrowsAreNotOwnRecovery)
{
	for (auto kind : {contact::hit, contact::block, contact::unavailable})
	{
		exchange sample;
		sample.strike(120, kind);
		sample.word.commit(121, 0, sample.data.latest[1]);
		sample.data.commit_reading(1, 210, 121, 1, free_at(35), false);
		sample.strike();
		check(!sample.see(), "a stale whiff result cannot qualify a hit in a reaction");
	}
	exchange held;
	held.word.commit(120, 0, held.data.latest[1]);
	held.strike();
	check(!held.see());
	exchange caught;
	caught.strike();
	caught.data.throw_connected(0);
	check(!caught.see());
	for (auto kind : {contact::block, contact::unavailable})
	{
		exchange sample;
		sample.strike(136, kind);
		check(!sample.see());
	}
}

PBD_TEST(PbdPracticePunishPopup, AThrowWaitsForItsDamageAndAnAnswerTakesTheWord)
{
	for (bool answered : {false, true})
		for (tick caught : {110u, 115u, 116u, 139u, 140u})
		{
			exchange sample;
			punish::popup dummy;
			sample.data.boundary(caught);
			sample.word.commit(caught + 1, 0, sample.data.latest[1], caught + 121);
			punish::popup::holds(sample.word, dummy, caught + 1, sample.data.latest[1]);
			sample.see(caught + 1);
			check(!sample.word.visible());
			if (answered)
				punish::popup::holds(dummy, sample.word, caught + 15, sample.data.latest[0]);
			auto& reached = answered ? dummy : sample.word;
			check(reached.thrown(caught + 40) && (answered ? !sample.word.thrown(caught + 40) : !dummy.thrown(caught + 40)));
			const auto word = caught <= 115 ? label::counter : caught <= 139 ? label::punish :
			                                                                   label::none;
			check(reached.revealed(caught + 50) == label::none && reached.revealed(caught + 51) == word);
		}
}

PBD_TEST(PbdPracticePunishPopup, AParryLeavesTheDummyOpenUntilItCanAct)
{
	for (tick at : {155u, 160u, 161u})
	{
		exchange sample;
		punish::popup dummy;
		sample.data.boundary(113);
		sample.word.commit(114, 0, sample.data.latest[1], 160);
		punish::popup::holds(sample.word, dummy, 114, sample.data.latest[1]);
		sample.word.acts();
		sample.strike(at);
		check(sample.see(at) == (at <= 160));
	}
}

PBD_TEST(PbdPracticePunishPopup, AParryOpensADummyWhoseAttackCannotBeNamed)
{
	enum class before
	{
		attack,
		thrown_at,
		hit,
		lost
	};
	for (auto state : {before::attack, before::thrown_at, before::hit, before::lost})
		for (tick at : {155u, 160u, 161u})
		{
			exchange sample;
			punish::popup dummy;
			sample.data.latest[1].last_active.reset();
			if (state == before::hit)
				sample.word.player_contact(105, sample.data.latest[1], {});
			if (state == before::lost)
				sample.word.interrupt();
			// A throw starts from an attempt of the player's own, a parry from no attack.
			if (state == before::thrown_at)
				dummy.commit(103, 130, sample.data.latest[0]);
			sample.data.boundary(113);
			sample.word.commit(114, 0, sample.data.latest[1], 160);
			dummy.commit(114, 0, sample.data.latest[0], 143);
			punish::popup::holds(sample.word, dummy, 114, sample.data.latest[1]);
			sample.word.acts();
			sample.strike(at);
			check(sample.see(at) == (state == before::attack && at <= 160));
		}
}

PBD_TEST(PbdPracticePunishPopup, MissingReadingsAndPriorContactDeclineAWhiff)
{
	for (const auto before : {punish::popup::recovery{0, 37, 16, 0}, {120, 0, 16, 0}, {120, 37, 0, 0}, {120, 16, 16, 0},
			 {120, 37, 16, ~0u}, {120, 37, 16, 1}, {121, 37, 16, 0}})
	{
		exchange sample;
		sample.before = before;
		sample.strike();
		check(!sample.see());
	}
	exchange unknown;
	unknown.data.latest[1].ready.reset();
	unknown.strike();
	check(!unknown.see());
	exchange early;
	early.data.latest[1].alt = 130;
	early.strike();
	check(!early.see());
	exchange extension;
	extension.block();
	extension.attack(117);
	extension.before = {120, 20, 16, 0};
	extension.strike();
	check(!extension.see(), "a connected string did not whiff");
}

PBD_TEST(PbdPracticePunishPopup, SelectedReactionPrecedesTheQueueAndTheLastAttackMustBeOver)
{
	namespace actor = pbd::actor_field;
	namespace move = pbd::move_field;
	constexpr tick dummy = pbd::game_address::actor(1), player = pbd::game_address::actor(0);
	constexpr tick bank = 0x20000000, first = bank + 0x1000, next = first + move::bytes;
	std::map<tick, tick> memory{{player + actor::move, 130}, {dummy + actor::move, first}, {dummy + actor::moveset, bank},
		{dummy + actor::move_moveset, bank}, {dummy + actor::reaction_result, bank + 0x800}, {dummy + actor::queued_move, 0},
		{dummy + actor::frame_direction, 1}, {dummy + actor::live_flags, 0}, {dummy + actor::frame, 37},
		{dummy + actor::attack_contact, 0}, {bank + pbd::moveset_field::moves, first}, {bank + pbd::moveset_field::move_count, 2},
		{first + move::attack_last, 16}, {next + move::attack_first, 0}};
	const auto read = [&](tick address)
	{
		return memory.contains(address) ? memory.at(address) : ~0u;
	};
	frames::calculator data;
	auto path = free_at(40);
	path.path[0] = next;
	path.path_count = 1;
	data.commit_reading(1, first, 100, 1, path, true, 16, 15);
	data.commit_reading(0, 130, 127, 1, free_at(30), true, 11, 10);
	data.boundary(136);
	frames::contact_reading reading;
	reading.attacker_level = 0x0512;
	const auto sample = [&]
	{
		return punish::read_recovery(data, reading, read, read, read);
	};
	const auto before = sample();
	check(before.move == first && before.cursor == 37 && before.last == 16 && before.contact == 0,
		"the applied hit has a selected record before the game queues the reaction move");
	for (const auto address : {dummy + actor::reaction_result, dummy + actor::move_moveset, dummy + actor::frame_direction,
			 dummy + actor::live_flags, player + actor::move, next + move::attack_first})
	{
		const auto saved = memory.at(address);
		memory.erase(address);
		check(!sample().move);
		memory[address] = saved;
	}
	memory[next + move::attack_first] = 4;
	check(!sample().move, "an automatic follow-up still has active frames ahead");
	memory[next + move::attack_first] = 0;
	memory[dummy + actor::live_flags] = frames::lying_flag;
	check(!sample().move);
	memory[dummy + actor::live_flags] = 0;
	reading.attacker_level = frames::throw_level;
	check(!sample().move);
	reading.attacker_level = 0x0512;
	data.applied_contact(0, contact::hit, 136);
	check(!sample().move, "a hit has already interrupted the attack even before its reaction commits");
}

PBD_TEST(PbdPracticePunishPopup, EarlierHitAndFasterCursorExcludeRecovery)
{
	exchange mixed;
	mixed.word.dummy_contact(113, contact::hit);
	mixed.block();
	mixed.strike();
	check(!mixed.see(), "a later block cannot undo an earlier hit in the same action");
	exchange fast;
	fast.before.cursor = 41;
	fast.strike();
	check(!fast.see(), "the animation already passed the free cursor");
}

PBD_TEST(PbdPracticePunishPopup, Exactly120AdvancingUpdatesIncludingTheHit)
{
	exchange sample;
	sample.strike();
	for (tick at = 136; at < 256; ++at)
	{
		if (at == 147)
			sample.strike(at);
		check(sample.see(at));
		for (unsigned pause = 0; pause < 3; ++pause)
			check(sample.see(at), "repeated boundaries do not consume the word");
	}
	check(!sample.see(256), "neither a combo hit nor a persistent result restarted it");
}

PBD_TEST(PbdPracticePunishPopup, FreshPunishRestartsAndDiscontinuitiesClear)
{
	exchange sample;
	sample.block();
	sample.strike();
	for (tick at = 136; at < 320; ++at)
	{
		if (at == 164)
			sample.attack(at);
		if (at == 200)
		{
			sample.before.contact = 0;
			sample.strike(at);
		}
		check(sample.see(at));
	}
	check(!sample.see(320));
	for (tick jump : {0u, 135u, 138u})
	{
		exchange reset;
		reset.strike();
		check(reset.see() && !reset.see(jump));
	}
	exchange reset;
	reset.strike();
	check(reset.see());
	reset.word.reset();
	check(!reset.see());
	exchange pending;
	pending.strike();
	pending.word.reset();
	check(!pending.see(), "a situation load also drops an unfinished hit");
}

PBD_TEST(PbdPracticePunishPopup, SingleCounterNeedsAFreshHitAndLasts120Updates)
{
	exchange sample;
	sample.see(109);
	check(sample.word.observe({1, 0, 0, 0, 119}) == label::none, "restoring an old timer cannot open the row");
	sample.before.cursor = 11;
	sample.strike(110);
	for (tick age = 0; age < 120; ++age)
	{
		sample.see(110 + age);
		check(sample.word.observe({age ? 0u : 1u, 0, 0, 0, 119 - age}) == label::counter);
	}
	sample.see(230);
	check(sample.word.observe({}) == label::none);
}

PBD_TEST(PbdPracticePunishPopup, CounterAndPunishReplaceEachOtherWithoutStacking)
{
	exchange sample;
	sample.before.cursor = 11;
	sample.strike(110);
	sample.see(110);
	check(sample.word.observe({1, 0, 0, 0, 119}) == label::counter);
	for (tick at = 111; at < 201; ++at)
	{
		if (at == 164)
			sample.attack(at);
		sample.see(at);
	}
	sample.before.cursor = 37;
	sample.strike(201);
	sample.see(201);
	check(sample.word.observe({1, 0, 0, 0, 119}) == label::punish, "forced counter hit during recovery");
	for (tick at = 202; at < 220; ++at)
		sample.see(at);
	sample.strike(220);
	sample.see(220);
	check(sample.word.observe({1, 0, 0, 0, 119}) == label::counter);
}

PBD_TEST(PbdPracticePunishPopup, BothOpenersFollowTheDrawnComboPast120AndThroughRecovery)
{
	for (auto opener : {label::counter, label::punish})
	{
		exchange sample;
		if (opener == label::counter)
			sample.before.move = 0;
		sample.strike();
		sample.see();
		check(sample.word.observe({1, 0, 0, 0, opener == label::counter ? 119u : 0u}) == opener);
		for (tick age = 1; age < 190; ++age)
		{
			if (age == 11)
				sample.strike(136 + age);
			sample.see(136 + age);
			const punish::popup::panel hud{age < 11 ? 1u : age < 30 ? 2u :
																	  0u,
				age < 11 ? 0u : 2u,
				age < 11 ? 0u : 190 - age, age < 11 ? 0u : 36u, age == 11 ? 119u : 0u};
			check(sample.word.observe(hud) == opener, "even a forced counter on hit two keeps the opener");
		}
		sample.see(326);
		check(sample.word.observe({0, 2, 0, 36, 0}) == label::none);
	}
}

PBD_TEST(PbdPracticePunishPopup, ComboExpiryAndGuardableRestartsDropTheOldOpenerImmediately)
{
	for (bool split : {false, true})
	{
		exchange sample;
		sample.strike();
		sample.see();
		check(sample.word.observe({1, 0, 0, 0, 0}) == label::punish);
		sample.see(137);
		check(sample.word.observe({2, 2, 179, 29, 0}) == label::punish);
		if (split)
			sample.strike(138, contact::hit, true);
		sample.see(138);
		check(sample.word.observe({split ? 1u : 0u, 2, split ? 178u : 0u, 29, 0}) == label::none);
		check(sample.word.observe({2, 2, 179, 29, 0}) == label::none);
	}
	exchange missing;
	missing.strike();
	missing.see();
	check(missing.word.observe({1, 0, ~0u, 0, 0}) == label::none);
}

PBD_TEST(PbdPracticePunishPopup, BothWordsWaitForFrameElevenFromTheStrikeAndLeaveAtSeventy)
{
	for (const auto event : {label::punish, label::counter})
	{
		exchange sample;
		const tick hit = event == label::counter ? 110 : 136;
		sample.strike(hit);
		sample.see(hit);
		for (tick age = 1; age <= 71; ++age)
		{
			const auto row = sample.word.completed(hit + age, {1, 0, 0, 0, static_cast<std::uint32_t>(120 - age)});
			check(row.event == (age < 11 || age >= 70 ? label::none : event));
			sample.see(hit + age);
		}
	}
}

PBD_TEST(PbdPracticePunishPopup, CompletedPassPublishesOneConsistentResultAndFreezesOnPause)
{
	exchange sample;
	sample.strike();
	check(sample.word.completed(136, {}).event == label::none);
	sample.see();
	auto row = sample.word.completed(137, {1, 0, 0, 0, 119});
	check(row.event == label::none && !row.hits && !row.damage);
	sample.see(137);
	for (unsigned pause = 0; pause < 4; ++pause)
	{
		row = sample.word.completed(137, {});
		check(row.event == label::none && !row.hits);
		sample.see(137);
	}
	sample.strike(138);
	row = sample.word.completed(138, {1, 0, 0, 0, 118});
	check(row.event == label::none && !row.hits);
	sample.see(138);
	row = sample.word.completed(139, {2, 2, 179, 40, 117});
	check(row.event == label::none && row.hits == 2 && row.damage == 40);
	sample.see(139);
	row = sample.word.completed(140, {0, 2, 178, 40, 116});
	check(row.event == label::none && row.hits == 2 && row.damage == 40);
	sample.see(140);
	row = sample.word.completed(141, {0, 2, 0, 40, 115});
	check(row.event == label::none && !row.hits && !row.damage);
}

PBD_TEST(PbdPracticePunishPopup, AGuardGapCutsTheStockTotalsUntilTheGameRestartsItsCount)
{
	punish::popup word;
	pbd::practice::combo_tracker totals;
	frames::calculated attack;
	attack.move = 130;
	attack.contacted = true;
	attack.outcome = contact::hit;
	const auto frame = [&](tick now, tick damage, bool split, punish::popup::panel stock)
	{
		if (damage)
			attack.impact = now;
		attack.blockable = split;
		totals.frame(damage, false, split);
		word.boundary(now, attack, {}, &totals);
		return word.completed(now + 1, stock);
	};
	frame(110, 8, false, {1, 0, 0, 0, 0});
	check(frame(111, 12, true, {2, 2, 179, 20, 0}).hits == 0);
	check(frame(112, 0, false, {2, 2, 178, 20, 0}).hits == 0, "the old pair cannot return on an idle frame");
	const auto pair = frame(113, 4, false, {3, 3, 179, 24, 0});
	check(pair.hits == 2 && pair.damage == 16);
	word.reset();
	check(frame(114, 0, false, {0, 3, 178, 24, 0}).damage == 16, "the corrected numbers remain until expiry");
	check(!frame(115, 7, false, {1, 3, 177, 24, 0}).hits);
	check(frame(116, 6, false, {2, 2, 179, 13, 0}).damage == 13);
}

PBD_TEST(PbdPracticePunishPopup, GroundHitsStayOutOfTheTotalsWhileTheStockCounterGoesOn)
{
	punish::popup word;
	pbd::practice::combo_tracker totals;
	frames::calculated attack;
	attack.move = 130;
	attack.contacted = true;
	const auto frame = [&](tick now, tick damage, bool floor, punish::popup::panel stock)
	{
		if (damage)
			attack.impact = now;
		attack.grounded = floor;
		attack.outcome = floor ? contact::unavailable : contact::hit;
		if (damage && floor)
			totals.ground();
		else
			totals.frame(damage, false);
		word.boundary(now, attack, {}, &totals);
		return word.completed(now + 1, stock);
	};
	frame(110, 8, false, {1, 0, 0, 0, 0});
	check(frame(111, 12, false, {2, 2, 179, 20, 0}).hits == 2);
	auto shown = frame(112, 14, true, {3, 3, 179, 34, 0});
	check(shown.hits == 2 && shown.damage == 20);
	shown = frame(113, 9, true, {4, 4, 179, 43, 0});
	check(shown.hits == 2 && shown.damage == 20);
	word.reset();
	totals.reset();
	frame(114, 0, false, {0, 0, 0, 0, 0});
	frame(115, 9, true, {1, 0, 0, 0, 0});
	check(!frame(116, 9, true, {2, 2, 179, 18, 0}).hits, "ground hits alone are no combo");
	frame(117, 8, false, {1, 2, 178, 18, 0});
	check(frame(118, 6, false, {2, 2, 179, 14, 0}).hits == 2);
}

PBD_TEST(PbdPracticePunishPopup, CompletedPassDropsStaleNumbersAndNeverRestoresTheOldEvent)
{
	exchange sample;
	sample.strike(110);
	sample.see(110);
	auto row = sample.word.completed(111, {1, 0, 0, 0, 119});
	check(row.event == label::none && !row.hits);
	sample.see(111);
	sample.strike(112, contact::hit, true);
	row = sample.word.completed(112, {2, 2, 179, 35, 118});
	check(row.event == label::none && row.hits == 2);
	sample.see(112);
	row = sample.word.completed(113, {1, 2, 178, 35, 117});
	check(row.event == label::none && !row.hits && !row.damage);
	sample.see(113);
	row = sample.word.completed(114, {1, 2, 177, 35, 116});
	check(row.event == label::none && !row.hits && !row.damage, "old damage must not return one tick after a restart");
	sample.see(114);
	row = sample.word.completed(115, {2, 2, 179, 48, 115});
	check(row.event == label::none && row.hits == 2 && row.damage == 48);
	sample.word.reset();
	row = sample.word.completed(115, {2, 2, 179, 48, 119});
	check(row.event == label::none && !row.hits);
}

PBD_TEST(PbdPracticePunishPopup, LostOrDiscontinuousPanelCannotLeakAnOldOpener)
{
	for (tick at : {100u, 137u, 140u})
	{
		exchange sample;
		sample.strike();
		sample.see();
		const auto row = sample.word.completed(at, {2, 2, at == 137 ? ~0u : 179u, 29, 119});
		check(row.event == label::none && !row.hits);
		sample.see(at);
		check(sample.word.completed(at + 1, {0, 2, 178, 29, 118}).event == label::none);
	}
}
