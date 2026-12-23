#include "pbd_test.h"
#include "custom_catalogue_fixture.h"

#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/practice/pbd_practice_menu_builder.h"
#include "Emu/PBD/emulator/practice/pbd_dummy_move_runtime.h"
#include "Emu/PBD/emulator/replay/pbd_direct_replay_state.h"
#include "Emu/PBD/core/replay/pbd_replay_control_buttons.h"
#include "Emu/PBD/emulator/replay/pbd_replay_pad_steps.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

namespace pbd::test
{
	// Unstarted owner and real guest pages: exercise the same capture and guarded memory restore as a live anchor.
	struct practice_moment_fixture
	{
		replay_pacing::channel pacing;
		rollback_session runtime;
		std::unique_ptr<ppu_thread> owner;
		u32 pc = rollback_session::pcs[0];
		bool saved_anchor_live = g_pbd_takeover_anchor_live.load();
		std::filesystem::path control_path = std::filesystem::temp_directory_path() /
		                                     ("pbd-practice-moment-" + std::to_string(session_runtime::session_clock::now().time_since_epoch().count()) + ".jsonl");
		const std::vector<u32> blocks{0x10080000, 0x10090000, 0x104c0000, 0x10740000};

		practice_moment_fixture()
		{
			Emu.SetTestMode();
			vm::init();
			for (const auto base : blocks)
			{
				check(vm::map(base, 0x10000, vm::block_size_64k));
				check(vm::falloc(base, 0x10000));
			}
			struct construction_id
			{
				u32 previous = std::exchange(id_manager::g_id, ppu_thread::id_base);
				~construction_id()
				{
					id_manager::g_id = previous;
				}
			} identity;
			owner = std::make_unique<ppu_thread>(ppu_thread_params{}, "practice-moment-test", 100);
			runtime.m_engine = std::make_unique<session_runtime::rollback_engine>(pacing, configuration::current());
			runtime.m_match = std::make_unique<session_runtime::peer_match>();
			runtime.m_spectator = std::make_unique<session_runtime::spectator_state>();
			runtime.m_playback = std::make_unique<session_runtime::replay_playback>();
			runtime.m_practice = std::make_unique<session_runtime::practice_state>();
			auto& engine = *runtime.m_engine;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			engine.session.enabled = engine.session.in_match = true;
			engine.session.matches = 1;
			practice.rewind = playback.replay.takeover_fast = true;
			// Only diagnostic metadata uses this stream; the checkpoint bytes remain in memory.
			const auto path = control_path.u8string();
			check(playback.replay.control_file.open(std::string(path.begin(), path.end()), fs::write_new + fs::isfile));
			engine.checkpoint.checkpoint_pages = {0x1008e000, 0x1008f000, 0x10090000, 0x10091000, 0x104cc000, 0x10749000};
			engine.checkpoint.memory.reset(engine.checkpoint.checkpoint_pages);
			engine.checkpoint.memory.prepare(engine.checkpoint.checkpoint_pages);
		}

		~practice_moment_fixture()
		{
			runtime.m_finalized = true;
			runtime.m_practice.reset();
			runtime.m_playback.reset();
			runtime.m_spectator.reset();
			runtime.m_match.reset();
			runtime.m_engine.reset();
			owner.reset();
			vm::close();
			g_pbd_takeover_anchor_live.store(saved_anchor_live);
			std::error_code error;
			std::filesystem::remove(control_path, error);
		}

		void opening_files()
		{
			auto& practice = *runtime.m_practice;
			const auto now = session_runtime::session_clock::now();
			auto& entry = practice.opening;
			auto root = control_path;
			root += ".opening";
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
			check(!std::filesystem::exists(command) && json::detail::read_text(consumed).value == request);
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
			const std::string expected = R"({"schema":"pbd-practice-start-result-1","id":"one","state":"ready","characterRow":26,"costume":0,"playerRow":26,"dummyRow":35,"stage":23,"mode":10,"advancingFrames":3,"reason":""})" "\n";
			check(entry.published && json::detail::read_text(result).value == expected);
			entry.publish_result(4);
			check(json::detail::read_text(result).value == expected);
			check(std::filesystem::remove(result) && std::filesystem::remove(consumed));

			entry = {};
			entry.root = root;
			check(std::filesystem::create_directory(consumed));
			check(practice_store::commit_text(command, "{}"));
			entry.inspect(now);
			check(entry.refusal == "invalid_practice_start" && entry.failed_at == now);
			check(std::filesystem::remove(command) && std::filesystem::remove(consumed) && std::filesystem::remove(root));
		}

		void store_lifetime()
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			check(!session_runtime::practice_steps{call}.practice_memory);
			auto& store = practice.store;
			store = std::make_unique<practice_store::memory>([](const std::filesystem::path& path, const std::string& text)
			{
				return path == "current" && text == "last";
			});
			auto* borrowed = session_runtime::practice_steps{call}.practice_memory;
			check(borrowed && borrowed == store.get());
			auto done = borrowed->files.submit("current", [] { return std::string("last"); });
			store.reset();
			check(done.wait_for(std::chrono::seconds(0)) == std::future_status::ready && done.get());
			check(!session_runtime::practice_steps{call}.practice_memory);
		}

