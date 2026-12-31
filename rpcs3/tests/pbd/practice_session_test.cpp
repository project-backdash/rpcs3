#include "local_fight_fixture.h"
#include "failing_allocations.h"
#include "test_switches.h"
#include "Emu/PBD/emulator/practice/pbd_practice_reset_internal.h"
#include "Emu/PBD/emulator/practice/pbd_practice_frame_observer.h"
#include "Emu/PBD/core/practice/pbd_practice_precision.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/emulator/customs/pbd_custom_photo.h"
#include "Emu/PBD/emulator/practice/pbd_dummy_move_runtime.h"
#include "Emu/PBD/emulator/practice/pbd_practice_control_steps.h"
#include "Emu/PBD/emulator/practice/pbd_practice_menu_builder.h"
#include "Emu/emu_callbacks.h"

#include <array>
#include <chrono>
#include <functional>
#include <optional>
#include <string_view>
#include <thread>
#include <type_traits>
#include <vector>

using namespace pbd;
using namespace pbd::session_runtime;
using pbd::test::check;
using pbd::test::local_fight_fixture;
using pbd::test::supported_game_identity;

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, PauseClaimsFollowCurrentMatchAndOutstandingResume)
{
	local_fight_fixture session;
	auto& state = session.practice();
	static_assert(std::is_same_v<decltype(state.presentation()), const pbd::practice::snapshot&>);
	state.view.fight_live = true;
	check(state.presentation().fight_live && !state.menu_claimed());
	state.menu.open = true;
	check(state.menu_claimed());
	state.menu.open = false;
	state.view.fight_live = false;
	auto& engine = session.engine();
	auto& practice = session.practice();
	const auto scene = [&]
	{
		return practice.pause_scene(engine.session.in_match);
	};
	using namespace pbd::practice::controls;
	practice.native.screen = screen_none;
	practice.native.pause_valid = true;
	practice.native.paused = false;
	practice.native.flag = true;
	check(scene().fight && claims_paint(scene(), false) && !claims_input(scene()));
	practice.native.paused = true;
	practice.native.menu_word = true;
	check(pause_unowned(scene()) && claims_input(scene()));
	practice.dummy.state = pbd::practice::dummy_state::confirm;
	check(scene().menu && !pause_unowned(scene()));
	practice.dummy.state = pbd::practice::dummy_state::idle;
	practice.native.pause_valid = false;
	check(!scene().fight && !claims_input(scene()));
	practice.pause.resume_watch.sent(13);
	check(scene().resuming && claims_input(scene()) && practice.resume_settling());
	practice.native.paused = false;
	check(scene().resuming && !practice.resume_settling());
	practice.pause.resume_watch.clear();
	practice.native.pause_valid = true;
	engine.session.in_match = false;
	check(!scene().fight && !scene().resuming);
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, MoveEntryGuardsExpireIndependentlyOfMoveSelection)
{
	local_fight_fixture session;
	auto& first = session.practice();
	auto& owner_guard = first.native.guards;
	owner_guard.bind_callbacks();
	owner_guard.get().movement = true;
	owner_guard.get().recording.active = true;
	owner_guard.get().getup.clear = true;
	check(owner_guard.receiver().get() == &owner_guard.get());
	first.move_bank.bind_callbacks();
	{
		const auto next = std::make_unique<practice_state>();
		next->native.guards.bind_callbacks();
		const auto current = owner_guard.receiver();
		check(current && !current->movement && !current->recording.active && !current->getup.clear);
		check(first.move_bank.receiver().get() == &first.move_bank.get());
	}
	check(!owner_guard.receiver());
	check(owner_guard.get().movement && owner_guard.get().recording.active && owner_guard.get().getup.clear);
}

PBD_TEST(PbdPracticeSession, FrameHooksObserveOnlyTheCurrentLiveMoveBank)
{
	local_fight_fixture session;
	auto& first = session.practice();
	auto& initial = first.move_bank.get();
	initial.live = initial.react_allowed = true;
	check(initial.play.arm({0x2000}, 1));
	initial.play.recovery(10, 0, 0);
	initial.play.boundary(10, false, true);
	first.move_bank.get().epoch = 71;
	first.move_bank.bind_callbacks();
	check(first.move_bank.receiver().get() == &first.move_bank.get());
	{
		const auto next = std::make_unique<practice_state>();
		check(next->move_bank.get().epoch == 0);
		next->move_bank.bind_callbacks();
		check(first.move_bank.receiver().get() == &next->move_bank.get());
		auto& other = next->move_bank.get();
		other.epoch = 8;
		check(other.play.arm({0x8000}, 1));
		// A tick reads its own state. A frame callback borrows only the live binding.
		check(pbd::practice::dummy_move::input(initial, 1, true, false) == 0x2000);
		check(!pbd::practice::dummy_move::input(other, 1, true, false));
		pbd::practice::native::frame_reset();
		check(initial.play.active() && !other.play.active());
		check(first.move_bank.get().epoch == 71);
	}
	check(!first.move_bank.receiver());
	pbd::practice::native::frame_reset();
	check(initial.play.active());
	first.move_bank.bind_callbacks();
	check(first.move_bank.receiver()->epoch == 71);
	pbd::practice::native::frame_reset();
	check(!initial.play.active());
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, OpeningInputBelongsToItsOwnSession)
{
	local_fight_fixture session;
	auto& first = session.practice();
	first.dummy.enabled = first.native.pause_valid = true;
	first.opening.input_held = true;
	check(first.opening.holds_port(0) && first.opening.holds_port(1));
	const auto other = std::make_unique<practice_state>();
	other->dummy.enabled = other->native.pause_valid = true;
	check(!other->opening.holds_port(0) && !other->opening.holds_port(1));
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, FrameReportsCompareBothRevisionsWithinOneSession)
{
	local_fight_fixture session;
	auto& first = session.practice();
	check(!first.found.changed(0, 0, 0));
	check(first.found.changed(0, 7, 2));
	check(!first.found.changed(0, 7, 2));
	check(first.found.changed(1, 7, 2));
	const auto next = std::make_unique<practice_state>();
	check(next->found.changed(0, 7, 2));
	check(next->found.changed(0, 7, 3));
	check(!first.found.changed(0, 7, 2));
	check(first.found.changed(0, 8, 2));
	check(!first.found.changed(1, 7, 2));
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, CompletedWordsKeepTheirOwnSidesUntilTheNextObservation)
{
	local_fight_fixture session;
	using pbd::practice::movement::screen_side;
	auto& practice = session.practice();
	practice.native.pause_valid = true;
	practice.sides.input = fighter_side::input_sides{{true, false}};
	std::array<u16, 2> words{0x8000, 0x2000};
	practice.completed_input(57, true, words);
	words = {};
	practice.sides.input.reset();
	check(practice.completed.pending && practice.completed.index == 57);
	check(practice.completed.words[0] == 0x8000 && practice.completed.words[1] == 0x2000);
	check(practice.completed.sides[0] == screen_side::right && practice.completed.sides[1] == screen_side::left);
	practice.native.pause_valid = false;
	practice.completed_input(58, true, words);
	check(!practice.completed.pending && practice.completed.index == 58 && practice.completed.words == words);
	check(!practice.completed.sides[0] && !practice.completed.sides[1]);
	practice.native.pause_valid = true;
	practice.completed_input(59, false, words);
	check(!practice.completed.pending);
	practice.found.health_valid = practice.view.fight_live = practice.found.combos[0].active = true;
	practice.complete_restore_bridge();
	check(!practice.found.health_valid && !practice.view.fight_live && practice.found.combos[0].active);
}

