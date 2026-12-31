#include "local_fight_fixture.h"
#include "Emu/PBD/emulator/rollback/pbd_rollback_tick_dispatch.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "test_switches.h"
#include "Emu/PBD/emulator/practice/pbd_practice_control_steps.h"

#include <array>

using namespace pbd;
using namespace pbd::session_runtime;
using pbd::test::check;
using pbd::test::local_fight_fixture;
using pbd::test::supported_game_identity;
using pbd::test::test_switches;

PBD_TEST_IN(local_fight_fixture, PbdPracticeDummy, PortFilterKeepsAllSelectSamplesAndInjectsStartAfterDelay)
{
	local_fight_fixture session;
	using pbd::practice::dummy_state;
	auto& practice = session.practice();
	practice.native.pause_valid = true;
	practice.native.paused = practice.native.flag = false;
	practice.dummy.enabled = true;
	practice.dummy.ignore_until_release = practice.dummy.mask_ui = false;
	practice.enabled = true;
	static u16 fresh = 0;
	static u32 reads = 0;
	fresh = 0;
	reads = 0;
	const auto read_host = []() noexcept -> u16
	{
		++reads;
		return fresh;
	};
	throw_break::port_record before{};
	const auto filter = [&](u32 port, u16 word, u16 generated = 0)
	{
		return practice.filter_port({port, 45, true, false, word, generated, read_host}, before);
	};
	for (unsigned source = 0; source < 3; ++source)
	{
		practice.dummy.pad = source == 0 ? 0x0100 : 0;
		fresh = source == 1 ? 0x0100 : 0;
		check(filter(0, source == 2 ? 0x0140 : 0x0040).word == 0);
		practice.dummy.pad = fresh = 0;
		check(filter(0, 0x0040).word == 0);
		check(filter(0, 0).word == 0);
		check(filter(0, 0x8000).word == 0x8000);
	}
	check(reads == 12);
	practice.dummy.state = dummy_state::playing;
	check(filter(1, 0x8000, 0x2000).word == 0x2000 && reads == 12);
	practice.input_delay_frames = 1;
	check(filter(0, 0x8000).word == 0 && before.practice_word == 0x8000 && before.practice_delay == 1);
	check(filter(0, 0x2000).word == 0x8000 && before.practice_word == 0x2000);
	check(filter(0, 0x0080).word == 0x2000);
	practice.native.pause_valid = false;
	practice.native.paused = true;
	check(filter(0, 0x0040).word == 0x0080);
	practice.native.pause_valid = true;
	practice.native.paused = false;
	check(filter(0, 0).word == 0x0040);
	check(filter(0, 0x0080).word == 0);
	practice.completed_input(46, false, {});
	check(filter(0, 0).word == 0);
	practice.dummy.state = dummy_state::ready;
	check(filter(0, 0x8000, 0x1000).word == 0x1000 && before.practice_delay == 0);
	practice.pause.requested = true;
	const auto pause = filter(0, 0x8000, 0x1000);
	check(pause.start && pause.word == 0x0800 && before.practice_word == pause.word);
	check(practice.pause.injected && practice.pause.injected_at == 45);
	check(filter(0, 0x8000, 0x1000).word == 0 && before.practice_word == 0);
	check(filter(1, 0x8000, 0x1000).word == 0);
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeDummy, GuestRouteAndGeneratedWordsRetainSeparateRules)
{
	local_fight_fixture session;
	using pbd::practice::dummy_state;
	auto& practice = session.practice();
	practice.native.pause_valid = true;
	practice.dummy.state = dummy_state::recording;
	check(!practice.uses_generated_word(0) && !practice.uses_generated_word(1));
	practice.dummy.enabled = true;
	for (const auto state : {dummy_state::recording, dummy_state::ready})
	{
		practice.dummy.state = state;
		check(practice.uses_generated_word(0) && practice.uses_generated_word(1));
		check(practice.dummy_route().driven);
	}
	practice.dummy.state = dummy_state::playing;
	practice.movement.pause.active = true;
	check(!practice.uses_generated_word(0) && practice.uses_generated_word(1));
	check(practice.dummy_route().getup);
	practice.native.pause_valid = false;
	check(!practice.dummy_route().driven && !practice.uses_generated_word(1));
	practice.dummy.state = dummy_state::idle;
	practice.native.pause_valid = true;
	practice.reactions.wakeup_control.armed = true;
	practice.reactions.wakeup_control.engaged = true;
	check(!practice.uses_generated_word(0) && practice.uses_generated_word(1));
	check(practice.dummy_route().driven);
	practice.reactions.wakeup_control.reset();
	check(!practice.uses_generated_word(0) && !practice.uses_generated_word(1));
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeDummy, LosingTheGamesPracticeDataEndsAReactionForGood)
{
	local_fight_fixture session;
	auto& practice = session.practice();
	auto call = session.make_boundary();
	u32 index = 1;
	bool restored = false;
	practice_control_steps steps{call, index, restored};
	practice.native.pause_valid = false;
	practice.dummy.state = pbd::practice::dummy_state::playing;
	practice.dummy.once = practice.dummy.reaction = true;
	steps.take().stop_unreadable_dummy(0, std::chrono::steady_clock::now());
	check(practice.dummy.state == pbd::practice::dummy_state::idle);
	check(!practice.dummy.reacting(), "the next playback would still be Offense's reaction");
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeDummy, SidestepKeepsControlUntilRecovery)
{
	using pbd::practice::movement::reaction_input;
	for (const auto input : {reaction_input::sidestep_left, reaction_input::sidestep_right})
	{
		local_fight_fixture session;
		using namespace pbd::practice;
		auto& practice = session.practice();
		auto call = session.make_boundary();
		practice_steps steps{call};
		practice.native.screen = screen_none;
		practice.native.pause_valid = practice.dummy.enabled = true;
		practice.native.paused = false;
		practice.training_mode = training_mode::offense;
		practice.offense.reaction.kind = after_contact::movement;
		practice.offense.reaction.input = input;
		steps.options().movement_refresh();
		practice.dummy.rest = true;
		practice.dummy.facing.verdict = movement::facing::toward;
		practice.contact.ready = true;
		steps.offense_begin(0);
		for (u32 frame = 0; frame < 25; ++frame)
		{
			// The fighter starts moving on release and returns to rest after the step.
			practice.dummy.rest = frame < 3 || frame >= 24;
			const auto word = steps.dummy_word(frame);
			check(frame < 3 ? word == 0x1000 || word == 0x4000 : word == 0, "only the tap supplies direction");
			check(practice.dummy_route().driven == (frame < 24), "restore Standing Guard only after sidestep recovery");
		}
	}
}