		void repeated_restore()
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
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
			route = {true, true, {4, 5}, {10, 2}};
			call.request_takeover_capture(30);
			check(call.capture_takeover(30));
			auto& saved = playback.takeover.keyframe;
			route = {};
			check(saved.practice_route.controlled && saved.practice_route.getup);
			check(saved.practice_route.action[0] == 4 && saved.practice_route.action[1] == 5);
			check(saved.practice_route.written[0] == 10 && saved.practice_route.written[1] == 2);
			auto& live = practice;
			live.history_pending = live.record_word_valid = live.play_before.valid = live.boundary_counter_valid = true;
			live.reactions.wakeup_control.armed = live.reactions.wakeup_suspended = true;
			live.dummy.play_pos = 17;
			live.restore_route_for_bridge(saved.practice_route);
			check(route == saved.practice_route);
			check(!live.history_pending && !live.record_word_valid && !live.play_before.valid && !live.boundary_counter_valid);
			check(!live.reactions.wakeup_control.armed && !live.reactions.wakeup_suspended);
			check(live.dummy.play_pos == 17, "Playback restarts only after the bridge");
			const auto expected = saved.checkpoint.pages;
			const auto digest = session_runtime::hash_hex(expected.data(), expected.size());
			for (u32 pass = 1; pass <= 20; ++pass)
			{
				for (const auto page : engine.checkpoint.checkpoint_pages)
					vm::write32(page, pass);
				vm::write32(0x10090044, 0);
				vm::write32(0x10090104, 0x21003000 + pass * 4);
				vm::write16(0x100900d6, static_cast<u16>(7 + pass));
				vm::write32(0x10090914, 0);
				vm::write32(0x10090b10, pass);
				vm::write32(0x10749a00, 0);
				session_runtime::checkpoint_restore_result result;
				check(restore_checkpoint_memory(call.engine, call.ppu, saved.checkpoint, 60 + pass, []
					{
						return true;
					},
					{true, true, false}, result));
				std::vector<u8> restored;
				check(session_runtime::read_pages(engine.checkpoint.checkpoint_pages, restored));
				check(session_runtime::hash_hex(restored.data(), restored.size()) == digest,
					"A repeated moment restore changed the fight-state hash");
				check(saved.checkpoint.pages == expected, "Restoring mutated the remembered checkpoint");
			}
			bool restored = false;
			u32 index = 80;
			session_runtime::practice_control_steps steps{session_runtime::practice_steps{call}, index, restored};
			for (u32 frame = 0; frame < 3; ++frame)
				practice.input_delay.next(0x0080, 3);
			session_runtime::practice_steps{call}.practice_restart_after_restore(index);
			playback.takeover.ignore_pad_until_release = true;
			check(steps.release_practice_input(0x0080, false, 0));
			check(practice.dummy.mask_ui && playback.takeover.ignore_pad_until_release);
			check(practice.input_delay.next(0, 3) == 0, "An input queued before restore survived it");
			check(steps.release_practice_input(0, false, 0));
			check(!steps.release_practice_input(0x0080, false, 0), "The next fresh press could not continue the combo");
			// An unreadable or changed arena/fighter scope cannot install the old checkpoint.
			practice.restart.request_moment({1, 1, 1, 34, {2, 9}});
			check(!steps.refresh_remembered_moment());
			check(!playback.takeover.keyframe.valid);
			playback.takeover.capture_pending = true;
			check(!steps.refresh_remembered_moment() && playback.takeover.capture_pending,
				"An expired scope was retired twice");
			check(!restored);
		}

		void pause_ownership()
		{
			auto& state = *runtime.m_practice;
			static_assert(std::is_same_v<decltype(state.presentation()), const pbd::practice::snapshot&>);
			state.view.fight_live = true;
			check(state.presentation().fight_live && !state.menu_claimed());
			state.menu.open = true;
			check(state.menu_claimed());
			state.menu.open = false;
			state.view.fight_live = false;
			auto& engine = *runtime.m_engine;
			auto& practice = *runtime.m_practice;
			const auto scene = [&]
			{
				return practice.pause_scene(engine.session.in_match);
			};
			using namespace pbd::practice::controls;
			practice.native.screen = 0;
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

		void restart_state()
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			auto& p = practice;
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			p.dummy.preview = true;
			p.dummy.pending.words = {1, 2};
			p.dummy.slots[2].frames = {3};
			p.dummy.rng = 77;
			p.dummy.cycles = 6;
			p.dummy.play_pos = 9;
			p.dummy.once = p.dummy.reaction = p.dummy.hit = true;
			p.dummy.state = pbd::practice::dummy_state::playing;
			p.contact.ready = p.contact.watching = true;
			p.view.fight_live = p.health_valid = true;
			p.combos[1].active = true;
			p.record_word_valid = p.play_before.valid = true;
			p.pause.resume_native = p.pause.resume_injected = true;
			session_runtime::practice_steps{call}.practice_restart_after_restore(34);
			check(!p.health_valid && !p.combos[1].active && !p.view.fight_live);
			check(!p.dummy.once && !p.dummy.reaction && !p.dummy.hit && !p.contact.ready && !p.contact.watching);
			check(p.dummy.state == pbd::practice::dummy_state::idle && p.dummy.play_pos == 0);
			check(p.dummy.preview && p.dummy.pending.words.size() == 2 && p.dummy.slots[2].frames.size() == 1);
			check(p.dummy.cycles == 6 && p.dummy.rng == 77);
			check(!p.pause.resume_injected && !p.pause.resume_native && !p.play_before.valid && !p.record_word_valid);
			check(p.dummy.mask_ui && p.dummy.ignore_until_release);
		}

		void guard_lifetime()
		{
			auto& first = *runtime.m_practice;
			auto& owner_guard = first.native.guards;
			owner_guard.bind_callbacks();
			owner_guard.get().movement = true;
			owner_guard.get().recording.active = true;
			owner_guard.get().getup.clear = true;
			check(owner_guard.receiver().get() == &owner_guard.get());
			first.move_bank.bind_callbacks();
			{
				const auto next = std::make_unique<session_runtime::practice_state>();
				next->native.guards.bind_callbacks();
				const auto current = owner_guard.receiver();
				check(current && !current->movement && !current->recording.active && !current->getup.clear);
				check(first.move_bank.receiver().get() == &first.move_bank.get());
			}
			check(!owner_guard.receiver());
			check(owner_guard.get().movement && owner_guard.get().recording.active && owner_guard.get().getup.clear);
		}

		void move_lifetime()
		{
			auto& first = *runtime.m_practice;
			auto& initial = first.move_bank.get();
			initial.live = initial.react_allowed = true;
			check(initial.play.arm({0x2000}, 1));
			initial.play.recovery(10, 0, 0);
			initial.play.boundary(10, false, true);
			first.move_bank.get().epoch = 71;
			first.move_bank.bind_callbacks();
			check(first.move_bank.receiver().get() == &first.move_bank.get());
			{
				const auto next = std::make_unique<session_runtime::practice_state>();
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

		void command_ownership()
		{
			auto& first = *runtime.m_practice;
			first.dummy.enabled = first.native.pause_valid = true;
			first.opening.input_held = true;
			first.lessons.play.words = {0x2000, 0x4000};
			first.lessons.play.port = 1;
			first.lessons.permitted = true;
			check(first.dummy_route().driven);
			check(first.lessons.input(1, true, false) == 0x2000);
			check(first.opening.holds_port(0) && first.opening.holds_port(1));
			const auto other = std::make_unique<session_runtime::practice_state>();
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

		void frame_report_revisions()
		{
			auto& first = *runtime.m_practice;
			check(!first.changed_frame_data(0, 0, 0));
			check(first.changed_frame_data(0, 7, 2));
			check(!first.changed_frame_data(0, 7, 2));
			check(first.changed_frame_data(1, 7, 2));
			const auto next = std::make_unique<session_runtime::practice_state>();
			check(next->changed_frame_data(0, 7, 2));
			check(next->changed_frame_data(0, 7, 3));
			check(!first.changed_frame_data(0, 7, 2));
			check(first.changed_frame_data(0, 8, 2));
			check(!first.changed_frame_data(1, 7, 2));
		}

		void completed_words()
		{
			using pbd::practice::movement::screen_side;
			auto& practice = *runtime.m_practice;
			practice.native.pause_valid = true;
			practice.input_sides = fighter_side::input_sides{{true, false}};
			std::array<u16, 2> words{0x8000, 0x2000};
			practice.completed_input(57, true, words);
			words = {};
			practice.input_sides.reset();
			check(practice.history_pending && practice.history_index == 57);
			check(practice.history_words[0] == 0x8000 && practice.history_words[1] == 0x2000);
			check(practice.history_sides[0] == screen_side::right && practice.history_sides[1] == screen_side::left);
			practice.native.pause_valid = false;
			practice.completed_input(58, true, words);
			check(!practice.history_pending && practice.history_index == 58 && practice.history_words == words);
			check(!practice.history_sides[0] && !practice.history_sides[1]);
			practice.native.pause_valid = true;
			practice.completed_input(59, false, words);
			check(!practice.history_pending);
			practice.health_valid = practice.view.fight_live = practice.combos[0].active = true;
			practice.complete_restore_bridge();
			check(!practice.health_valid && !practice.view.fight_live && practice.combos[0].active);
		}

		void port_filter()
		{
			using pbd::practice::dummy_state;
			auto& practice = *runtime.m_practice;
			practice.native.pause_valid = true;
			practice.native.paused = practice.native.flag = false;
			practice.dummy.enabled = true;
			practice.dummy.ignore_until_release = practice.dummy.mask_ui = false;
			practice.rewind = true;
			static u16 fresh = 0;
			static u32 reads = 0;
			fresh = 0;
			reads = 0;
			const auto read_host = []() noexcept -> u16
			{
				++reads;
				return fresh;
			};
			pbd::throw_break::port_record before{};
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
			practice.dummy.state = dummy_state::ready;
			check(filter(0, 0x8000, 0x1000).word == 0x1000 && before.practice_delay == 0);
			practice.pause.requested = true;
			const auto pause = filter(0, 0x8000, 0x1000);
			check(pause.start && pause.word == 0x0800 && before.practice_word == pause.word);
			check(practice.pause.injected && practice.pause.injected_at == 45);
			check(filter(0, 0x8000, 0x1000).word == 0 && before.practice_word == 0);
			check(filter(1, 0x8000, 0x1000).word == 0);
		}

		void dummy_sources()
		{
			using pbd::practice::dummy_state;
			auto& practice = *runtime.m_practice;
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
			practice.dummy.preview = true;
			check(!practice.dummy_route().getup);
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

		void deferred_moment()
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			u32 index = 30;
			bool restored = false;
			session_runtime::practice_control_steps steps{session_runtime::practice_steps{call}, index, restored};

			call.request_takeover_capture(index);
			check(!steps.refresh_remembered_moment());
			check(playback.takeover.capture_pending, "A missing Practice scope cancelled a pending capture");
			practice.combos[0] = {true, 2, 13, 1};
			practice.combos[1] = {false, 3, 21, 42};
			practice.health_previous = {88, 34};
			practice.health_valid = true;
			check(call.capture_takeover(index));
			practice.combos = {};
			practice.health_previous = {};
			practice.health_valid = false;
			practice.restore_moment_display();
			check(practice.combos[0].active && practice.combos[0].damage == 13);
			check(!practice.combos[1].active && practice.combos[1].since_hit == 42);
			check(practice.health_valid && practice.health_previous[0] == 88 && practice.health_previous[1] == 34);

			practice.restart.placement.emplace();
			practice.restart.request_moment({});
			playback.takeover.capture_pending = true;
			engine.history.practice_anchor.valid = true;
			engine.session.in_match = false;
			check(!steps.refresh_remembered_moment());
			check(!playback.takeover.keyframe.valid && !playback.takeover.capture_pending && !engine.history.practice_anchor.valid);
			check(practice.restart.placement.has_value(),
				"Expiring the full checkpoint also erased the independent placement");
			using placement = pbd::game_lifecycle::placement;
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

		void replay_retry_bridge(u32 side)
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			practice.rewind = false;
			playback.replay.controls = true;
			playback.replay.takeover = true;
			playback.takeover.ignore_pad_until_release = true;
			playback.takeover.bridge.active = true;
			playback.takeover.bridge.side = side;
			auto& direct = engine.direct_match;
			direct.data = std::make_unique<pbd_direct_match::state>();
			direct.data->anchor = 30;
			direct.data->continuation = static_cast<pbd_replay_continuation>(side);
			const std::array<u16, 2> recorded{0x0080, 0x0010};
			direct.data->inputs.push_back({1, 0, recorded});
			vm::write32(pbd::supported_game::scene_address, 17);
			vm::write32(0x104cce40, 0);
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			session_runtime::update_sample row{};
			check(!call.choose_direct_input(30, row));
			check(row.raw == recorded, "Retry's bridge must replay the saved input before handing control back");
			// At T+1, even a word restored from the old host slot belongs to Retry until release.
			playback.takeover.bridge.active = false;
			playback.replay.control_port = side;
			playback.replay.pad = 0x0040;
			check(!call.choose_direct_input(30, row));
			check(row.raw[side - 1] == 0, "The held retry Cross reached the restarted fighter");
			check(row.raw[2 - side] == recorded[2 - side]);
		}

		// The stock game starts every match of a set through its match initializer. A spectator's loader starts only the
		// first from a recording; a saved replay is one game, so a second start there is wrong.
		void later_match_start(bool spectating)
		{
			auto& direct = runtime.m_engine->direct_match;
			direct.data = std::make_unique<pbd_direct_match::state>();
			auto& start = *direct.data;
			start.generation = static_cast<u64>(Emu.GetEmulationIdentifier());
			start.pbd_external_inputs = spectating;
			start.started = start.handoff_seen = true;
			pbd::direct_replay::active.store(&direct);
			check(direct.owns_game(), "The loader starts the first game");
			start.initializer_calls = 1;
			start.anchor = 231;
			start.redirected = true;
			owner->gpr[2] = pbd::supported_game::toc;
			owner->gpr[3] = 2;
			check(direct.owns_game() == !spectating);
			check(pbd_direct_match::function_event(*owner, pbd::replay_memory::match_initialize) == spectating,
				spectating ? "The set's next game stopped its spectator" : "A replay went on into a second game");
			check(direct.start_boundary() == (spectating ? 231u : ~0u));
		}

		// A spectator's first game wears the costumes its recording names, a later one those picked in its own select.
		void later_game_looks()
		{
			using namespace pbd::custom_wire;
			const custom_catalogue_scope catalogue;
			auto& direct = runtime.m_engine->direct_match;
			auto& match = *runtime.m_match;
			auto& spectator = *runtime.m_spectator;
			direct.data = std::make_unique<pbd_direct_match::state>();
			direct.data->pbd_external_inputs = true;
			direct.data->player_looks[0] = drawn{1, pack(look{first_fixture_row})};
			pbd::spectator::manifest set;
			set.in_game = set.custom_fields = true;
			set.look_tables[0].assign(block_bytes, 0xff);
			const auto costume = pack(look{second_fixture_row});
			std::copy(costume.begin(), costume.end(), set.look_tables[0].begin() + look_bytes);
			const auto picked = resolve({2, set.look_tables[0]}, second_fixture_row);
			check(picked);
			spectator.channel = std::make_unique<pbd::spectator::local_channel>(control_path.parent_path(), std::move(set));
			match.lobby.look_slots = {2, 0};
			session_runtime::profile_steps steps{*runtime.m_engine, match, spectator,
				{[](u32 address, u32& row)
					{
						row = second_fixture_row;
						return address == game_address::selected_rows[0];
					},
					[](u32, void*, u32, bool)
					{
						return true;
					},
					pbd_session_log}};
			steps.write_custom_looks(1, 2);
			check(match.lobby.looks_shown[0] == direct.data->player_looks[0]);
			direct.data->redirected = true;
			steps.write_custom_looks(7500, 2);
			check(match.lobby.looks_shown[0] == picked, "The next game wore the first game's costume");
		}

		// The no-Jinpachi rule keeps him out of every select the set goes through. A spectator's first game has no select,
		// so the rule starts with the next game. Here it shows by refusing a thread that is not the game's.
		void later_game_select()
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			struct rule
			{
				rule()
				{
					pbd::character_rule::configure(1, true);
				}
				~rule()
				{
					pbd::character_rule::configure(0, false);
				}
			} no_jinpachi;
			engine.generation = 1;
			engine.direct_match.data = std::make_unique<pbd_direct_match::state>();
			engine.direct_match.data->pbd_external_inputs = true;
			session_runtime::boundary call{engine, match, *runtime.m_playback, *runtime.m_practice, *runtime.m_spectator, *owner, pc};
			check(!call.prepare_live_boundary());
			engine.direct_match.data->redirected = true;
			check(call.prepare_live_boundary(), "The next game's select went without the rule");
			check(std::string_view(match.peer.fault) == "character_rule_unverified");
		}

		// The game counts its drawn games beside each side's wins, in the block the per-frame check hashes. A recorded start
		// names the completed games and the wins, so the rest were drawn.
		void start_after_draws()
		{
			const auto count = [](u32 completed, u16 left, u16 right)
			{
				vm::write16(pbd::replay_memory::drawn_games, 7);
				check(pbd::replay_carry::write_vs_match_history({completed, {left, right}}));
				check(vm::read32(pbd::replay_memory::completed_games) == completed &&
					  vm::read16(pbd::replay_memory::left_wins) == left && vm::read16(pbd::replay_memory::right_wins) == right);
				return u32{vm::read16(pbd::replay_memory::drawn_games)};
			};
			check(count(4, 1, 2) == 1, "The game after a drawn one started without the draw");
			check(count(5, 3, 0) == 2);
			check(count(3, 1, 2) == 0 && count(0, 0, 0) == 0);
			// A start comes from another PC: counts that contradict each other must not wrap round.
			check(count(1, 2, 2) == 0 && count(0xffffffff, 0, 0) == 0xffff);
		}

		void sync_refusal_precedes_host_stop()
		{
			struct stop_on_notice final : logs::listener
			{
				std::atomic<rollback_session*> runtime{nullptr};
				bool observed = false;
				bool inside_callback = false;
				void log(u64, const logs::message& message, std::string_view, std::string_view text) override
				{
					auto* session = runtime.load(std::memory_order_acquire);
					if (session && std::string_view(message->name) == "PBD_REPLAY" && text.starts_with("sync_hash_mismatch:"))
					{
						observed = true;
						inside_callback = session->m_engine->in_callback.load();
						session->finish(session_runtime::emulation_stopped);
					}
				}
			};
			static stop_on_notice notice;
			static const bool installed = (logs::listener::add(&notice), logs::set_init({}), true);
			(void)installed;
			struct restore_notice
			{
				stop_on_notice& notice;
				logs::level level = logs::get_level("PBD_REPLAY");
				~restore_notice()
				{
					notice.runtime = nullptr;
					logs::set_level("PBD_REPLAY", level);
				}
			} restore{notice};
			logs::set_level("PBD_REPLAY", logs::level::error);
			notice.runtime = &runtime;
			notice.observed = false;
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			runtime.m_engine->active.store(true);
			engine.in_callback.store(true);
			engine.input_sequence.resize(64);
			engine.history.extend(engine.extent(), playback.match_replay.requested);
			engine.session.segments.number = 1;
			auto& direct = engine.direct_match;
			direct.data = std::make_unique<pbd_direct_match::state>();
			direct.data->anchor = 30;
			direct.data->exact_hashes = true;
			direct.data->inputs.push_back({1, 0, {}});
			direct.data->sync.push_back({});
			auto& expected = direct.data->sync.back();
			expected.segment = 1;
			expected.scene = 17;
			expected.mask = 7;
			expected.combat = {1, 2, 3};
			const u32 index = 30;
			engine.match_at(index) = 1;
			auto& tick = engine.tick_at(index);
			tick.read = tick.combat_read = tick.generator_read = true;
			tick.scene[0] = 17;
			tick.combat = {1, 9, 3};
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			session_runtime::tick_dispatch dispatch{call, index, engine.sample_at(index)};
			const bool refused = dispatch.verify_direct_replay();
			engine.end_callback();
			check(refused);
			check(notice.observed, "the host must observe the mismatch and request teardown");
			check(notice.inside_callback, "the callback must still own its boundary while publishing the refusal");
			check(engine.reason.load() == session_runtime::guard_failed,
				"the replay must record its refusal before its notice can stop emulation");
			check(std::string_view(engine.guard_failure.load()) == "direct_replay_peer_sync_mismatch");
		}

		void replay_restore_release(u32 side, u16 button, bool viewer)
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			practice.rewind = false;
			playback.replay.viewer_enabled = viewer;
			playback.replay.takeover = true;
			playback.replay.takeover_fast = false;
			playback.replay.control_port = side;
			playback.replay.input_port = 2;
			playback.takeover.phase = pbd::replay_takeover::phase::controlling;
			playback.takeover.start = 30;
			playback.takeover.deadline = 630;
			engine.last_fight_index = 30;
			if (!viewer)
				engine.direct_match.data = std::make_unique<pbd_direct_match::state>();
			u32 index = 31;
			const bool fighting = true;
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			session_runtime::replay_steps steps{call, index, fighting};
			const auto poll = [&](u16 pad)
			{
				const std::array<u16, 2> pads{0, pad};
				const auto pressed = static_cast<u16>(pad & ~playback.replay.pad_prev);
				session_runtime::replay_pad_steps{steps, pads, pad, pressed, viewer}.run();
			};
			playback.replay.viewer.barrier(0);
			poll(static_cast<u16>(0x0100 | button));
			check(playback.takeover.ignore_pad_until_release, "Retry/Return must claim the chord when dispatched");
			check(engine.session.pending_end == takeover_relaunch);
			engine.session.pending_end = collecting;
			if (button == 0x0020)
			{
				playback.takeover.phase = pbd::replay_takeover::phase::watching;
				playback.replay.control_port = 0;
			}
			// The restore has a separate device read. Its neutral result cannot release the host's chord.
			playback.replay.viewer.barrier(0);
			for (const u16 held : {u16(0x0100 | button), button, u16(0x0100), button})
			{
				poll(held);
				check(playback.replay.pad == 0 && playback.takeover.ignore_pad_until_release,
					"Retry/Return owns both chord buttons through either release order");
				check(engine.session.pending_end == collecting);
				check(!playback.replay.paused, "A held Return chord must not pause the resumed recording");
			}
			poll(0);
			check(!playback.takeover.ignore_pad_until_release);
			playback.takeover.phase = pbd::replay_takeover::phase::controlling;
			playback.replay.control_port = side;
			poll(button);
			check(playback.replay.pad == button, "A fresh attack after release must reach either taken side");
		}

		void practice_load_button(bool mapped, bool legacy)
		{
			struct reset_switch
			{
				std::string previous = pbd::env::find("PBD_PRACTICE_RESET") ? pbd::env::find("PBD_PRACTICE_RESET") : "";
				void set(const char* value)
				{
#ifdef _WIN32
					_putenv_s("PBD_PRACTICE_RESET", value);
#else
					if (*value)
						setenv("PBD_PRACTICE_RESET", value, 1);
					else
						unsetenv("PBD_PRACTICE_RESET");
#endif
					pbd::configuration::capture();
				}
				~reset_switch()
				{
					set(previous.c_str());
				}
			} reset;
			reset.set("1");
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			practice.native.pause_valid = true;
			practice.button_map = pbd::practice::controls::defaults;
			practice.button_map[8] = mapped ? 0x0040 : 0;
			practice.restart.position = pbd::game_lifecycle::placement::centre;
			bool restored = false;
			u32 index = 80;
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			session_runtime::practice_control_steps steps{session_runtime::practice_steps{call}, index, restored};
			steps.record_chord(legacy ? 0x0400 : 0x0200, legacy, legacy ? 0x0400 : 0, session_runtime::session_clock::now());
			const bool loads = legacy || !mapped;
			check((practice.view.toast == "Remember a position first") == loads);
			check(playback.takeover.ignore_pad_until_release == loads);
			check(!restored && !practice.restart.reset_request);
			check(practice.restart.position == pbd::game_lifecycle::placement::centre);
			session_runtime::practice_control_steps::native_menu menu{steps, false, false, true, 0, true};
			menu.restart_rows();
			const auto& help = menu.rows[2].help;
			check(help.find(mapped ? "{select}+{r3}" : "{l3}") != std::string::npos);
			check(practice.view.list_legend.items[1].keys == (mapped ? "{select}+{r3}" : "{l3}"));
		}

		void move_picker_feedback()
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			bool restored = false;
			u32 index = 1;
			session_runtime::practice_control_steps steps{session_runtime::practice_steps{call}, index, restored};
			session_runtime::practice_control_steps::native_menu menu{steps, false, false, false, 0, false};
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

		void step_after_block(pbd::practice::movement::reaction_input input)
		{
			using namespace pbd::practice;
			auto& practice = *runtime.m_practice;
			session_runtime::boundary call{*runtime.m_engine, *runtime.m_match, *runtime.m_playback,
				practice, *runtime.m_spectator, *owner, pc};
			session_runtime::practice_steps steps{call};
			practice.native.screen = 0;
			practice.native.pause_valid = practice.dummy.enabled = true;
			practice.native.paused = false;
			practice.training_mode = training_mode::offense;
			practice.offense.after = after_contact::movement;
			practice.offense.reaction_input = input;
			steps.practice_movement_refresh();
			practice.dummy.rest = true;
			practice.dummy.facing.verdict = movement::facing::toward;
			practice.contact.ready = true;
			steps.practice_offense_begin(0);
			for (u32 frame = 0; frame < 25; ++frame)
			{
				// The fighter starts moving on release and returns to rest after the step.
				practice.dummy.rest = frame < 3 || frame >= 24;
				const auto word = steps.practice_dummy_word(frame);
				check(frame < 3 ? word == 0x1000 || word == 0x4000 : word == 0, "only the tap supplies direction");
				check(practice.dummy_route().driven == (frame < 24), "restore Standing Guard only after sidestep recovery");
			}
		}

		void action_intervals()
		{
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			u32 index = 1;
			session_runtime::dummy_word_steps steps{session_runtime::practice_steps{call}, index};
			const auto rng = practice.dummy.rng;
			constexpr std::array<u32, 3> expected{6, 60, 120};
			for (u32 interval = 0; interval < expected.size(); ++interval)
			{
				practice.interval = interval;
				steps.next_cycle();
				check(practice.dummy.wait == expected[interval]);
				check(practice.dummy.rng == rng, "A fixed action interval drew a random number");
			}
			practice.interval = 3;
			for (u32 cycle = 0; cycle < 100; ++cycle)
			{
				steps.next_cycle();
				check(practice.dummy.wait >= 30 && practice.dummy.wait <= 120,
					"Shuffle's existing interval changed");
			}
		}

		void repeated_wakeup()
		{
			using namespace pbd::practice;
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			practice.training_mode = training_mode::offense;
			constexpr u32 actor = 0x10090910, table = 0x10084000, commands = 0x10087000;
			vm::write16(commands + 8, 43);
			u32 counter = 100;
			const auto sample = [&](u32 id, u32 flags)
			{
				vm::write32(actor + 0xc4, table + id * 0x4c);
				vm::write32(actor + 0xcc, flags);
				vm::write32(0x1008f05c, ++counter);
				practice.boundary_counter = counter;
				practice.boundary_counter_valid = practice.frame_advanced = true;
				session_runtime::practice_steps{call}.practice_watch_contact(counter);
				pbd::session_runtime::update_sample row;
				call.choose_practice_input(counter, row);
				const auto p2 = practice.filter_port({1, counter, engine.session.in_match, playback.takeover.ignore_pad_until_release,
														 0, row.raw[1], pbd_local_pad_word},
					row.throw_break[1]);
				check(p2.word == row.raw[1] && !p2.start, "the final dummy latch retains the scheduled wake-up input");
				return movement::record_word(row.raw[1], session_runtime::practice_steps{call}.practice_dummy_side());
			};
			for (u32 selected = 0; selected < wakeup_option_count; ++selected)
				for (const bool hit : {false, true})
					for (unsigned restart = 0; restart < 3; ++restart)
					{
						practice.reactions.wakeup = static_cast<wakeup_option>(selected);
						practice.restart_contact();
						for (unsigned knockdown = 0; knockdown < 4; ++knockdown)
						{
							if (restart == 1)
								practice.restart_contact();
							if (restart == 2)
								session_runtime::practice_steps{call}.practice_restart_after_restore(counter);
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

		void wakeup(bool repeated = false)
		{
			struct identity_scope
			{
				std::string title = Emu.GetTitleID(), hash = Emu.GetExecutableHash();
				std::string requested = pbd::env::find("PBD_PRACTICE_REWIND") ? pbd::env::find("PBD_PRACTICE_REWIND") : "";
				~identity_scope()
				{
					const_cast<std::string&>(Emu.GetTitleID()) = title;
					Emu.SetExecutableHash(hash);
#ifdef _WIN32
					_putenv_s("PBD_PRACTICE_REWIND", requested.c_str());
#else
					if (requested.empty())
						unsetenv("PBD_PRACTICE_REWIND");
					else
						setenv("PBD_PRACTICE_REWIND", requested.c_str(), 1);
#endif
					pbd::configuration::capture();
				}
			} identity;
#ifdef _WIN32
			_putenv_s("PBD_PRACTICE_REWIND", "1");
#else
			setenv("PBD_PRACTICE_REWIND", "1", 1);
#endif
			pbd::configuration::capture();
			const_cast<std::string&>(Emu.GetTitleID()) = pbd::supported_game::title_id;
			Emu.SetExecutableHash(pbd::supported_game::executable_hash);
			check(vm::map(0x10050000, 0x10000, vm::block_size_64k));
			check(vm::falloc(0x10050000, 0x10000));
			vm::write32(pbd::supported_game::game_mode_address, 10);
			vm::write32(pbd::supported_game::scene_address, 17);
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
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			practice.dummy.enabled = true;
			practice.native.pause_valid = true;
			practice.native.paused = false;
			practice.training_mode = pbd::practice::training_mode::defense;
			practice.dummy.pad = 0x8040;
			practice.input_delay_frames = pbd::practice::max_input_delay;
			if (repeated)
			{
				// Use an ordinary face-up floor for attacks whose availability depends on the landing pose.
				vm::write32(tables[1] + 7 * 0x4c + 0x14, 0x10087000);
				vm::write16(tables[1] + 7 * 0x4c + 0x24, 60);
				repeated_wakeup();
				return;
			}
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			using state = pbd::practice::dummy_state;
			for (const auto recording : {state::ready, state::recording})
				for (u32 option = 0; option < pbd::practice::wakeup_option_count; ++option)
				{
					practice.dummy.state = recording;
					practice.reactions.wakeup = static_cast<pbd::practice::wakeup_option>(option);
					practice.reactions.recording_wakeup.reset();
					vm::write32(0x1008f05c, 100);
					pbd::session_runtime::update_sample row;
					call.choose_practice_input(100, row);
					check(row.raw[0] == 0x1000 && row.raw[1] == 0x8040, "P1 gets up while the controller's P2 take stays exact, under every Wake-up menu choice");
					const auto filter = [&](u32 port)
					{
						return practice.filter_port({port, 100, engine.session.in_match, playback.takeover.ignore_pad_until_release,
														0, row.raw[port], pbd_local_pad_word},
							row.throw_break[port]);
					};
					const auto p1 = filter(0);
					check(p1.word == 0x1000 && !p1.start && row.throw_break[0].practice_delay == 0, "the final P1 latch retains get-up immediately at maximum input delay");
					const auto p2 = filter(1);
					check(p2.word == 0x8040 && !p2.start, "the final P2 latch retains the recording input");
					practice.native.paused = true;
					check(session_runtime::practice_steps{call}.practice_recording_wakeup() == 0 && !practice.reactions.recording_wakeup.armed);
					practice.native.paused = false;
					practice.dummy.state = state::idle;
					check(session_runtime::practice_steps{call}.practice_recording_wakeup() == 0 && !practice.reactions.recording_wakeup.armed, "ending the role swap releases P1");
					for (unsigned frame = 0; frame <= pbd::practice::max_input_delay; ++frame)
					{
						check(filter(0).word == 0, "returning P1 to the player cannot replay an automatic get-up from the delay queue");
					}
				}
		}

		void precision_keeps_movement_toast()
		{
			struct game_identity
			{
				std::string title = Emu.GetTitleID(), hash = Emu.GetExecutableHash();
				~game_identity()
				{
					const_cast<std::string&>(Emu.GetTitleID()) = title;
					Emu.SetExecutableHash(hash);
				}
			} identity;
			const_cast<std::string&>(Emu.GetTitleID()) = pbd::supported_game::title_id;
			Emu.SetExecutableHash(pbd::supported_game::executable_hash);
			owner->cia = pbd::supported_game::boundary_pc;
			owner->gpr[2] = pbd::supported_game::toc;
			owner->state.store({});
			check(pbd::practice::native::boundary_readable(*owner));
			auto& engine = *runtime.m_engine;
			auto& match = *runtime.m_match;
			auto& playback = *runtime.m_playback;
			auto& practice = *runtime.m_practice;
			auto& spectator = *runtime.m_spectator;
			session_runtime::boundary call{engine, match, playback, practice, spectator, *owner, pc};
			bool restored = false;
			u32 index = 1;
			session_runtime::practice_control_steps steps{session_runtime::practice_steps{call}, index, restored};
			namespace movement = pbd::practice::movement;
			practice.history_sides[0] = movement::screen_side::left;
			practice.view.movement_streaks = true;
			for (const u16 word : {movement::back, u16{0}, movement::back, u16{movement::down | movement::back}, movement::back})
			{
				practice.history_words[0] = word;
				steps.update_movement_streak();
			}
			check(practice.view.toast == "BACKDASH CANCEL - PERFECT");
			const auto until = practice.notice_until;
			constexpr u32 actor = 0x10090040, bank = 0x10080000, allocation = 0x10081000, name = 0x10082000;
			vm::write32(actor + 0x50, bank);
			vm::write32(bank + 0x1e0, allocation);
			vm::write32(bank + 0x1e4, 1);
			vm::write16(actor + 0x42, 0x24);
			for (const u16 word : {movement::forward, u16{0}, movement::down})
			{
				practice.history_words[0] = word;
				steps.update_input_precision();
			}
			vm::write32(actor + 0xc4, allocation);
			vm::write16(actor + 0x96, 1);
			vm::write32(allocation, name);
			constexpr char internal_name[] = "test_move";
			check(vm::try_access(name, const_cast<char*>(internal_name), sizeof(internal_name), true));
			vm::write16(allocation + 0x24, 30);
			vm::write16(allocation + 0x44, 11);
			vm::write16(allocation + 0x46, 12);
			practice.history_words[0] = movement::down | movement::forward | pbd::practice::precision::two;
			steps.update_input_precision();
			check(practice.view.toast == "BACKDASH CANCEL - PERFECT", "Move timing replaced the movement streak toast");
			check(practice.notice_until == until, "Move timing changed the movement streak duration");
		}
	};
} // namespace pbd::test

PBD_TEST(PbdPracticeMoment, TwentyReturnsPreserveMovesAirborneStateAndCamera)
{
	pbd::test::practice_moment_fixture{}.repeated_restore();
}

PBD_TEST(PbdPracticeMoment, CaptureUsesBothLiveFightersAndExpiryKeepsPlacement)
{
	pbd::test::practice_moment_fixture{}.deferred_moment();
}

PBD_TEST(PbdPractice, PauseClaimsFollowCurrentMatchAndOutstandingResume)
{
	pbd::test::practice_moment_fixture{}.pause_ownership();
}

PBD_TEST(PbdPractice, MoveEntryGuardsExpireIndependentlyOfMoveSelection)
{
	pbd::test::practice_moment_fixture{}.guard_lifetime();
}

PBD_TEST(PbdPractice, FrameHooksObserveOnlyTheCurrentLiveMoveBank)
{
	pbd::test::practice_moment_fixture{}.move_lifetime();
}

PBD_TEST(PbdPractice, OpeningAndLessonInputsBelongToTheirOwnSession)
{
	pbd::test::practice_moment_fixture{}.command_ownership();
}

PBD_TEST(PbdPracticeMoment, FrameReportsCompareBothRevisionsWithinOneSession)
{
	pbd::test::practice_moment_fixture{}.frame_report_revisions();
}

PBD_TEST(PbdPracticeMoment, CompletedWordsKeepTheirOwnSidesUntilTheNextObservation)
{
	pbd::test::practice_moment_fixture{}.completed_words();
}

PBD_TEST(PbdPracticeDummyState, PortFilterKeepsAllSelectSamplesAndInjectsStartAfterDelay)
{
	pbd::test::practice_moment_fixture{}.port_filter();
}

PBD_TEST(PbdPracticeDummyState, GuestRouteAndGeneratedWordsRetainSeparateRules)
{
	pbd::test::practice_moment_fixture{}.dummy_sources();
}

PBD_TEST(PbdPracticeMoment, ReturnEndsTemporaryActionsAndKeepsTakesAndRandomProgress)
{
	pbd::test::practice_moment_fixture{}.restart_state();
}

PBD_TEST(PbdReplayTakeover, RetryBridgeUsesRecordedInputsForEitherSide)
{
	for (const u32 side : {1u, 2u})
		pbd::test::practice_moment_fixture{}.replay_retry_bridge(side);
}

PBD_TEST(PbdSpectate, TheSetsNextGameStartsAfterARecordedStart)
{
	for (const bool spectating : {true, false})
		pbd::test::practice_moment_fixture{}.later_match_start(spectating);
}

PBD_TEST(PbdSpectate, TheSetsNextGameWearsItsOwnCostumes)
{
	pbd::test::practice_moment_fixture{}.later_game_looks();
}

PBD_TEST(PbdSpectate, TheSetsNextSelectKeepsTheCharacterRule)
{
	pbd::test::practice_moment_fixture{}.later_game_select();
}

PBD_TEST(PbdReplayCarry, AStartAfterADrawnGameCountsTheDraw)
{
	pbd::test::practice_moment_fixture{}.start_after_draws();
}

PBD_TEST(PbdReplayRefusal, SyncFailureKeepsReasonWhenHostStopsFromItsNotice)
{
	pbd::test::practice_moment_fixture{}.sync_refusal_precedes_host_stop();
}

PBD_TEST(PbdReplayTakeover, RetryAndReturnOwnHeldButtonsUntilRelease)
{
	for (const u32 side : {1u, 2u})
		for (const u16 button : {u16{0x0040}, u16{0x0020}})
			for (const bool viewer : {false, true})
				pbd::test::practice_moment_fixture{}.replay_restore_release(side, button, viewer);
}

PBD_TEST(PbdPracticeMoment, L3LoadsUnlessMappedAndSelectR3StillLoads)
{
	for (const bool mapped : {false, true})
		for (const bool legacy : {false, true})
			pbd::test::practice_moment_fixture{}.practice_load_button(mapped, legacy);
}

PBD_TEST(PbdPracticePrecision, InternalMoveTimingKeepsMovementToast)
{
	pbd::test::practice_moment_fixture{}.precision_keeps_movement_toast();
}

PBD_TEST(PbdPractice, SidestepKeepsControlUntilRecovery)
{
	using pbd::practice::movement::reaction_input;
	for (const auto input : {reaction_input::sidestep_left, reaction_input::sidestep_right})
		pbd::test::practice_moment_fixture{}.step_after_block(input);
}

PBD_TEST(PbdPractice, ShortActionIntervalKeepsOtherTimings)
{
	pbd::test::practice_moment_fixture{}.action_intervals();
}

PBD_TEST(PbdPractice, MovePickerMarksOtherSlotsWithoutRestrictingThem)
{
	pbd::test::practice_moment_fixture{}.move_picker_feedback();
}

PBD_TEST(PbdPracticeMoment, OpeningConsumesOnceAndPublishesOnlyAfterSuccessfulWrite)
{
	pbd::test::practice_moment_fixture{}.opening_files();
}

PBD_TEST(PbdPracticeMoment, BoundariesBorrowOnlyTheLiveStoreAndCloseDrainsWrites)
{
	pbd::test::practice_moment_fixture{}.store_lifetime();
}

PBD_TEST(PbdPracticeWakeup, DefenseRecordingGetsP1UpWithoutChangingTheP2Take)
{
	pbd::test::practice_moment_fixture{}.wakeup();
}

PBD_TEST(PbdPracticeWakeup, RepeatedKnockdownsRetainEveryChoiceWithAndWithoutRestart)
{
	pbd::test::practice_moment_fixture{}.wakeup(true);
}