PBD_TEST(PbdPracticeSession, OpeningConsumesOnceAndPublishesOnlyAfterSuccessfulWrite)
{
	local_fight_fixture session;
	auto& practice = session.practice();
	constexpr session_clock::time_point now{std::chrono::seconds(1)};
	auto& entry = practice.opening;
	const auto root = session.directory.path / "opening";
	check(std::filesystem::create_directory(root));
	entry.root = root;
	const auto command = root / "practice-start.json";
	const auto consumed = root / "practice-start-consumed.json";
	const auto result = root / "practice-start-result.json";
	const auto temporary = root / "practice-start-result.json.tmp";
	const std::string request = R"({"schema":"pbd-practice-start-1","id":"one","characterId":"jin_kazama","characterRow":26,"costume":0,"stage":23})";

	entry.inspect(now);
	check(practice_store::commit_text(command, request));
	entry.inspect(now);
	check(!entry.wanted && entry.refusal.empty() && std::filesystem::exists(command));
	entry = {};
	entry.root = root;
	// The request cannot be moved aside for a moment.
	check(std::filesystem::create_directory(consumed));
	entry.inspect(now - std::chrono::milliseconds(100));
	check(!entry.wanted && entry.refusal.empty() && std::filesystem::exists(command));
	check(std::filesystem::remove(consumed));
	entry.inspect(now);
	check(entry.wanted && entry.wanted->id == "one" && entry.deadline == now + std::chrono::seconds(65));
	check(!std::filesystem::exists(command) && json::read_text(consumed).value == request);
	entry.result_mode = 10;
	entry.publish_result(now);
	check(!entry.published && !std::filesystem::exists(result));
	check(std::filesystem::create_directory(temporary));
	entry.loaded.wanted = {{26, 35}, 23};
	entry.loaded.advancing = 3;
	entry.ready = true;
	entry.publish_result(now);
	check(!entry.published && !std::filesystem::exists(result));
	check(std::filesystem::remove(temporary));
	entry.publish_result(now + std::chrono::milliseconds(249));
	check(!entry.published && !std::filesystem::exists(result));
	entry.publish_result(now + std::chrono::milliseconds(250));
	const std::string expected =
		R"({"schema":"pbd-practice-start-result-1","id":"one","state":"ready","characterRow":26,"costume":0,"playerRow":26,"dummyRow":35,"stage":23,"mode":10,"advancingFrames":3,"reason":""})"
		"\n";
	check(entry.published && json::read_text(result).value == expected);
	entry.result_mode = 4;
	entry.publish_result(now + std::chrono::seconds(1));
	check(json::read_text(result).value == expected);
	check(std::filesystem::remove(result) && std::filesystem::remove(consumed));

	entry = {};
	entry.root = root;
	check(std::filesystem::create_directory(consumed));
	check(practice_store::commit_text(command, request));
	entry.inspect(now);
	check(!entry.wanted);
	entry.inspect(now + std::chrono::seconds(1));
	check(entry.wanted && entry.refusal.empty(), "a request that cannot be moved aside still starts");
	entry = {};
	entry.root = root;
	check(practice_store::commit_text(command, "{}"));
	entry.inspect(now);
	check(entry.refusal == "invalid_practice_start" && entry.failed_at == now);
	check(std::filesystem::remove(command) && std::filesystem::remove(consumed) && std::filesystem::remove(root));
}

namespace
{
	auto& ready_opening(local_fight_fixture& session)
	{
		auto& overlay = session.engine().game_overlay;
		overlay.enabled = true;
		overlay.dir = session.directory.path;
		auto& entry = session.practice().opening;
		entry.root = overlay.dir;
		entry.generation = static_cast<u64>(Emu.GetEmulationIdentifier());
		entry.wanted.emplace();
		entry.inspected = entry.prepared = entry.input_held = entry.ready = true;
		entry.result_mode = supported_game::practice_mode;
		return entry;
	}
} // namespace

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, AReadyFightReleasesBothPadsEvenWhenItsReplyCannotBeWritten)
{
	local_fight_fixture session;
	auto& entry = ready_opening(session);
	const auto temporary = entry.root / "practice-start-result.json.tmp";
	check(std::filesystem::create_directory(temporary));
	bool restored = false;
	auto call = session.make_boundary();
	practice_control_steps steps{call, 31, restored};
	check(!steps.opening_request());
	check(entry.released && !entry.published && !entry.holds_port(0) && !entry.holds_port(1));
	check(session.practice().dummy.ignore_until_release);
	check(std::filesystem::remove(temporary));
	entry.next_publish = {};
	session.practice().dummy.ignore_until_release = false;
	check(!steps.opening_request() && entry.published);
	check(!session.practice().dummy.ignore_until_release && entry.refusal.empty());
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, AReleasedFightRetriesItsReplyOnTheStoreWriter)
{
	std::thread::id writer;
	std::string reply;
	local_fight_fixture session;
	auto& entry = ready_opening(session);
	auto& store = session.practice().store;
	store = std::make_unique<practice_store::memory>([&](const auto&, const auto& text)
		{
			writer = std::this_thread::get_id();
			reply = text;
			return true;
		});
	const auto temporary = entry.root / "practice-start-result.json.tmp";
	check(std::filesystem::create_directory(temporary));
	bool restored = false;
	auto call = session.make_boundary();
	practice_control_steps steps{call, 31, restored};
	check(!steps.opening_request() && entry.released && !entry.published);
	check(std::filesystem::remove(temporary));
	entry.next_publish = {};
	check(!steps.opening_request());
	store->files.wait_idle();
	check(writer != std::thread::id{} && writer != std::this_thread::get_id());
	check(reply.find(R"("state":"ready")") != std::string::npos);
	check(!steps.opening_request() && entry.published && !entry.input_held);
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, APortraitRetriesAfterAnotherPictureReleasesTheRenderer)
{
	local_fight_fixture session;
	auto& entry = ready_opening(session);
	entry.wanted->portrait = entry.looks_written = entry.published = true;
	entry.portrait_frames = 29;
	bool restored = false;
	auto call = session.make_boundary();
	practice_control_steps steps{call, 30, restored};
	auto& channel = custom_photo::pending;
	const auto previous = practice::load();
	const bool claimed = practice::input_claim().load();
	const auto other = channel.request(entry.generation, 0);
	check(other);
	const auto held = steps.opening_request();
	channel.cancel(other);
	check(held == replay_control_result::go && !entry.portrait_ticket);
	const auto retry = steps.opening_request();
	channel.cancel(entry.portrait_ticket);
	practice::input_claim().store(claimed);
	practice::publish(previous);
	check(retry == replay_control_result::go && entry.portrait_ticket);
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, BoundariesBorrowOnlyTheLiveStoreAndCloseDrainsWrites)
{
	local_fight_fixture session;
	auto& practice = session.practice();
	auto call = session.make_boundary();
	check(!practice_steps{call}.practice_memory);
	auto& store = practice.store;
	store = std::make_unique<practice_store::memory>([](const std::filesystem::path& path, const std::string& text)
		{
			return path == "current" && text == "last";
		});
	auto* borrowed = practice_steps{call}.practice_memory;
	check(borrowed && borrowed == store.get());
	auto done = borrowed->files.submit("current", []
		{
			return std::string("last");
		});
	store.reset();
	check(done.wait_for(std::chrono::seconds(0)) == std::future_status::ready && done.get());
	check(!practice_steps{call}.practice_memory);
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, InternalMoveTimingKeepsMovementToast)
{
	local_fight_fixture session;
	const supported_game_identity identity;
	session.owner->cia = supported_game::boundary_pc;
	session.owner->gpr[2] = supported_game::toc;
	session.owner->state.store({});
	check(pbd::practice::native::boundary_readable(*session.owner));
	auto& practice = session.practice();
	frame_watch watch{practice.found, practice.completed, practice.chosen, practice.dummy, practice.view, *session.owner, 1};
	namespace movement = pbd::practice::movement;
	practice.completed.sides[0] = movement::screen_side::left;
	practice.view.displays.movement_streaks = true;
	for (const u16 word : {movement::back, u16{0}, movement::back, u16{movement::down | movement::back}, movement::back})
	{
		practice.completed.words[0] = word;
		watch.movement_streak();
	}
	check(practice.view.toast == "BACKDASH CANCEL - PERFECT");
	const auto until = practice.view.notice_until;
	constexpr u32 actor = 0x10090040, bank = 0x10080000, allocation = 0x10081000, name = 0x10082000;
	vm::write32(actor + 0x50, bank);
	vm::write32(bank + 0x1e0, allocation);
	vm::write32(bank + 0x1e4, 1);
	vm::write16(actor + 0x42, 0x24);
	for (const u16 word : {movement::forward, u16{0}, movement::down})
	{
		practice.completed.words[0] = word;
		watch.input_history();
	}
	vm::write32(actor + 0xc4, allocation);
	vm::write16(actor + 0x96, 1);
	vm::write32(allocation, name);
	constexpr char internal_name[] = "test_move";
	check(vm::try_access(name, const_cast<char*>(internal_name), sizeof(internal_name), true));
	vm::write16(allocation + 0x24, 30);
	vm::write16(allocation + 0x44, 11);
	vm::write16(allocation + 0x46, 12);
	practice.completed.words[0] = movement::down | movement::forward | pbd::practice::precision::two;
	watch.input_history();
	check(practice.view.toast == "BACKDASH CANCEL - PERFECT", "Move timing replaced the movement streak toast");
	check(practice.view.notice_until == until, "Move timing changed the movement streak duration");
}