PBD_TEST(PbdPracticeDummy, ShortActionIntervalKeepsOtherTimings)
{
	local_fight_fixture session;
	auto& practice = session.practice();
	auto call = session.make_boundary();
	u32 index = 1;
	dummy_word_steps steps{practice_steps{call}.playback(), index};
	const auto rng = practice.dummy.rng;
	// A continuous movement keeps playback going with no action recorded.
	practice.movement.input_sequence.frames = {pbd::practice::movement::back};
	constexpr std::array<u32, 3> expected{6, 60, 120};
	for (u32 interval = 0; interval < expected.size(); ++interval)
	{
		practice.interval = interval;
		steps.next_cycle();
		check(practice.dummy.wait == expected[interval]);
		check(practice.dummy.rng == rng, "A fixed action interval drew a random number");
	}
	practice.interval = practice_store::shuffle_interval;
	for (u32 cycle = 0; cycle < 100; ++cycle)
	{
		steps.next_cycle();
		check(practice.dummy.wait >= 30 && practice.dummy.wait <= 120,
			"Shuffle's existing interval changed");
	}
}

namespace
{
	// Practice's fight with both fighters face up on the floor. Each is in the move of its bank that a get-up ends, which
	// Stand Up's command leaves.
	void lay_both_fighters_down()
	{
		check(vm::map(0x10050000, 0x10000, vm::block_size_64k));
		check(vm::falloc(0x10050000, 0x10000));
		vm::write32(supported_game::game_mode_address, 10);
		vm::write32(supported_game::scene_address, 17);
		vm::write32(0x10093230, 17);
		vm::write32(0x10052a50, 0x1008ebf4);
		vm::write32(0x1008ebf4, 0);
		vm::write32(0x1008ec60, 0);
		vm::write32(0x1008ec64, 0);
		constexpr std::array<u32, 2> actors{0x10090040, 0x10090910}, banks{0x10080000, 0x10081000}, tables{0x10082000, 0x10084000};
		for (unsigned side = 0; side < 2; ++side)
		{
			const u32 actor = actors[side], bank = banks[side], table = tables[side];
			vm::write32(actor + 0x5c, actors[1 - side]);
			vm::write16(actor + 0x3c, static_cast<u16>(side));
			vm::write32(actor + 0x50, bank);
			vm::write32(bank + 0x1e0, table);
			vm::write32(bank + 0x1e4, 64);
			const u32 commands = 0x10086000 + side * 0x1000;
			vm::write32(bank + 0x1b0, commands);
			vm::write32(bank + 0x1b4, 2);
			vm::write32(commands, 0x00002004);
			vm::write16(commands + 16, 1);
			vm::write16(commands + 18, 255);
			vm::write16(commands + 22, 0x50);
			vm::write32(commands + 24, 0x80000000);
			vm::write32(table + 0x17 * 0x4c + 0x14, commands);
			for (u32 id = 1; id <= 0x17; ++id)
				vm::write32(bank + 0xac + id * 4, id);
			vm::write32(actor + 0x48, 0);
			vm::write32(actor + 0x320, 0);
			vm::write32(actor + 0xc4, table + 0x17 * 0x4c);
			vm::write32(actor + 0xcc, 0x6084);
			vm::write16(actor + 0x96, 1);
			vm::write16(actor + 0x146, 1);
			vm::write16(table + 0x17 * 0x4c + 0x24, 60);
		}
	}
} // namespace

