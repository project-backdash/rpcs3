#include "local_fight_fixture.h"
#include "Emu/PBD/emulator/practice/pbd_dummy_move_runtime.h"
#include "Emu/PBD/emulator/practice/pbd_practice_control_steps.h"
#include "Emu/PBD/emulator/practice/pbd_practice_menu_builder.h"

#include <array>
#include <optional>
#include <string_view>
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

PBD_TEST_IN(local_fight_fixture, PbdPracticeSession, OpeningAndLessonInputsBelongToTheirOwnSession)
{
	local_fight_fixture session;
	auto& first = session.practice();
	first.dummy.enabled = first.native.pause_valid = true;
	first.opening.input_held = true;
	first.lessons.play.words = {0x2000, 0x4000};
	first.lessons.play.port = 1;
	first.lessons.permitted = true;
	check(first.dummy_route().driven);
	check(first.lessons.input(1, true, false) == 0x2000);
	check(first.opening.holds_port(0) && first.opening.holds_port(1));
	const auto other = std::make_unique<practice_state>();
	other->dummy.enabled = other->native.pause_valid = true;
	check(!other->opening.holds_port(0) && !other->opening.holds_port(1));
	check(!other->dummy_route().driven && !other->lessons.input(1, true, false));
	other->lessons.finish("not_ready");
	first.lessons.play.observe(false);
	check(first.lessons.input(1, true, false) == 0x2000);
	first.lessons.play.observe(true);
	check(first.lessons.input(1, true, false) == 0x4000);
	first.lessons.finish("complete");
	check(!first.dummy_route().driven);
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
	const auto now = session_clock::now();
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
	entry.inspect(now);
	check(entry.wanted && entry.wanted->id == "one" && entry.deadline == now + std::chrono::seconds(65));
	check(!std::filesystem::exists(command) && json::read_text(consumed).value == request);
	entry.publish_result(10);
	check(!entry.published && !std::filesystem::exists(result));
	check(std::filesystem::create_directory(temporary));
	entry.loaded.wanted = {{26, 35}, 23};
	entry.loaded.advancing = 3;
	entry.ready = true;
	entry.publish_result(10);
	check(!entry.published && !std::filesystem::exists(result));
	check(std::filesystem::remove(temporary));
	entry.publish_result(10);
	const std::string expected =
		R"({"schema":"pbd-practice-start-result-1","id":"one","state":"ready","characterRow":26,"costume":0,"playerRow":26,"dummyRow":35,"stage":23,"mode":10,"advancingFrames":3,"reason":""})"
		"\n";
	check(entry.published && json::read_text(result).value == expected);
	entry.publish_result(4);
	check(json::read_text(result).value == expected);
	check(std::filesystem::remove(result) && std::filesystem::remove(consumed));

	entry = {};
	entry.root = root;
	check(std::filesystem::create_directory(consumed));
	check(practice_store::commit_text(command, "{}"));
	entry.inspect(now);
	check(entry.refusal == "invalid_practice_start" && entry.failed_at == now);
	check(std::filesystem::remove(command) && std::filesystem::remove(consumed) && std::filesystem::remove(root));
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
		watch.input_precision();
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
	watch.input_precision();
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