namespace
{
	// The words of the game with which Practice's steps read its mode, its options and both fighters.
	void enter_practice_memory()
	{
		check(vm::map(0x10050000, 0x10000, vm::block_size_64k) && vm::falloc(0x10050000, 0x10000));
		check(vm::map(0x460000, 0x10000, vm::block_size_64k) && vm::falloc(0x460000, 0x10000));
		vm::write32(pbd::supported_game::game_mode_address, 10);
		vm::write32(game_address::mode_object_pointer, pbd::replay_memory::left_wins);
		vm::write32(game_address::input_blocked_toc_slot, game_address::input_blocked);
		vm::write32(game_address::actor_pointers_toc_slot, game_address::actor_pointers[0]);
		for (u32 side = 0; side < 2; ++side)
		{
			vm::write32(game_address::actor_pointers[side], game_address::actor(side));
			vm::write32(game_address::actor(side) + actor_field::opponent, game_address::actor(1 - side));
			vm::write16(game_address::actor(side) + actor_field::port, static_cast<u16>(side));
		}
	}
} // namespace

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, TheFirstFrameAfterTheOpeningDeadlineCanStillProveTheFight)
{
	local_fight_fixture session;
	const supported_game_identity identity;
	enter_practice_memory();
	auto& entry = ready_opening(session);
	entry.ready = false;
	entry.load_requested = entry.published = true;
	entry.deadline = {};
	entry.loaded.wanted = {{26, 25}, 23};
	vm::write32(supported_game::scene_address, supported_game::scene::round_play);
	vm::write32(supported_game::subscene_address, supported_game::scene::nothing_pending);
	vm::write32(game_address::pending_phase, 17);
	vm::write32(supported_game::stage_address, entry.loaded.wanted.stage);
	constexpr u32 bank = 0x10050000, move = bank + 0x1000;
	vm::write32(bank + moveset_field::moves, move);
	vm::write32(bank + moveset_field::move_count, 1);
	for (u32 side = 0; side < 2; ++side)
	{
		const auto row = entry.loaded.wanted.rows[side];
		vm::write32(game_address::selected_rows[side], row);
		vm::write16(game_address::actor(side) + actor_field::row, static_cast<u16>(row));
		vm::write32(game_address::actor(side) + actor_field::moveset, bank);
		vm::write32(game_address::actor(side) + actor_field::move, move);
	}
	const auto overlay = game_overlay::load();
	const auto previous = practice::load();
	const bool claimed = practice::input_claim().load();
	bool restored = false;
	auto call = session.make_boundary();
	for (u32 frame = 0; frame <= 3; ++frame)
	{
		vm::write32(game_address::battle_counter, frame);
		practice_control_steps{call, frame, restored}.opening_request();
	}
	game_overlay::publish(overlay);
	practice::input_claim().store(claimed);
	practice::publish(previous);
	check(entry.refusal.empty() && entry.ready && entry.released && entry.loaded.advancing == 3);
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, BothRestartLegendsNameTheCentreShortcut)
{
	local_fight_fixture session;
	auto& practice = session.practice();
	auto call = session.make_boundary();
	bool restored = false;
	u32 index = 1;
	practice_control_steps steps{call, index, restored};
	practice.view.displays.training_overlay = practice.view.displays.control_hints = true;
	steps.publish_control_hints(true, false, false);
	practice.menu.page = pbd::practice::categories::restart_settings;
	practice_control_steps::native_menu menu{steps, false, false, false, 0, false};
	menu.restart_rows();
	for (const auto* bar : {&practice.view.prompts, &practice.view.list_legend})
	{
		bool found = false;
		for (const auto& item : bar->shown())
			if (item.keys == "{select}+{cross}")
			{
				check(item.label == "Centre Restart");
				found = true;
			}
		check(found);
	}
}