PBD_TEST_IN(local_fight_fixture, PbdPracticeDummy, DefenseRecordingGetsP1UpWithoutChangingTheP2Take)
{
	local_fight_fixture session;
	const test_switches switches{{"PBD_PRACTICE_REWIND", "1"}};
	const supported_game_identity identity;
	lay_both_fighters_down();
	auto& engine = session.engine();
	auto& playback = session.playback();
	auto& practice = session.practice();
	practice.dummy.enabled = true;
	practice.native.pause_valid = true;
	practice.native.paused = false;
	practice.training_mode = pbd::practice::training_mode::defense;
	practice.dummy.pad = 0x8040;
	practice.input_delay_frames = pbd::practice::max_input_delay;
	auto call = session.make_boundary();
	using state = pbd::practice::dummy_state;
	for (const auto recording : {state::ready, state::recording})
		for (u32 option = 0; option < pbd::practice::wakeup_option_count; ++option)
		{
			practice.dummy.state = recording;
			practice.offense.wakeup = static_cast<pbd::practice::wakeup_option>(option);
			practice.reactions.recording_wakeup.reset();
			vm::write32(0x1008f05c, 100);
			update_sample row;
			call.choose_practice_input(100, row);
			check(row.raw[0] == 0x1000 && row.raw[1] == 0x8040, "P1 gets up while the controller's P2 take stays exact, under every Wake-up menu choice");
			const auto filter = [&](u32 port)
			{
				return practice.filter_port({port, 100, engine.session.in_match, playback.takeover.ignore_pad_until_release,
												0, row.raw[port], pbd_local_pad_word},
					row.throw_break[port]);
			};
			const auto p1 = filter(0);
			check(p1.word == 0x1000 && !p1.start && row.throw_break[0].practice_delay == 0,
				"the final P1 latch retains get-up immediately at maximum input delay");
			const auto p2 = filter(1);
			check(p2.word == 0x8040 && !p2.start, "the final P2 latch retains the recording input");
			practice.native.paused = true;
			check(practice_steps{call}.port().recording_wakeup() == 0 && !practice.reactions.recording_wakeup.armed);
			practice.native.paused = false;
			practice.dummy.state = state::idle;
			check(practice_steps{call}.port().recording_wakeup() == 0 && !practice.reactions.recording_wakeup.armed, "ending the role swap releases P1");
			for (unsigned frame = 0; frame <= pbd::practice::max_input_delay; ++frame)
			{
				check(filter(0).word == 0, "returning P1 to the player cannot replay an automatic get-up from the delay queue");
			}
		}
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeDummy, RepeatedKnockdownsRetainEveryChoiceWithAndWithoutRestart)
{
	using namespace pbd::practice;
	local_fight_fixture session;
	const test_switches switches{{"PBD_PRACTICE_REWIND", "1"}};
	const supported_game_identity identity;
	lay_both_fighters_down();
	auto& engine = session.engine();
	auto& playback = session.playback();
	auto& practice = session.practice();
	practice.dummy.enabled = true;
	practice.native.pause_valid = true;
	practice.native.paused = false;
	practice.dummy.pad = 0x8040;
	practice.input_delay_frames = pbd::practice::max_input_delay;
	auto call = session.make_boundary();
	practice.training_mode = training_mode::offense;
	constexpr u32 actor = 0x10090910, table = 0x10084000, commands = 0x10087000;
	// Use an ordinary face-up floor for attacks whose availability depends on the landing pose.
	vm::write32(table + 7 * 0x4c + 0x14, commands);
	vm::write16(table + 7 * 0x4c + 0x24, 60);
	vm::write16(commands + 8, 43);
	u32 counter = 100;
	const auto sample = [&](u32 id, u32 flags)
	{
		vm::write32(actor + 0xc4, table + id * 0x4c);
		vm::write32(actor + 0xcc, flags);
		vm::write32(0x1008f05c, ++counter);
		practice.boundary_counter = counter;
		practice.boundary_counter_valid = practice.frame_advanced = true;
		practice_steps{call}.contacts().watch_contact(counter);
		update_sample row;
		call.choose_practice_input(counter, row);
		const auto p2 = practice.filter_port({1, counter, engine.session.in_match, playback.takeover.ignore_pad_until_release,
												 0, row.raw[1], pbd_local_pad_word},
			row.throw_break[1]);
		check(p2.word == row.raw[1] && !p2.start, "the final dummy latch retains the scheduled wake-up input");
		return movement::record_word(row.raw[1], call.practice.sides.dummy());
	};
	for (u32 selected = 0; selected < wakeup_option_count; ++selected)
		for (const bool hit : {false, true})
			for (unsigned restart = 0; restart < 3; ++restart)
			{
				practice.offense.wakeup = static_cast<wakeup_option>(selected);
				practice.restart_contact();
				for (unsigned knockdown = 0; knockdown < 4; ++knockdown)
				{
					if (restart == 1)
						practice.restart_contact();
					if (restart == 2)
						practice_steps{call}.restart_after_restore(counter);
					practice.dummy.ignore_until_release = practice.dummy.mask_ui = false;
					practice.dummy.hit = hit;
					check(sample(40, 0x6000) == 0, "the airborne knockdown sends no floor input");
					if (hit)
						check(practice.reactions.wakeup_control.native_action() ==
								  wakeup_native_action(practice.reactions.wakeup_control.choice),
							"each airborne knockdown retains the selected landing tech");
					const auto opening = sample(7, 0x6084);
					const auto& control = practice.reactions.wakeup_control;
					check(control.requested == static_cast<wakeup_option>(selected), "every knockdown retains the menu choice");
					if (selected != static_cast<u32>(wakeup_option::random))
					{
						const auto expected = choose_wakeup_input(static_cast<wakeup_option>(selected), ground_position::face_up_feet_toward, false);
						check(control.floor.plan.option == expected.option,
							"the requested option keeps its documented floor behavior");
					}
					const auto random = practice.dummy.rng;
					check(opening == (control.floor.plan.count ? control.floor.plan.words[0] : 0), "every knockdown receives its chosen opening");
					const bool spring = control.floor.plan.option == wakeup_option::spring_kick;
					check(sample(43, 0x6084) == (spring ? 0x0060 : 0), "an accepted grounded response keeps only the consecutive follow-up");
					for (unsigned frame = 0; frame < 12; ++frame)
						check(sample(7, 0x6084) == 0, "an accepted response or Stay Down never falls back to Stand Up");
					check(practice.dummy.rng == random, "a single knockdown never redraws its random choice");
					check(sample(1, 0x1000) == 0 && !practice.reactions.wakeup_control.armed,
						"standing releases the completed knockdown before the next one");
				}
			}
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeDummy, StartSkipVerifiesThePauseWordThatPracticeInjected)
{
	local_fight_fixture session;
	session.add_block(mapping_base & ~0xffffu);
	for (u32 bit = 4; bit < 16; ++bit)
		vm::write16(mapping_base + bit * 2, static_cast<u16>(1u << bit));
	auto& engine = session.engine();
	engine.rows.inputs.resize(1);
	engine.rows.extend(false);
	engine.rows.claim_match(0) = 1;
	engine.session.start_skip = true;
	auto& practice = session.practice();
	practice.native.pause_valid = true;
	practice.native.paused = practice.native.flag = false;
	practice.pause.requested = true;
	auto& row = engine.rows.claim_sample(0);
	row.entry_seen = true;
	row.entry_r1 = 0x110;
	auto& ppu = *session.owner;
	ppu.gpr[1] = ppu.gpr[26] = ppu.gpr[30] = ppu.gpr[31] = 0;
	ppu.gpr[28] = game_address::held_masks;
	ppu.gpr[27] = masks_address;
	ppu.gpr[21] = mapping_base;
	ppu.lr = session.pc = input_load_pc;
	tick_dispatch{session.make_boundary(), 0, row}.input_stages(false);
	check(!row.failure && row.ports[0].injected_r3 == pad_bits::start);
	ppu.gpr[25] = ppu.gpr[29] = pad_bits::start;
	const auto mask = pad_bits::mapped_mask(pad_bits::start);
	ppu.gpr[0] = ppu.gpr[9] = mask;
	vm::write32(game_address::held_masks, mask);
	vm::write32(masks_address, mask);
	session.pc = input_return_pc;
	tick_dispatch{session.make_boundary(), 0, row}.input_stages(false);
	check(!row.failure && row.ports[0].posted);
}
