#include "local_fight_fixture.h"
#include "test_switches.h"
#include "Emu/PBD/emulator/practice/pbd_practice_control_steps.h"
#include "Emu/PBD/emulator/practice/pbd_practice_menu_builder.h"
#include "Emu/PBD/emulator/replay/pbd_replay_session.h"

#include <vector>

using namespace pbd;
using namespace pbd::session_runtime;
using pbd::test::check;
using pbd::test::local_fight_fixture;
using pbd::test::test_switches;

PBD_TEST(PbdPracticeMoment, AnExplicitChoiceCanEqualTheTemporaryControllerAction)
{
	practice_route_snapshot route{practice_route_snapshot::drive::controlled, {4, 4}};
	route.action_committed(route.written[0]);
	check(route.action == route.written);
	route.driving = practice_route_snapshot::drive::none;
	route.action_committed(4);
	check(route.action == route.written);
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeMoment, TwentyReturnsPreserveMovesAirborneStateAndCamera)
{
	local_fight_fixture session;
	auto& engine = session.engine();
	auto& playback = session.playback();
	auto& practice = session.practice();
	auto call = session.make_boundary();
	// Non-resting actor state: an attack seven frames in and an airborne opponent in hitstun.
	vm::write32(0x1008f070, 17);
	vm::write32(0x1008f074, 44);
	vm::write32(0x104cce40, 30);
	vm::write32(0x10090044, 0x43960000); // height = 300
	vm::write32(0x10090104, 0x21001000); // current move
	vm::write16(0x100900d6, 7);          // move frame
	vm::write32(0x10090914, 0x43af0000); // opponent height = 350
	vm::write32(0x10090b10, 19);         // retained reaction bytes
	vm::write32(0x10749a00, 0x42700000); // camera context
	auto& route = practice.native.route;
	route = {practice_route_snapshot::drive::getup, {4, 5}, {10, 2}};
	call.replays().request_takeover_capture(30);
	check(call.replays().capture_takeover(30));
	auto& saved = playback.takeover.keyframe;
	route = {};
	check(saved.practice_route.driving == practice_route_snapshot::drive::getup);
	check(saved.practice_route.action[0] == 4 && saved.practice_route.action[1] == 5);
	check(saved.practice_route.written[0] == 10 && saved.practice_route.written[1] == 2);
	auto& live = practice;
	live.completed.pending = live.chosen.recorded = live.boundary_counter_valid = true;
	live.chosen.play_before.emplace();
	live.reactions.wakeup_control.armed = live.reactions.wakeup_suspended = true;
	live.dummy.play_pos = 17;
	live.restore_route_for_bridge(saved.practice_route);
	check(route == saved.practice_route);
	check(!live.completed.pending && !live.chosen.recorded && !live.chosen.play_before && !live.boundary_counter_valid);
	check(!live.reactions.wakeup_control.armed && !live.reactions.wakeup_suspended);
	check(live.dummy.play_pos == 17, "Playback restarts only after the bridge");
	const auto expected = saved.checkpoint.pages;
	auto live_pages = expected;
	const auto& pages = engine.checkpoint.pages.addresses();
	// The queue and camera share the last page. Only the queue keeps the worker's writes.
	check(!pages.empty() && pages.back() == 0x10749000 && expected.size() == pages.size() * 4096);
	for (u8 pass = 1; pass <= 20; ++pass)
	{
		for (const auto page : pages)
			vm::write8(page, pass);
		live_pages[live_pages.size() - 4096] = pass;
		vm::write32(0x10749948, pass);
		vm::write32(0x10090044, 0);
		vm::write32(0x10090104, 0x21003000 + pass * 4);
		vm::write16(0x100900d6, static_cast<u16>(7 + pass));
		vm::write32(0x10090914, 0);
		vm::write32(0x10090b10, pass);
		vm::write32(0x10749a00, 0);
		checkpoint_restore_result result;
		check(restore_checkpoint_memory(call.engine.restore_target(), call.ppu, saved.checkpoint, 60 + pass, []
			{
				return true;
			},
			{.readback = true, .strict_readback = true, .count_present_restore = false}, result));
		std::vector<u8> restored;
		check(read_pages(pages, restored));
		check(restored == live_pages, "Practice must restore the fight and keep the geometry queue live");
		check(saved.checkpoint.pages == expected, "Restoring mutated the remembered checkpoint");
	}
	bool restored = false;
	u32 index = 80;
	practice_control_steps steps{call, index, restored};
	for (u32 frame = 0; frame < 3; ++frame)
		practice.input_delay.next(0x0080, 3);
	practice_steps{call}.restart_after_restore(index);
	playback.takeover.ignore_pad_until_release = true;
	check(steps.release_practice_input(0x0080, false, 0));
	check(practice.dummy.mask_ui && playback.takeover.ignore_pad_until_release);
	check(practice.input_delay.next(0, 3) == 0, "An input queued before restore survived it");
	check(steps.release_practice_input(0, false, 0));
	check(!steps.release_practice_input(0x0080, false, 0), "The next fresh press could not continue the combo");
	// An unreadable or changed arena/fighter scope cannot install the old checkpoint.
	practice.restart.request_moment({1, 1, 1, 34, {2, 9}});
	check(!steps.refresh_remembered_moment());
	check(!playback.takeover.keyframe.checkpoint.valid);
	playback.takeover.capture_pending = true;
	check(!steps.refresh_remembered_moment() && playback.takeover.capture_pending,
		"An expired scope was retired twice");
	check(!restored);
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeMoment, CaptureUsesBothLiveFightersAndExpiryKeepsPlacement)
{
	local_fight_fixture session;
	auto& engine = session.engine();
	auto& playback = session.playback();
	auto& practice = session.practice();
	auto call = session.make_boundary();
	u32 index = 30;
	bool restored = false;
	practice_control_steps steps{call, index, restored};

	call.replays().request_takeover_capture(index);
	check(!steps.refresh_remembered_moment());
	check(playback.takeover.capture_pending, "A missing Practice scope cancelled a pending capture");
	practice.found.combos[0] = {true, 2, 13, 1};
	practice.found.combos[1] = {false, 3, 21, 42};
	practice.found.combo_impacts = {29, 12};
	practice.found.health_previous = {88, 34};
	practice.found.health_valid = true;
	check(call.replays().capture_takeover(index));
	practice.found.combos = {};
	practice.found.combo_impacts = {};
	practice.found.health_previous = {};
	practice.found.health_valid = false;
	practice.restore_moment_display();
	check(practice.found.combos[0].active && practice.found.combos[0].damage == 13);
	check(!practice.found.combos[1].active && practice.found.combos[1].since_hit == 42);
	check(practice.found.combo_impacts[0] == 29 && practice.found.combo_impacts[1] == 12, "a saved split is already counted");
	check(practice.found.health_valid && practice.found.health_previous[0] == 88 && practice.found.health_previous[1] == 34);

	practice.restart.placement.emplace();
	practice.restart.request_moment({});
	playback.takeover.capture_pending = true;
	engine.rows.practice_anchor.valid = true;
	engine.session.in_match = false;
	check(!steps.refresh_remembered_moment());
	check(!playback.takeover.keyframe.checkpoint.valid && !playback.takeover.capture_pending && !engine.rows.practice_anchor.valid);
	check(practice.restart.placement.has_value(),
		"Expiring the full checkpoint also erased the independent placement");
	using placement = game_lifecycle::placement;
	practice.restart.position = placement::remembered;
	practice.restart.reset_request.emplace();
	check(practice.reset_pending());
	practice.change_arena();
	check(!practice.restart.placement && !practice.reset_pending());
	check(practice.restart.position == placement::centre);
	practice.restart.position = placement::left_wall;
	practice.change_arena();
	check(practice.restart.position == placement::left_wall);
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeMoment, ReturnEndsTemporaryActionsAndKeepsTakesAndRandomProgress)
{
	local_fight_fixture session;
	auto& practice = session.practice();
	auto& p = practice;
	auto call = session.make_boundary();
	p.dummy.pending.words = {1, 2};
	p.dummy.slots[2].frames = {3};
	p.dummy.rng = 77;
	p.dummy.cycles = 6;
	p.dummy.play_pos = 9;
	p.dummy.once = p.dummy.reaction = p.dummy.hit = true;
	p.dummy.state = pbd::practice::dummy_state::playing;
	p.contact.ready = p.contact.watching = true;
	p.view.fight_live = p.found.health_valid = true;
	p.found.combos[1].active = true;
	p.chosen.recorded = true;
	p.chosen.play_before.emplace();
	p.pause.resume_native = p.pause.resume_injected = true;
	practice_steps{call}.restart_after_restore(34);
	check(!p.found.health_valid && !p.found.combos[1].active && !p.view.fight_live);
	check(!p.dummy.once && !p.dummy.reaction && !p.dummy.hit && !p.contact.ready && !p.contact.watching);
	check(p.dummy.state == pbd::practice::dummy_state::idle && p.dummy.play_pos == 0);
	check(p.dummy.pending.words.size() == 2 && p.dummy.slots[2].frames.size() == 1);
	check(p.dummy.cycles == 6 && p.dummy.rng == 77);
	check(!p.pause.resume_injected && !p.pause.resume_native && !p.chosen.play_before && !p.chosen.recorded);
	check(p.dummy.mask_ui && p.dummy.ignore_until_release);
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeMoment, L3LoadsUnlessMappedAndSelectR3StillLoads)
{
	for (const bool mapped : {false, true})
		for (const bool legacy : {false, true})
		{
			local_fight_fixture session;
			const test_switches switches{{"PBD_PRACTICE_RESET", "1"}};
			auto& playback = session.playback();
			auto& practice = session.practice();
			practice.native.pause_valid = true;
			practice.button_map = pbd::practice::controls::defaults;
			practice.button_map[8] = mapped ? 0x0040 : 0;
			practice.restart.position = game_lifecycle::placement::centre;
			bool restored = false;
			u32 index = 80;
			auto call = session.make_boundary();
			practice_control_steps steps{call, index, restored};
			steps.record_chord(legacy ? 0x0400 : 0x0200, legacy, legacy ? 0x0400 : 0, session_clock::now());
			const bool loads = legacy || !mapped;
			check((practice.view.toast == "Remember a position first") == loads);
			check(playback.takeover.ignore_pad_until_release == loads);
			check(!restored && !practice.restart.reset_request);
			check(practice.restart.position == game_lifecycle::placement::centre);
			practice_control_steps::native_menu menu{steps, false, false, true, 0, true};
			menu.restart_rows();
			const auto& help = menu.rows[2].help;
			check(help.find(mapped ? "{select}+{r3}" : "{l3}") != std::string::npos);
			check(practice.view.list_legend.items[1].keys == (mapped ? "{select}+{r3}" : "{l3}"));
		}
}