// Every value row of the settings pages: choosing an option puts it in effect, and a new session, Restore Defaults and a
// store with nothing in it all mean the option the list marks as the default.
PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, EverySettingTakesEffectIsSavedAndReturnsToItsMarkedDefault)
{
	local_fight_fixture session;
	using namespace pbd::practice;
	const supported_game_identity identity;
	enter_practice_memory();
	constexpr u32 kazuya = 0x22, character = 7;
	vm::write32(game_address::selected_rows[1], kazuya);
	const auto write_game_option = [](u32 option, u32 value)
	{
		vm::write32(replay_memory::left_wins + game_address::practice_option::committed[option], value);
	};
	// The game starts with Attack Data on Type 1, stored as 1, and every other option off.
	write_game_option(3, 1);

	auto& practice = session.practice();
	practice.store = std::make_unique<practice_store::memory>([](const std::filesystem::path&, const std::string&)
		{
			return true;
		});
	auto& store = *practice.store;
	auto call = session.make_boundary();
	bool restored = false;
	u32 index = 1;
	practice_control_steps steps{call, index, restored};
	practice.native.pause_valid = practice.dummy.enabled = true;
	practice.dummy.state = dummy_state::idle;
	const auto game_defaults = steps.game_values();
	check(game_defaults, "the fixture's game options cannot be read");
	practice.menu.game_defaults = game_defaults;
	store.dummy = character;
	store.applied_match = session.engine().session.matches;
	steps.settings().memory_apply({}, practice_store::empty_recordings(character));

	struct settings_page
	{
		u32 category;
		training_mode mode;
	};
	constexpr std::array<settings_page, 4> pages{{{categories::practice_settings, training_mode::offense},
		{categories::practice_settings, training_mode::defense}, {categories::restart_settings, training_mode::offense},
		{categories::display_settings, training_mode::offense}}};
	const auto show = [&](const settings_page& page)
	{
		practice.menu.page = page.category;
		practice.training_mode = page.mode;
	};
	// The Training Mode row follows the page in view, and the recording sets are files, not settings.
	const auto setting_row = [&](u32 row)
	{
		const auto defense = steps.cursor().defense_row(row);
		return !(practice.menu.page == categories::practice_settings && row == practice_rows::mode) &&
		       defense != dummy_rows::save_recordings && defense != dummy_rows::load_recordings;
	};
	const auto game_option = [&](u32 row) -> std::optional<u32>
	{
		if (practice.menu.page != categories::practice_settings)
			return std::nullopt;
		return game_option_row(practice.training_mode, row);
	};
	const auto default_of = [](const choice_list& list)
	{
		std::optional<u32> found;
		for (u32 option = 0; option < list.options.size(); ++option)
			if (list.options[option].is_default)
			{
				check(!found, "a row marks two options as its default");
				found = option;
			}
		return found;
	};
	const auto check_defaults = [&](std::string_view when)
	{
		for (const auto& page : pages)
		{
			show(page);
			for (u32 row = 0; row < steps.cursor().row_count(); ++row)
			{
				const auto list = steps.row_choices(row);
				// An action row lists nothing.
				if (list.options.empty() || !setting_row(row))
					continue;
				const auto expected = default_of(list);
				check(expected || game_option(row), "only the game's own options are without a marked default");
				check(!expected || list.current == *expected, when);
			}
		}
		check(steps.game_values() == game_defaults, when);
	};
	check_defaults("a new session is not on its defaults");

	for (const auto& page : pages)
	{
		show(page);
		for (u32 row = 0; row < steps.cursor().row_count(); ++row)
		{
			const bool slot = steps.cursor().defense_row(row).value_or(slot_count) < slot_count;
			if (!setting_row(row) || slot)
				continue;
			const auto options = steps.row_choices(row).options;
			for (u32 option = 0; option < options.size(); ++option)
			{
				// With no stage loaded no place to restart at is available, so those are chosen all the same.
				if (!options[option].enabled && page.category != categories::restart_settings)
					continue;
				steps.choose_row(row, option);
				if (const auto game = game_option(row))
				{
					const auto& request = practice.native.request;
					check(request && request->kind == native::operation::option_commit && static_cast<u32>(request->choice) == *game);
					write_game_option(*game, request->value);
					practice.reactions.option_accepted(*request);
				}
				check(steps.row_choices(row).current == option, "the chosen option is not in effect");
			}
		}
	}

	// The row after a wavedash's speed belongs to a dash loop while one is chosen.
	show(pages[1]);
	constexpr u32 movement_row = practice_rows::first + dummy_rows::movement, end_row = practice_rows::first + dummy_rows::movement_end;
	steps.choose_row(movement_row, static_cast<u32>(movement::preset::forward_dash));
	check(steps.row_choices(end_row).options.size() == movement::dash_end_count);
	steps.choose_row(end_row, static_cast<u32>(movement::dash_end::stop_first));
	check(steps.row_choices(end_row).current == static_cast<u32>(movement::dash_end::stop_first));

	// A recorded action can be the reaction, chosen from the list its option opens; clearing its slot turns the slot off.
	constexpr u32 recorded = 2, slot_row = practice_rows::first + recorded;
	practice.dummy.slots[recorded].frames = {movement::forward};
	show(pages[0]);
	practice.menu.row = practice_rows::after_contact;
	practice.menu.dropdown_open = practice.menu.dropdown_sub = true;
	const auto recordings = steps.row_choices(practice_rows::after_contact);
	check(recordings.options.size() == slot_count && recordings.options[recorded].enabled && !recordings.options[recorded + 1].enabled);
	steps.choose_row(practice_rows::after_contact, recorded);
	practice.menu.dropdown_open = false;
	check(steps.row_choices(practice_rows::after_contact).current == reaction_recording_option);
	check(steps.settings().memory_rows().offense.reaction == contact_reaction{after_contact::action, recorded, movement::reaction_input::low_block});
	show(pages[1]);
	check(steps.row_choices(slot_row).current == 0, "a recorded slot does not show its recording");
	steps.choose_row(slot_row, 2);
	check(practice.dummy.slots[recorded].frames.empty() && steps.row_choices(slot_row).current == 2);

	// The store keeps what was chosen, and the same settings come back from it.
	steps.store().save();
	const auto chosen = store.saved;
	const auto read_back = practice_store::parse_profile(practice_store::serialize(chosen, "now")).value;
	check(read_back && *read_back == chosen, "the profile reads back differently");
	check(chosen.displays == display_settings{false, false, false, false, false, false, false});
	check(chosen.restart == practice_store::restart_position::random && chosen.dummy_back && chosen.switch_positions);
	check(chosen.input_delay == max_input_delay && chosen.counter_hit_random);
	const auto chosen_rows = chosen.dummies.at(character);
	const auto chosen_slots = store.library.at(character);
	check(chosen_slots.interval == practice_store::shuffle_interval && !chosen_slots.slots[0].trim);
	steps.settings().memory_apply({}, practice_store::empty_recordings(character));
	check(steps.settings().memory_rows() == practice_store::dummy_rows{});
	steps.settings().memory_apply(chosen_rows, chosen_slots);
	check(steps.settings().memory_rows() == chosen_rows && steps.settings().memory_slots(character) == chosen_slots);

	for (const auto& page : pages)
	{
		show(page);
		practice.native.request.reset();
		steps.restore_defaults();
		if (!practice.native.request)
			continue;
		check(practice.native.request->kind == native::operation::option_restore);
		const auto values = unpack_game_options(practice.native.request->value);
		for (u32 option = 0; option < values.size(); ++option)
			write_game_option(option, values[option]);
		practice.reactions.options_restored();
	}
	check_defaults("Restore Defaults left a row on another option");

	practice_store::profile fresh;
	fresh.mode = practice.training_mode;
	fresh.options = game_defaults;
	fresh.dummies[character] = {};
	steps.store().save();
	check(store.saved == fresh, "Restore Defaults saves something other than the store's own defaults");
	check(store.library.at(character) == practice_store::empty_recordings(character));
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, CountingDummyContactsNeedsNoSettingsFolder)
{
	local_fight_fixture session;
	const supported_game_identity identity;
	enter_practice_memory();
	session.owner->cia = supported_game::boundary_pc;
	session.owner->gpr[2] = supported_game::toc;
	session.owner->state.store({});
	constexpr u32 bank = 0x10050000;
	vm::write32(game_address::actor(1) + actor_field::moveset, bank);
	practice::dummy_move::runtime current;
	current.identity = {bank};
	current.generation = static_cast<u64>(Emu.GetEmulationIdentifier());
	current.catalog.emplace();
	practice::dummy_move::boundary(current, *session.owner, {}, {.live = true, .react_allowed = true}, nullptr, {});
	practice::dummy_move::applied_contact(current, 1, 1, true);
	practice::dummy_move::applied_contact(current, 2, 1, false);
	check(current.live && current.contacts.blocks == 1 && current.contacts.hits == 1);

	// A chosen move learns its first free frame from the reaction's move data as from the game's own reading.
	check(current.play.arm({0x8000}, 1));
	practice::dummy_move::recovery(current, 2, 1, 0, 42);
	check(current.play.earliest == 44u);
	// Once the game has taken it, a long recording plays on past the wait for a reaction to start.
	check(current.play.arm(std::vector<u16>(1800, 0x4000), 1));
	current.play.started = true;
	for (const bool taken : {true, false})
	{
		current.play.accepted = taken;
		current.prior_counter = 899;
		practice::dummy_move::boundary(current, *session.owner, {}, {.live = true, .react_allowed = true, .counter = 900}, nullptr, {});
		check(current.play.active() == taken);
	}
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, ChangingTrimRestartsThePlayingSlotOnlyOnce)
{
	local_fight_fixture session;
	auto& state = session.practice();
	auto call = session.make_boundary();
	bool restored = false;
	practice_control_steps steps{call, 31, restored};
	state.training_mode = practice::training_mode::defense;
	state.menu.page = practice::categories::practice_settings;
	auto& dummy = state.dummy;
	dummy.enabled = dummy.have_play_slot = true;
	dummy.state = dummy_state::playing;
	dummy.play_slot = 0;
	dummy.slots[0].trim_neutral = false;
	const auto row = practice::practice_rows::first + practice::dummy_rows::trim;
	dummy.play_pos = 30;
	steps.choose_row(row, 0);
	check(dummy.slots[0].trim_neutral && !dummy.play_pos);
	dummy.play_pos = 5;
	steps.choose_row(row, 0);
	check(dummy.play_pos == 5);
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, ResumeSurvivesAnUnreadPauseWithoutLeavingPractice)
{
	local_fight_fixture session;
	auto& practice = session.practice();
	auto call = session.make_boundary();
	bool restored = false;
	practice_control_steps steps{call, 31, restored};
	practice.menu.open = practice.menu.rail_focus = true;
	practice.native.pause_valid = false;
	u16 pressed = pad_bits::start;
	for (unsigned i = 0; i < 12; ++i)
	{
		check(steps.read_without_pause(pressed) && call.engine.session.pending_end == collecting);
		pressed = 0;
	}
	practice.native.pause_valid = practice.native.paused = true;
	check(!steps.read_without_pause(pressed) && pressed == pad_bits::start);
	check(steps.menu_navigation(pressed, false));
	check(practice.pause.resume_native && !practice.menu.open && call.engine.session.pending_end == collecting);
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, ReturnToGameWaitsForTheOpenMenusPause)
{
	local_fight_fixture session;
	auto& practice = session.practice();
	auto call = session.make_boundary();
	bool restored = false;
	practice_control_steps steps{call, 31, restored};
	practice.menu.open = practice.menu.by_escape = true;
	practice.native.pause_valid = false;
	settings_menu::request_practice_resume();
	steps.read_requests(0, false, false);
	practice.native.pause_valid = practice.native.paused = true;
	practice.dummy.ignore_until_release = true;
	steps.read_requests(0, false, false);
	check(steps.release_practice_input(0, false, 0));
	steps.read_requests(0, false, false);
	check(!steps.release_practice_input(0, false, 0));
	check(steps.menu_navigation(0, false) && !settings_menu::take_practice_resume());
	check(!practice.menu.open && practice.pause.resume_native && call.engine.session.pending_end == collecting);
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, ARefusedCounterHitChangeKeepsTheAcceptedChoice)
{
	local_fight_fixture session;
	const supported_game_identity identity;
	enter_practice_memory();
	auto& state = session.practice();
	state.menu.open = state.native.pause_valid = true;
	state.menu.page = practice::categories::practice_settings;
	state.training_mode = practice::training_mode::offense;
	session.owner->cia = 0;
	auto call = session.make_boundary();
	bool restored = false, called = false;
	const auto row = practice::practice_rows::first + static_cast<u32>(practice::native::option::counter);
	for (const bool random : {true, false})
	{
		state.reactions.counter_hit.choose(random);
		practice_control_steps first{call, 31, restored};
		first.choose_row(row, random ? 0u : 2u);
		check(state.native.request);
		practice_control_steps last{call, 32 + practice_store::restore_limit, restored};
		check(!last.native_calls(called) && !called && !state.native.request);
		check(state.reactions.counter_hit.random == random);
	}
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, ARefusedRestoreKeepsRandomCounterHit)
{
	local_fight_fixture session;
	const supported_game_identity identity;
	enter_practice_memory();
	auto& state = session.practice();
	state.menu.open = state.native.pause_valid = true;
	state.menu.page = practice::categories::practice_settings;
	state.menu.game_defaults.emplace();
	state.training_mode = practice::training_mode::offense;
	state.reactions.counter_hit.choose(true);
	session.owner->cia = 0;
	auto call = session.make_boundary();
	bool restored = false, called = false;
	practice_control_steps first{call, 31, restored};
	first.restore_defaults();
	check(state.native.request && state.reactions.counter_hit.random);
	practice_control_steps last{call, 32 + practice_store::restore_limit, restored};
	check(!last.native_calls(called) && !called && !state.native.request);
	check(state.reactions.counter_hit.random, "the game kept its last draw, so the draws go on");
}

namespace
{
	// Capture the close request without running the game's main loop.
	struct practice_close
	{
		decltype(g_emu_callbacks.call_from_main_thread) saved = g_emu_callbacks.call_from_main_thread;
		u32 asked = 0;
		practice_close()
		{
			g_emu_callbacks.call_from_main_thread = [this](std::function<void()>, atomic_t<u32>*)
			{
				++asked;
			};
		}
		~practice_close()
		{
			g_emu_callbacks.call_from_main_thread = saved;
		}
	};
} // namespace

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, AFailedStageLoadReportsItsReasonAndStillClosesIfTheWriteFails)
{
	for (const bool writable : {true, false})
	{
		local_fight_fixture session;
		practice_close main_loop;
		auto call = session.make_boundary();
		auto& channel = call.engine.game_overlay;
		channel.enabled = true;
		channel.dir = session.directory.path;
		const auto file = channel.dir / "practice-ended.json";
		if (!writable)
			std::filesystem::create_directory(file);
		bool restored = false;
		practice_control_steps steps{call, 1900, restored};
		session.practice().native.load.begin(static_cast<u64>(Emu.GetEmulationIdentifier()), 1, 17, {0, 1});
		check(steps.observe_stage_load() == replay_control_result::stopped && main_loop.asked == 1);
		if (writable)
			check(json::read_text(file).value == "{\"schema\":\"pbd-practice-ended-1\",\"reason\":\"stage_load_failed\"}\n");
		else
			check(std::filesystem::is_directory(file));
	}
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, AnAnswerGivenDuringAnUnreadPauseStaysWithItsQuestion)
{
	practice_close main_loop;
	for (const u32 choice : {practice::answer_no, practice::answer_yes})
	{
		local_fight_fixture session;
		auto& practice = session.practice();
		auto call = session.make_boundary();
		bool restored = false;
		practice_control_steps steps{call, 31, restored};
		practice.menu.open = true;
		call.engine.game_overlay.enabled = true;
		call.engine.game_overlay.dir = session.directory.path;
		practice.menu.page = practice::categories::exit_practice;
		practice.menu.confirm = practice::confirm_kind::exit_practice;
		practice.menu.confirm_choice = choice;
		practice.native.pause_valid = false;
		u16 pressed = pad_bits::cross;
		for (unsigned i = 0; i < 12; ++i)
		{
			steps.read_without_pause(pressed);
			pressed = 0;
		}
		check(practice.menu.confirm == practice::confirm_kind::none);
		check((call.engine.session.pending_end == collecting) == (choice == practice::answer_no));
		check(main_loop.asked == (choice == practice::answer_yes ? 1u : 0u));
		check(!std::filesystem::exists(session.directory.path / "practice-ended.json"));
	}
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, SettingsPausesOnceTheGamesPauseCanBeRead)
{
	local_fight_fixture session;
	auto& practice = session.practice();
	auto call = session.make_boundary();
	bool restored = false;
	practice_control_steps steps{call, 31, restored};
	settings_menu::showing().store(true);
	for (const bool restarting : {false, true})
	{
		settings_menu::request_practice_pause();
		practice.native.pause_valid = restarting;
		if (restarting)
			practice.restart.reset_request.emplace();
		check(!steps.read_requests(0, false, false).settings_opened);
		practice.native.pause_valid = true;
		practice.restart.reset_request.reset();
		check(steps.read_requests(0, false, false).settings_opened);
		check(!steps.read_requests(0, false, false).settings_opened, "one opening pauses once");
	}
	settings_menu::request_practice_pause();
	practice.native.pause_valid = false;
	steps.read_requests(0, false, false);
	settings_menu::showing().store(false);
	steps.read_requests(0, false, false);
	practice.native.pause_valid = true;
	settings_menu::showing().store(true);
	check(!steps.read_requests(0, false, false).settings_opened, "a closed Settings leaves no pause behind");
	settings_menu::showing().store(false);
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, AnUnavailableMenuCallCannotHoldResumeForever)
{
	local_fight_fixture session;
	const supported_game_identity identity;
	enter_practice_memory();
	vm::write32(game_address::game_paused, 1);
	session.owner->cia = 0;
	auto& practice = session.practice();
	practice.pause.resume_native = true;
	auto call = session.make_boundary();
	bool restored = false, called = false;
	practice_control_steps first{call, 31, restored};
	first.calls().queue_sound(pbd::practice::native::sound::cursor);
	first.calls().queue_native(pbd::practice::native::operation::command_list);
	check(!first.native_calls(called) && !called);
	check(!practice.press_start(31) && practice.native.request && !practice.sounds.empty());
	const u32 later = 32 + practice_store::restore_limit;
	practice_control_steps last{call, later, restored};
	check(!last.native_calls(called) && !called);
	check(!practice.native.request && practice.sounds.empty());
	check(practice.press_start(later) && !practice.press_start(later + 1));
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, ANewFightRetriesAnUnreadableDummyAndOptionsBeforeAutosave)
{
	local_fight_fixture session;
	const supported_game_identity identity;
	enter_practice_memory();
	auto& practice = session.practice();
	practice.store = std::make_unique<practice_store::memory>([](const auto&, const auto&)
		{
			return true;
		});
	auto& store = *practice.store;
	store.tables.emplace().characters[34].character = 7;
	store.library[7] = practice_store::empty_recordings(7);
	store.library[7].slots[1].words = {0x0040};
	const practice_store::game_options wanted{0, 1, 0, 1, 0};
	store.saved.options = wanted;
	practice.view.fight_live = practice.dummy.enabled = practice.native.pause_valid = true;
	practice.native.paused = false;
	auto call = session.make_boundary();
	bool restored = false;
	const auto observe = [&](u32 index)
	{
		practice_control_steps steps{call, index, restored};
		steps.store().at_boundary();
	};
	const auto option = replay_memory::left_wins + game_address::practice_option::committed[1];
	vm::write32(game_address::selected_rows[1], ~0u);
	observe(1);
	check(!store.dummy && !practice.pause.requested);
	vm::write32(game_address::selected_rows[1], 34);
	vm::write32(option, ~0u);
	observe(2);
	check(store.dummy == 7 && practice.dummy.slots[1].playable());
	check(!practice.pause.requested && !store.restore);
	vm::write32(option, 0);
	observe(2 + practice_store::save_interval);
	check(store.saved.options == wanted && store.restore == practice::pack_game_options(wanted));
	check(practice.pause.requested);
}

// The game refuses the saved options, or the fight never lets them be put back. Its own options are not the player's then.
PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, OptionsTheGameDoesNotTakeBackStaySaved)
{
	using namespace pbd::practice;
	for (const bool refused : {true, false})
	{
		local_fight_fixture session;
		const supported_game_identity identity;
		enter_practice_memory();
		const auto write_game_option = [](u32 option, u32 value)
		{
			vm::write32(replay_memory::left_wins + game_address::practice_option::committed[option], value);
		};
		auto& practice = session.practice();
		practice.store = std::make_unique<practice_store::memory>([](const std::filesystem::path&, const std::string&)
			{
				return true;
			});
		auto& store = *practice.store;
		auto call = session.make_boundary();
		bool restored = false;
		u32 index = 1;
		const auto steps = [&]
		{
			return practice_control_steps{call, index, restored};
		};
		practice.native.paused = false;
		practice.native.pause_valid = practice.dummy.enabled = true;
		practice.dummy.state = dummy_state::idle;
		const std::array<u32, game_option_count> wanted{0, 1, 0, 1, 0};
		store.saved.options = wanted;
		practice.view.fight_live = true;
		steps().store().at_boundary();
		check(store.restore.has_value(), "the saved options are not wanted back");
		practice.native.paused = true;
		vm::write32(game_address::game_paused, 1);
		steps().store().at_boundary();
		check(store.restore_queued && practice.native.request);
		if (refused)
		{
			// The fixture's memory does not hold the game's own routine, so the call is refused.
			session.owner->cia = supported_game::boundary_pc;
			session.owner->gpr[2] = supported_game::toc;
			session.owner->state.store({});
			bool called = false;
			steps().native_calls(called);
			check(called && !practice.native.request, "the game was not asked");
		}
		else
			index += practice_store::restore_limit + 1;
		steps().store().at_boundary();
		check(!store.restore && !practice.native.request);
		for (u32 save = 0; save < 3; ++save)
		{
			index += practice_store::save_interval;
			steps().store().at_boundary();
		}
		check(store.saved.options == wanted, "the game's own options replaced the saved ones");
		// The Attack Data the game has not set yet is saved as its first value.
		write_game_option(2, 1);
		steps().store().save();
		check(store.saved.options == std::array<u32, game_option_count>{0, 0, 1, 1, 0}, "a choice of the player was not saved");
	}
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, ANeutralTakeDoesNotPreventSavingTheOtherActions)
{
	local_fight_fixture session;
	auto call = session.make_boundary();
	bool restored = false;
	practice_control_steps steps{call, 31, restored};
	auto& dummy = session.practice().dummy;
	auto slots = practice_store::empty_recordings(7);
	slots.slots[1].words = {0x0040};
	steps.settings().memory_apply({}, slots);
	dummy.start_record(30);
	dummy.pending.words = {0, 0, 0, 0x0020};
	dummy.stop_record(31, "select_circle", 1);
	dummy.accept({}, 31);
	const practice_store::set_content live{steps.settings().memory_slots(7), {}};
	check(!dummy.slots[0].playable() && dummy.slots[1].playable());
	check(practice_store::valid_content(live));
	const auto text = practice_store::serialize_set({live, "2026-01-02T03:04:05Z", "Practice"});
	const auto loaded = practice_store::parse_set(text, 7);
	check(loaded.value && loaded.value->content == live);
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, MovePickerMarksOtherSlotsWithoutRestrictingThem)
{
	local_fight_fixture session;
	auto& practice = session.practice();
	auto call = session.make_boundary();
	bool restored = false;
	u32 index = 1;
	practice_control_steps steps{call, index, restored};
	practice_control_steps::native_menu menu{steps, false, false, false, 0, false};
	namespace view = pbd::practice::move_list_view;
	const std::vector<view::row> rows{{0, "Basic", "", true, false}, {10, "Jab", "1", false, true}, {11, "Right Jab", "2", false, true}};
	practice.dummy.slots[0].moves = {11};
	practice.dummy.slots[1].moves = {10};
	practice.dummy.slots[7].moves = {10};
	auto& list = practice.menu.move_list;
	list.open_on(0, rows, {11});
	menu.move_list();
	const auto& shown = practice.view.move_list;
	check(shown.lines[0].name == "Basic" && shown.lines[0].header);
	check(shown.lines[1].name == "In slots 2, 8: Jab" && shown.lines[1].selectable && !shown.lines[1].on,
		"Other slots' moves must be marked and remain selectable");
	check(shown.lines[2].name == "Right Jab" && shown.lines[2].on, "The current slot was marked as used elsewhere");
	list.focus = 1;
	menu.move_list();
	check(shown.help.find("replacing the slot's previous move") != std::string::npos);
	check(list.toggle() && list.chosen == std::vector<u32>{10}, "An annotated move could not replace the selected move");
	practice.dummy.slots[7].moves.clear();
	menu.move_list();
	check(shown.lines[1].name == "In slot 2: Jab" && shown.lines[1].on);
	check(shown.help == "{cross} turns it off. {circle} keeps this move.", "A slot's one move was described as several");
	list.open_on(view::offense_target, rows, {});
	menu.move_list();
	check(shown.lines[1].name == "Jab" && shown.help.find("at random") != std::string::npos,
		"Offense's multiple-move picker changed");
}

PBD_TEST(PbdPracticeSession, AFailedTraceRowStopsOnlyTheCapture)
{
	const pbd::test::temporary_directory dir;
	practice_input_capture capture;
	check(capture.open(dir.path / "practice-inputs.jsonl"));
	{
		pbd::test::failing_allocations fail;
		capture.write_row([] { return std::string(256, 'x'); });
	}
	check(!capture.active());
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, TheClosedMenuDropsLabelsAndScrollingChangesThePublishedPair)
{
	local_fight_fixture session;
	const supported_game_identity identity;
	enter_practice_memory();
	const auto prior_panel = game_overlay::load();
	const auto prior_view = practice::load();
	const bool prior_claim = practice::input_claim().load();
	auto& state = session.practice();
	state.native.pause_valid = true;
	state.native.paused = false;
	state.dummy.enabled = true;
	state.dummy.state = practice::dummy_state::idle;
	auto call = session.make_boundary();
	bool restored = true;
	practice_control_steps steps{call, 1, restored};
	steps.publish();
	check(!state.view.native_menu && state.view.dummy_slot.empty() && state.view.rail_help.empty());
	state.menu.open = state.native.paused = true;
	state.menu.page = practice::categories::practice_settings;
	state.training_mode = practice::training_mode::defense;
	state.menu.row = 14;
	steps.publish();
	const auto first = game_overlay::load();
	check(state.view.native_menu && !state.view.section.empty() && !state.view.rail_help.empty());
	check(first.selected == 14 && !state.view.mouse_row_base && first.generation == state.view.menu_generation);
	state.menu.row = 15;
	steps.publish();
	const auto shifted = game_overlay::load();
	check(state.view.mouse_row_base == 1 && shifted.selected == 14 && shifted.generation == state.view.menu_generation);
	check(game_overlay::choose_draw(first, true, state.view.menu_generation) == game_overlay::menu_draw::hidden);
	steps.publish();
	check(shifted.generation == state.view.menu_generation);
	state.menu.open = state.native.paused = false;
	steps.publish();
	check(state.view.section.empty() && state.view.rail_help.empty());
	for (const auto& page : state.view.pages)
		check(page.empty());
	practice::input_claim().store(prior_claim);
	practice::publish(prior_view);
	game_overlay::publish(prior_panel);
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, AnActorGapKeepsTheOriginalDummySettingsUntilRelease)
{
	local_fight_fixture session;
	enter_practice_memory();
	auto& state = session.practice();
	state.native.pause_valid = state.dummy.enabled = true;
	state.native.paused = false;
	state.dummy.state = practice::dummy_state::recording;
	auto call = session.make_boundary();
	bool restored = false;
	practice_control_steps steps{call, 1, restored};
	auto route = steps.native_route();
	constexpr u32 at = replay_memory::left_wins + game_address::practice_option::dummy_action;
	vm::write32(at, 2);
	vm::write32(at + 4, 3);
	check(route.route_dummy(1) == practice::dummy_action::controller && state.native.route.controlled());
	state.dummy.state = practice::dummy_state::idle;
	vm::write16(game_address::actor(1) + actor_field::port, 0);
	route.route_dummy(2);
	check(state.native.route.controlled());
	vm::write16(game_address::actor(1) + actor_field::port, 1);
	vm::write32(at + 4, 4);
	check(route.route_dummy(3) == 2 && !state.native.route.controlled());
	check(vm::read32(at) == 2u && vm::read32(at + 4) == 4u);
}

PBD_TEST(PbdPracticeSession, AQueuedStageGetsTheFullLoadingIntervalAfterDispatch)
{
	namespace stage = pbd::practice::stage;
	practice::native::request queued{};
	queued.kind = practice::native::operation::stage_load;
	queued.boundary = 100;
	queued.value = 31;
	auto accepted = queued;
	accepted.dispatch_at(300);
	stage::load_watch watch;
	stage::snapshot now{1, 1900, 10, 2, 44, 31, 1000, {78, 77}, false, true};
	watch.begin(1, accepted.boundary, accepted.value, now.rows);
	check(queued.boundary == 100 && watch.step(now) == stage::progress::waiting);
	now.scene = 17;
	for (unsigned frame = 0; frame < 4; ++frame, ++now.counter)
	{
		++now.boundary;
		check(watch.step(now) == (frame == 3 ? stage::progress::complete : stage::progress::waiting));
	}
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, AStunBreakRestartsAttackInfoWithoutChangingTheGameOrViewerWords)
{
	local_fight_fixture session;
	const supported_game_identity identity;
	const pbd::test::test_switches settings{{"PBD_PRACTICE_REWIND", {}}};
	enter_practice_memory();
	constexpr u32 hits = replay_memory::left_wins + game_address::practice_combo_hits;
	constexpr u32 damage = replay_memory::left_wins + game_address::practice_combo_damage;
	vm::write32(hits, 3);
	vm::write32(damage, 10);
	auto& state = session.practice();
	frame_watch watch{state.found, state.completed, state.chosen, state.dummy, state.view, *session.owner, 1};
	const auto previous = practice::native::frame_save();
	const auto saved = std::make_shared<practice::native::frame_state>();
	auto& data = saved->calculator;
	namespace frames = practice::frames;
	data.commit_reading(0, 130, 100, 1, {}, true);
	data.applied_contact(0, frames::contact::hit, 114);
	frames::readiness_reading reaction{51, frames::ready_state::stun, 23, 221};
	data.commit_reading(1, 220, 115, 1, reaction, false);
	data.commit_reading(0, 140, 126, 1, {}, true);
	data.applied_contact(0, frames::contact::hit, 140);
	for (const u32 mode : {supported_game::practice_mode, supported_game::versus_mode})
	{
		vm::write32(supported_game::game_mode_address, mode);
		vm::write32(game_address::actor(0) + actor_field::life, 100u << 16);
		vm::write32(game_address::actor(1) + actor_field::life, 88u << 16);
		state.found.health_valid = true;
		state.found.health_previous = {100u << 16, 100u << 16};
		state.found.combos[0] = {true, 3, 10, 26};
		state.found.combo_impacts[0] = 114;
		practice::native::frame_restore(saved);
		watch.damage({true, false, 0, 140}, true, false);
		practice::native::frame_restore(previous);
		check(state.view.fighters[0].hits == 1 && state.view.fighters[0].combo_damage == 12);
		check(vm::read32(hits) == 3u && vm::read32(damage) == 10u);
	}
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, AGapInLifeReadingsKeepsTheTotalButCannotExtendIt)
{
	local_fight_fixture session;
	const supported_game_identity identity;
	enter_practice_memory();
	auto& state = session.practice();
	frame_watch watch{state.found, state.completed, state.chosen, state.dummy, state.view, *session.owner, 1};
	for (bool jump : {false, true})
	{
		state.found.health_valid = true;
		state.found.combos[0] = {true, 3, 25, 10};
		watch.damage({true, true, 0, 100}, false, false);
		check(state.found.combos[0].active);
		vm::write32(game_address::actor(1) + actor_field::life, ~0u);
		watch.damage({true, false, 0, jump ? 150u : 101u}, !jump, jump);
		check(!state.found.health_valid && state.found.combos[0].hits == 3 && state.found.combos[0].damage == 25);
		vm::write32(game_address::actor(0) + actor_field::life, 100u << 16);
		vm::write32(game_address::actor(1) + actor_field::life, 100u << 16);
		watch.damage({true, false, 0, 151}, true, false);
		vm::write32(game_address::actor(1) + actor_field::life, 93u << 16);
		watch.damage({true, false, 0, 152}, true, false);
		check(state.view.fighters[0].hits == 1 && state.view.fighters[0].combo_damage == 7);
	}
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, AForcedFallOutlastsTheMissingRestTimeoutForTheDummyAttacker)
{
	local_fight_fixture session;
	const supported_game_identity identity;
	enter_practice_memory();
	auto& state = session.practice();
	frame_watch watch{state.found, state.completed, state.chosen, state.dummy, state.view, *session.owner, 1};
	state.found.health_valid = true;
	state.found.health_previous = {100u << 16, 100u << 16};
	vm::write32(game_address::actor(1) + actor_field::life, 100u << 16);
	const auto previous = practice::native::frame_save();
	const auto saved = std::make_shared<practice::native::frame_state>();
	auto& data = saved->calculator;
	namespace frames = practice::frames;
	// d/f+2 hits on 14, recovers on 46 and the first possible jab connects on 56, before the fall.
	data.commit_reading(1, 130, 1, 1, {}, true);
	data.applied_contact(1, frames::contact::hit, 14);
	for (u32 now = 14; now <= 56; ++now)
	{
		if (now == 15)
			data.commit_reading(0, 220, now, 1, frames::readiness_reading{91, frames::ready_state::down}, false);
		if (now == 47)
			data.commit_reading(1, 140, now, 1, {}, true);
		if (now == 56)
			data.applied_contact(1, frames::contact::hit, now);
		vm::write32(game_address::actor(0) + actor_field::life, (now == 56 ? 73u : 79u) << 16);
		practice::native::frame_restore(saved);
		watch.damage({true, false, 0, now}, true, false);
	}
	practice::native::frame_restore(previous);
	check(state.view.fighters[1].hits == 2 && state.view.fighters[1].combo_damage == 27);
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, AFloorTechWindowDoesNotTimeOutTheDummyAttackersGroundHit)
{
	local_fight_fixture session;
	const supported_game_identity identity;
	enter_practice_memory();
	auto& state = session.practice();
	frame_watch watch{state.found, state.completed, state.chosen, state.dummy, state.view, *session.owner, 1};
	state.found.health_valid = true;
	state.found.health_previous = {100u << 16, 100u << 16};
	state.found.combos[1] = {true, 8, 48, 40};
	state.found.combo_impacts[1] = 5993;
	vm::write32(game_address::actor(0) + actor_field::life, 100u << 16);
	vm::write32(game_address::actor(1) + actor_field::life, 100u << 16);
	const auto previous = practice::native::frame_save();
	const auto saved = std::make_shared<practice::native::frame_state>();
	auto& data = saved->calculator;
	namespace frames = practice::frames;
	data.commit_reading(1, 130, 5980, 1, {}, true);
	data.applied_contact(1, frames::contact::hit, 5993);
	data.commit_reading(0, 220, 5994, 1, frames::readiness_reading{50, frames::ready_state::down, 70, 221}, false);
	for (u32 now = 6034; now < 6044; ++now)
	{
		practice::native::frame_restore(saved);
		watch.damage({true, false, 0, now}, true, false);
	}
	data.applied_contact(1, frames::contact::hit, 6044);
	vm::write32(game_address::actor(0) + actor_field::life, 96u << 16);
	practice::native::frame_restore(saved);
	watch.damage({true, false, 0, 6044}, true, false);
	practice::native::frame_restore(previous);
	check(state.view.fighters[1].hits == 9 && state.view.fighters[1].combo_damage == 52);
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, AnEarlierGuardSurvivesThePracticeSaveBeforeTheDash)
{
	local_fight_fixture session;
	const supported_game_identity identity;
	enter_practice_memory();
	auto& state = session.practice();
	frame_watch watch{state.found, state.completed, state.chosen, state.dummy, state.view, *session.owner, 1};
	namespace native = practice::native;
	const auto previous = native::frame_save();
	native::frame_reset();
	native::frame_boundary(6054, true);
	auto saved = std::make_shared<native::frame_state>(*native::frame_save());
	saved->calculator.applied_contact(0, practice::frames::contact::hit, 5993);
	native::frame_restore(saved);
	vm::write8(game_address::actor(1) + actor_field::reaction_guard, 0x10);
	native::frame_boundary(6055, true);
	saved = std::make_shared<native::frame_state>(*native::frame_save());
	vm::write8(game_address::actor(1) + actor_field::reaction_guard, 0);
	native::frame_reset();
	saved->calculator.commit_reading(0, 130, 6069, 1, {}, true);
	saved->calculator.applied_contact(0, practice::frames::contact::hit, 6084);
	native::frame_restore(saved);
	state.found.health_valid = true;
	state.found.health_previous = {100u << 16, 100u << 16};
	state.found.combos[0] = {true, 8, 48, 90};
	state.found.combo_impacts[0] = 5993;
	vm::write32(game_address::actor(0) + actor_field::life, 100u << 16);
	vm::write32(game_address::actor(1) + actor_field::life, 93u << 16);
	watch.damage({true, false, 0, 6084}, true, false);
	native::frame_restore(previous);
	check(state.view.fighters[0].hits == 1 && state.view.fighters[0].combo_damage == 7);
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, AStanceThatCanGuardSplitsTheCountAsTheReactionPropertyDoes)
{
	local_fight_fixture session;
	enter_practice_memory();
	namespace native = practice::native;
	const auto previous = native::frame_save();
	native::frame_reset();
	native::frame_boundary(2587, true);
	auto saved = std::make_shared<native::frame_state>(*native::frame_save());
	saved->calculator.applied_contact(0, practice::frames::contact::hit, 2534);
	native::frame_restore(saved);
	vm::write8(game_address::actor(1) + actor_field::reaction_guard, 0);
	vm::write32(game_address::actor(1) + actor_field::live_flags, 0x1952);
	native::frame_boundary(2588, true);
	saved = std::make_shared<native::frame_state>(*native::frame_save());
	saved->calculator.applied_contact(0, practice::frames::contact::hit, 2597);
	const bool split = saved->calculator.latest[0].starts_combo();
	native::frame_restore(previous);
	check(split);
}

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, AnUnavailableLookupStackLeavesTheBindMarkerAlone)
{
	local_fight_fixture session;
	session.owner->gpr[1] = ~u64{0};
	pbd::game_lifecycle::receipt outcome;
	outcome.statistics_attempted = true;
	check(!pbd::game_lifecycle::detail::bind_own_tables(*session.owner, outcome));
	check(!outcome.attempted);
	outcome.attempted = true;
	check(!pbd::game_lifecycle::detail::bind_own_tables(*session.owner, outcome));
	check(outcome.attempted && !outcome.preserved);
}
