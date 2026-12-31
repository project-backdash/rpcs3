#include "pbd_test_directory.h"
#include "failing_allocations.h"
#include "local_fight_fixture.h"
#include "test_switches.h"
#include "peer_match_fixture.h"
#include "Emu/PBD/emulator/game/pbd_move_observer.h"
#include "Emu/PBD/emulator/rollback/pbd_confirmed_rows.h"
#include "Emu/PBD/emulator/match/pbd_lobby_session.h"
#include "Emu/PBD/emulator/peer/pbd_peer_receiver.h"
#include "Emu/PBD/emulator/replay/pbd_takeover_restore_steps.h"
#include "Emu/PBD/core/peer/pbd_peer_auth.h"
#include "Emu/PBD/core/display/pbd_game_overlay.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/peer/pbd_peer_recovery.h"
#include "Emu/PBD/core/practice/pbd_practice_display_model.h"
#include "Emu/PBD/core/practice/pbd_practice_presentation.h"
#include "Emu/PBD/core/session/pbd_stop_request.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"
#include "Emu/emu_callbacks.h"

#include <atomic>
#include <chrono>
#include <fstream>
#include <functional>
#include <future>
#include <iterator>
#include <latch>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

using namespace pbd;
using namespace pbd::session_runtime;
using pbd::test::check;
using pbd::test::peer_match_fixture;
using pbd::test::temporary_directory;

PBD_TEST(PbdSessionEnd, LosingHealthReportsStillRestoresLocalPresentation)
{
	pbd::test::local_fight_fixture session;
	auto& engine = session.engine();
	engine.checkpoint.capture_directory = session.directory.path;
	session.practice().dummy.enabled = true;
	engine.pacing.credits.store(5);
	session.runtime.finish(session_runtime::user_stopped);
	{
		const pbd::test::failing_allocations fail(256);
		session.runtime = thread_state::destroying_context;
	}
	check(session.finalized() && engine.pacing.credits.load() == 0);
	check(!std::filesystem::exists(session.directory.path / "audio-health.json"));
	check(!std::filesystem::exists(session.directory.path / "practice-dummy-health.json"));
}

PBD_TEST(PbdSessionEnd, ClearingPracticeNeedsNoMenuText)
{
	pbd::test::local_fight_fixture session;
	auto& engine = session.engine();
	engine.status_directory = engine.checkpoint.capture_directory = session.directory.path;
	engine.pacing.credits.store(5);
	g_pbd_takeover_anchor_live.store(true);
	const bool claimed = practice::input_claim().exchange(true);
	practice::snapshot view;
	view.active = view.native_menu = true;
	practice::publish(view);
	session.runtime.finish(session_runtime::user_stopped);
	{
		const pbd::test::failing_allocations fail;
		session.runtime = thread_state::destroying_context;
	}
	const bool released = !practice::input_claim().exchange(claimed);
	check(session.finalized() && released && !practice::load().active);
	check(!g_pbd_takeover_anchor_live.load() && !engine.pacing.credits.load() && engine.reason.load() == session_runtime::user_stopped);
	check(!std::filesystem::exists(session.directory.path / "session-input-policy.json"));
}

PBD_TEST(PbdSessionEnd, DismissingSelectionNeedsNoCopyOfThePanel)
{
	const auto saved = game_overlay::load();
	for (const bool loading : {true, false})
	{
		pbd::test::session_fixture session("selection-end", configuration::current());
		session.match().lobby.selection = std::make_unique<hidden_selection::driver>();
		game_overlay::snapshot panel;
		panel.visible = true;
		panel.selection_transition = loading;
		panel.title.assign(512, 'x');
		game_overlay::publish(panel);
		{
			const pbd::test::failing_allocations fail(256);
			session.runtime = thread_state::destroying_context;
		}
		const auto after = game_overlay::load();
		game_overlay::publish(saved);
		check(session.finalized() && !after.selection_transition && after.visible == !loading && after.title == panel.title);
	}
}

#if defined(_WIN32) || defined(__linux__)
// A failstop session parks its owner at the end until the host ends the process, so finalize() never runs there.
// The owner sends the end notice before it parks, spread in time and on both paths of the match; a later finalize()
// finds it sent.
PBD_TEST(PbdSessionEnd, LosingTheTraceFolderDisarmsOnlyTheRecorder)
{
	const temporary_directory directory;
	bool ready;
	{
		const pbd::test::failing_allocations fail;
		ready = move_observer::arm(directory.path.c_str());
	}
	check(!ready && !move_observer::armed());
	move_observer::begin_session("unarmed");
	check(!move_observer::recording());
}

PBD_TEST(PbdSessionEnd, AParkedOwnerSendsTheSessionEnd)
{
	u64 now = 1;
	struct delivery
	{
		peer_endpoint::endpoint to;
		u64 when;
		std::vector<u8> bytes;
	};
	std::vector<delivery> sent;
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& match = session.match();
	auto& link = match.peer.link;
	const auto active = peer_endpoint::make_v4(0x0100007f, 0x1234);
	const auto staged = peer_endpoint::make_v4(0x0100007f, 0x5678);
	link.target.store(active);
	link.end_time_us = [&]
	{
		return now;
	};
	link.wait_between_notices = [&](std::chrono::milliseconds duration)
	{
		now += std::chrono::duration_cast<std::chrono::microseconds>(duration).count();
	};
	link.end_transport = [&](std::span<const u8> bytes, const peer_endpoint::endpoint& to)
	{
		sent.push_back({to, now, {bytes.begin(), bytes.end()}});
	};
	// The other PC accepts a sequence once, so every copy that counts has its own.
	peer_auth::key secret{};
	secret[0] = 17;
	peer_auth::state other_pc;
	check(link.auth.install(secret, 0) && other_pc.install(secret, 1));
	match.peer.role = 0;
	match.peer.session = 42;
	engine.session.failstop = true;
	engine.callback.release();
	// A route that the launchers have staged and not committed yet.
	const peer_recovery::context identity{"session", "set", 42, link.auth.epoch()};
	link.recovery.configure(identity, link.target.load(), 1);
	check(link.recovery.apply({identity, 1, peer_recovery::operation::stage, 1}, staged, {}, 1));
	session.runtime.finish(session_runtime::user_stopped);
	// A move trace is being written; nothing but the parked owner can tell its writer that the session is over.
	move_observer::arm(test.directory.c_str());
	move_observer::begin_session("parked");
	check(move_observer::recording());
	// The host's stop request lets the parked owner return, as the process would otherwise end around it.
	session.owner->state += cpu_flag::exit;
	session.runtime.observe(*session.owner, session.pc);
	check(engine.session.end_sent.load() && !engine.callback.inside());
	const bool told = !move_observer::recording();
	move_observer::finish();
	// Its writer closes the file on a thread of its own, which the test's folder has to outlive.
	std::string result;
	for (u32 attempt = 0; attempt < 2000 && result.find("\"closed\":true") == std::string::npos; ++attempt)
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
		result = json::read_text(test.directory / "parked.rows.result.json").value.value_or("");
	}
	move_observer::arm({});
	check(told && result.find("\"closed\":true") != std::string::npos, "the parked session left its move trace open");
	check(sent.size() == 10);
	// finalize()'s own send, with the reason it would read later, adds nothing.
	session.send_session_end(session_runtime::emulation_stopped);
	check(sent.size() == 10);
	for (usz i = 0; i < sent.size(); ++i)
	{
		const auto& packet = sent[i];
		check(packet.to == (i % 2 ? staged : active));
		check(packet.when == 1 + (i / 2) * 25'000, "the notices did not span the whole resend window");
		const auto opened = other_pc.receive(packet.bytes);
		check(opened.has_value(), "the other PC refuses this copy");
		const auto end = peer_message::read_end(opened->payload, 1, 42);
		check(end && end->role == 0 && end->reason == session_runtime::user_stopped);
	}
}
#endif

PBD_TEST(PbdSessionEnd, AFailedUpdateLosesTheQueueButAFailedTickKeepsBothInputs)
{
	for (const bool updates_open : {false, true})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto& engine = session.engine();
		engine.status_directory = engine.checkpoint.capture_directory = test.directory;
		engine.prepare_trace();
		engine.checkpoint.tick = true;
		if (updates_open)
			check(engine.file.open(env::to_utf8(test.directory / "update-inputs.jsonl")));
		session.match().lobby.set.reset();
		for (u32 i = 0; i < 2; ++i)
			engine.rows.claim_sample(i).entry_seen = true;
		session.make_boundary().confirmed().publish_through(2);
		engine.callback.release();
		session.runtime.finish(session_runtime::user_stopped);
		auto writer = session.make_record_writer();
		writer.announce_end = [](u32) {};
		writer.run();
		const auto status = json::read_text(test.directory / "session-ended.json");
		check(status.value && status.value->find(updates_open ? "\"rawTraceDropped\":0" : "\"rawTraceDropped\":2") != std::string::npos);
		check(status.value->find(updates_open ? "\"rawTraceComplete\":true" : "\"rawTraceComplete\":false") != std::string::npos);
		check(writer.tick_failed == updates_open && engine.reason.load() == session_runtime::user_stopped);
	}
}

PBD_TEST(PbdSessionEnd, AFailedTickTraceCannotStopTheInputTraceAtRewind)
{
	for (const bool failed_before_rewind : {false, true})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto& engine = session.engine();
		engine.status_directory = engine.checkpoint.capture_directory = test.directory;
		engine.prepare_trace();
		engine.checkpoint.tick = true;
		check(engine.file.open(env::to_utf8(test.directory / "update-inputs.jsonl")));
		session.match().lobby.set.reset();
		engine.rows.claim_sample(0).entry_seen = failed_before_rewind;
		session.make_boundary().confirmed().publish_through(1);
		auto& takeover = session.playback().takeover;
		takeover.rewind_from = 1;
		takeover.rewind_request.store(1);
		engine.callback.release();
		session.runtime.finish(session_runtime::user_stopped);
		auto writer = session.make_record_writer();
		writer.announce_end = [](u32) {};
		writer.run();
		check(writer.tick_failed && !writer.output_bad && takeover.rewind_ack.load() == 1);
		check(engine.file.retained_steps() == 1 && engine.reason.load() == session_runtime::user_stopped);
	}
}

// The launcher closes the game as soon as it reads the end, which would cut off notices that are still going out.
PBD_TEST(PbdSessionEnd, TheEndIsRecordedOnlyAfterTheOtherPcWasTold)
{
	lobby_test_state::sample_document test;
	const auto record = test.directory / "session-ended.json", rows = test.directory / "update-inputs.jsonl";
	bool told = false, early = false;
#if defined(_WIN32) || defined(__linux__)
	unsigned copies = 0;
	bool unlocked = false;
#endif
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	engine.status_directory = test.directory;
	engine.checkpoint.capture_directory = test.directory;
	engine.session.failstop = true;
	engine.callback.release();
	session.runtime.finish(session_runtime::user_stopped);
	auto writer = session.make_record_writer();
	check(engine.file.open(env::to_utf8(rows), fs::rewrite));
	// Sample the files from inside the synchronous announcement, before control returns to the writer.
#if defined(_WIN32) || defined(__linux__)
	auto& link = session.match().peer.link;
	peer_auth::key secret{};
	secret[0] = 19;
	check(link.auth.install(secret, 0));
	link.wait_between_notices = [](std::chrono::milliseconds) {};
	link.end_transport = [&](std::span<const u8>, const peer_endpoint::endpoint&)
	{
		// Even after end_sent is set, another caller must wait for the last send under the socket lock.
		if (!copies++)
			std::thread([&]
				{
					if (std::unique_lock probe(link.socket_mutex, std::try_to_lock); probe)
						unlocked = true;
				})
				.join();
		early |= std::filesystem::exists(record) || std::filesystem::file_size(rows) != 0;
	};
#endif
	writer.announce_end = [&, announce = writer.announce_end](u32 reason)
	{
		early = std::filesystem::exists(record) || std::filesystem::file_size(rows) != 0;
		announce(reason);
		told = true;
	};
	writer.run();
#if defined(_WIN32) || defined(__linux__)
	check(copies == 5 && !unlocked);
#endif
	check(told && !early, "the end was recorded before the peer announcement");
	engine.file.close();
	check(std::filesystem::exists(record) && std::filesystem::file_size(rows) != 0, "the end was not recorded");
}

PBD_TEST(PbdSessionEnd, FailedReturnWatcherLaunchLeavesTheActiveGameAlone)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& lobby = session.match().lobby;
	struct request
	{
		request() = default;
		request(const request&)
		{
			throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
		}
	};
	check(!lobby.start_return_watch([](std::stop_token, const request&) {}, request{}));
	check(!lobby.return_watch.joinable() && !lobby.return_stop.stop_requested());
	check(session.engine().callback.inside() && !session.engine().session.pending_end);
}

PBD_TEST(PbdSessionEnd, AbortReachesAReturnWatcherInstalledByAnActiveCallback)
{
	for (const bool abort_first : {true, false})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto& lobby = session.match().lobby;
		std::latch installed{1};
		bool stopped = false;
		if (abort_first)
			session.runtime = thread_state::aborting;
		lobby.start_return_watch([&](std::stop_token stop)
			{
				installed.wait();
				stopped = stop.stop_requested();
			});
		if (!abort_first)
			session.runtime = thread_state::aborting;
		installed.count_down();
		lobby.return_watch.join();
		check(stopped && session.engine().callback.inside(), "activation lost the stop issued during the callback");
	}
}

PBD_TEST(PbdSessionEnd, SettingsOwnsTheClosingChordUntilRelease)
{
	struct restore_claim
	{
		bool saved = settings_menu::claim().exchange(false);
		~restore_claim()
		{
			settings_menu::claim().store(saved);
		}
	} restore;
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto call = session.make_boundary();
	auto& state = session.engine().session;
	constexpr u16 chord = pad_bits::start | pad_bits::select;
	u32 source = 0;
	const auto sample = [&](u16 word)
	{
		check(!call.peer().filter_local_sample(word, source++));
	};
	sample(chord);
	check(state.leave_hold == 1);
	settings_menu::claim().store(true);
	for (u32 i = 0; i < session_leave_hold_ticks; ++i)
		sample(chord);
	check(!state.leave_hold && state.pending_end == session_runtime::collecting);
	sample(0);
	settings_menu::claim().store(false);
	for (u32 i = 1; i < session_leave_hold_ticks; ++i)
		sample(chord);
	check(state.pending_end == session_runtime::collecting);
	sample(chord);
	check(state.pending_end == session_runtime::user_stopped);
}

PBD_TEST(PbdSessionEnd, TheLeaveReachesDiskBeforeEitherEndRecord)
{
	for (const bool chord : {false, true})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto& engine = session.engine();
		auto& match = session.match();
		engine.session.failstop = true;
		engine.checkpoint.capture_directory = engine.status_directory = test.directory;
		const auto trace = test.directory / "update-inputs.jsonl", ended = test.directory / "session-ended.json";
		check(engine.file.open(env::to_utf8(trace), fs::rewrite));
		match.peer.link.end_time_us = []
		{
			return 2'000'000;
		};
		match.peer.link.last_valid_us.store(1'950'000);
		if (chord)
			engine.session.pending_end = session_runtime::user_stopped;
		session.runtime.finish(session_runtime::user_stopped);
		match.peer.link.stop_noticed.store(true);
		session.runtime.finish(session_runtime::emulation_stopped);
		engine.callback.release();
		auto writer = session.make_record_writer();
		writer.announce_end = [&, announce = writer.announce_end](u32 reason)
		{
			announce(reason);
			check(!std::filesystem::exists(ended) && !std::filesystem::file_size(trace));
			const auto event = test.read(1);
			check(json::is(event.find("action"), "leave_seat"));
			check(json::is(event.find("cause"), chord ? "start_select" : "stop_request"));
		};
		writer.run();
		check(std::filesystem::exists(ended) && !session.finalized());
		session.runtime = thread_state::destroying_context;
		check(match.lobby.channel->last_event() == 1);
	}
}

namespace
{
	// Hold the writer in its first summary. Give the watch exactly one look after creating STOP.
	struct stalled_output
	{
		peer_match_fixture& session;
		record_writer& writer;
		std::latch writing{1}, ready{1}, polled{1}, owner_left{1}, release{1};
		std::promise<void> watch_exit;
		bool started = false;
		inline static bool timer_started = false;
		void (*saved_starter)() = stop_request::watch_starter().load();
		std::jthread records;

		void start(bool refuse = false)
		{
			timer_started = false;
			stop_request::watch_starter().store(+[]
				{
					timer_started = true;
				});
			writer.drain_summaries = [&](bool)
			{
				if (!writing.try_wait())
					writing.count_down();
				release.wait();
			};
			records = std::jthread([&, refuse]
				{
					writer.run([&]
						{
							if (!polled.try_wait())
								polled.count_down();
							owner_left.wait();
						},
						[&, refuse](auto follow)
						{
							if (refuse)
								throw std::bad_alloc{};
							std::jthread watch([&, follow = std::move(follow)](std::stop_token stop)
								{
									ready.wait();
									follow(stop);
									watch_exit.set_value_at_thread_exit();
								});
							started = true;
							return watch;
						});
				});
			writing.wait();
			check(started != refuse && timer_started == refuse, "unexpected watch launch result");
		}

		void request(const std::filesystem::path& flag)
		{
			std::ofstream(flag) << "stop\n";
			ready.count_down();
			if (started)
				polled.wait();
			else
				check(stop_request::watch_step(false, false) == stop_request::watch_action::wait);
			check(session.engine().stop_file.written(), "the watch missed STOP while output was blocked");
		}

		void leave()
		{
			check(session.engine().reason.load() != collecting, "STOP did not end the session");
			session.engine().callback.release();
			owner_left.count_down();
			if (started)
				watch_exit.get_future().wait();
		}

		void resume()
		{
			release.count_down();
			records.join();
		}

		~stalled_output()
		{
			stop_request::watch_starter().store(saved_starter);
			if (!records.joinable())
				return;
			if (session.engine().reason.load() == collecting)
				session.runtime.finish(emulation_stopped);
			session.engine().callback.release();
			if (!ready.try_wait())
				ready.count_down();
			if (!owner_left.try_wait())
				owner_left.count_down();
			resume();
		}
	};
} // namespace

PBD_TEST(PbdSessionEnd, TheStopWatchDeliversALiveLeaveWhileTheWriterIsBlocked)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& match = session.match();
	engine.session.failstop = true;
	engine.checkpoint.capture_directory = engine.status_directory = test.directory;
	match.peer.link.end_time_us = []
	{
		return 2'000'000;
	};
	match.peer.link.last_valid_us.store(1'950'000);
	const auto flag = test.directory / "STOP.flag";
	engine.stop_file.name(flag);
	auto writer = session.make_record_writer();
	stalled_output output{session, writer};
	output.start();
	output.request(flag);
	session.make_boundary().end_after(0);
	const bool early = match.lobby.leave_decided.load();
	output.leave();
	const auto events = match.lobby.channel->last_event();
	const bool on_disk = std::filesystem::exists(test.directory / "set-event-1.json");
	output.resume();
	check(!early && events == 1 && on_disk);
	check(json::is(test.read(1).find("action"), "leave_seat"));
	session.runtime = thread_state::destroying_context;
	check(match.lobby.channel->last_event() == 1);
}

PBD_TEST(PbdSessionEnd, QuitEligibilityPrecedesTheShutdownDrain)
{
	for (const bool window_close : {true, false})
	{
		std::atomic<u64> now{2'000'000};
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto& engine = session.engine();
		auto& match = session.match();
		engine.session.failstop = true;
		engine.callback.release();
		// Advance the supplied clock during the writer drain, after the abort has taken its snapshot.
		match.peer.link.end_time_us = [&]
		{
			return now.load();
		};
		const u64 heard = now.load() - 100'000;
		match.peer.link.last_valid_us.store(heard);
		session_mode::detail::window.closed_by_player.store(window_close);
		if (!window_close)
		{
			engine.session.pending_end = session_runtime::user_stopped;
			session.runtime.finish(session_runtime::user_stopped);
		}
		session.runtime = thread_state::aborting;
		check(match.peer.rx.stop.load() && !engine.active.load() && !session.finalized());
		check(match.lobby.channel->last_event() == 0 && !match.lobby.leave_decided.load());
		// Facts arriving after the quit must not reclassify its cause or connection eligibility.
		match.peer.link.stop_noticed.store(true);
		session_mode::detail::window.closed_by_player.store(!window_close);
		engine.writer = std::thread([&]
			{
				now.fetch_add(1'200'000);
			});
		session.runtime = thread_state::finished;
		check(now.load() - heard > lobby_set::leave_peer_silence_us);
		check(match.lobby.end.now_us == 2'000'000 && match.lobby.end.peer_heard_us == heard);
		check(match.lobby.channel->last_event() == 0 && !match.lobby.leave_decided.load());
		session.runtime = thread_state::destroying_context;
		check(match.lobby.channel->last_event() == 1 && match.lobby.leave_decided.load());
		check(engine.reason.load() == (window_close ? session_runtime::emulation_stopped : session_runtime::user_stopped));
		session.runtime = thread_state::destroying_context;
		check(match.lobby.channel->last_event() == 1);
		const auto event = test.read(1);
		check(json::is(event.find("type"), "leave"));
		check(json::is(event.find("action"), "leave_seat"));
		check(json::is(event.find("cause"), window_close ? "window_closed" : "start_select"));
	}
}

PBD_TEST(PbdSessionEnd, ShutdownPreservesNeutralEndDecisions)
{
	enum class quit_control
	{
		silent,
		peer_end,
		guard,
		invalidation,
		lobby_end,
		waiting
	};
	for (const auto control : {quit_control::silent, quit_control::peer_end, quit_control::guard, quit_control::invalidation,
			 quit_control::lobby_end, quit_control::waiting})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto& engine = session.engine();
		auto& match = session.match();
		engine.session.failstop = true;
		constexpr u64 now = 3'000'000;
		match.peer.link.end_time_us = []
		{
			return now;
		};
		match.peer.link.last_valid_us.store(now - (control == quit_control::silent ? 2'000'000 : 100'000));
		match.peer.link.stop_noticed.store(control == quit_control::peer_end);
		session_mode::detail::window.closed_by_player.store(false);
		u32 reason = session_runtime::user_stopped;
		if (control == quit_control::guard || control == quit_control::invalidation || control == quit_control::lobby_end)
		{
			reason = control == quit_control::guard        ? session_runtime::guard_failed :
			         control == quit_control::invalidation ? session_runtime::hook_invalidated :
			                                                 session_runtime::lobby_set_ended;
			session.runtime.finish(reason);
		}
		else if (control == quit_control::waiting)
		{
			auto call = session.make_boundary();
			call.lobby().leave_session_wait(1);
		}
		session.runtime.finish(session_runtime::user_stopped);
		// A late packet or a later window close cannot replace the first termination decision.
		match.peer.link.last_valid_us.store(now);
		match.peer.link.stop_noticed.store(false);
		session_mode::note_window_closed();
		engine.callback.release();
		session.runtime = thread_state::aborting;
		session.runtime = thread_state::finished;
		session.runtime = thread_state::destroying_context;
		session.runtime = thread_state::destroying_context;
		check(engine.reason.load() == reason && match.lobby.leave_decided.load());
		check(match.lobby.channel->last_event() == (control == quit_control::waiting ? 1 : 0));
		if (control == quit_control::waiting)
			check(json::is(test.read(1).find("action"), "peer_wait"));
	}
}

PBD_TEST(PbdSessionEnd, AFailedHealthCopyStillAllowsInputAndAnOrderlyStop)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	engine.checkpoint.capture_directory = engine.status_directory = test.directory;
	auto writer = session.make_record_writer();
	writer.data.settings.quiet = true;
	unsigned copies = 0;
	writer.capture_health = [&](const peer_recovery::state& network)
	{
		if (!copies++)
			throw std::bad_alloc{};
		return network.try_get();
	};
	bool played = false;
	writer.drain_summaries = [&](bool)
	{
		if (played)
			return;
		check(engine.active.load() && engine.reason.load() == session_runtime::collecting);
		auto call = session.make_boundary();
		check(call.peer().filter_local_sample(pad_bits::start, 0) == pad_bits::start);
		played = true;
		session.runtime.finish(session_runtime::user_stopped);
		engine.callback.release();
	};
	writer.run();
	check(played && copies == 2 && writer.health_sequence == 1);
	const auto ended = json::read_text(test.directory / "session-ended.json");
	check(ended.value && ended.value->find("user_stopped") != std::string::npos);
}

PBD_TEST(PbdSessionEnd, AFailedWatchAllocationLeavesInputAndInlineStopPollingActive)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	engine.checkpoint.capture_directory = engine.status_directory = test.directory;
	const auto flag = test.directory / "STOP.flag";
	engine.stop_file.name(flag);
	auto writer = session.make_record_writer();
	writer.data.settings.quiet = true;
	bool played = false;
	writer.drain_summaries = [&](auto...)
	{
		if (played)
			return;
		check(engine.active.load() && engine.reason.load() == session_runtime::collecting);
		check(session.make_boundary().peer().filter_local_sample(pad_bits::start, 0) == pad_bits::start);
		check(engine.stop_file.written());
		played = true;
		session.runtime.finish(session_runtime::user_stopped);
		engine.callback.release();
	};
	std::ofstream(flag) << "stop\n";
	writer.stop_next_ns = ~u64{0};
	writer.run([] {}, [&](auto) -> std::jthread
		{
			writer.stop_next_ns = 0;
			throw std::bad_alloc{};
		});
	check(played && engine.reason.load() == session_runtime::user_stopped);
}

namespace
{
	// A fight the stall watch can judge: in battle, outside the boundary call since `left_ns`, the other PC heard just
	// now. The watch reads every fact itself, at the clock given here.
	struct watched_fight
	{
		peer_match_fixture& session;
		record_writer& writer;
		u64 now_ns = 0;

		void check_stall()
		{
			writer.check_stall(now_ns, now_ns / 1000);
		}

		// Quiet time from the last observation up to `until_ns`, seen as often as the watch looks.
		void wait_until(u64 until_ns)
		{
			while (now_ns < until_ns)
			{
				now_ns = std::min<u64>(now_ns + 500'000'000, until_ns);
				writer.stall_quiet.observe(false, false, false, now_ns);
			}
			session.match().peer.link.watched_valid_us.store(now_ns / 1000);
		}
	};

	watched_fight watch_fight(peer_match_fixture& session, record_writer& writer)
	{
		session.engine().rows.published_battle.store(true);
		writer.data.settings.session_enabled = true;
		session.engine().callback.leave(101);
		return {session, writer};
	}
} // namespace

PBD_TEST(PbdSessionEnd, OnlyAStallStillCurrentAtRenameCanStopPlay)
{
	enum class change
	{
		session_ending,
		boundary,
		peer_silent
	};
	for (const auto what : {change::session_ending, change::boundary, change::peer_silent})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto& engine = session.engine();
		engine.checkpoint.capture_directory = test.directory;
		auto& link = session.match().peer.link;
		const auto file = test.directory / "session-peer-stop.json";
		auto& callback = engine.callback;
		auto writer = session.make_record_writer();
		auto fight = watch_fight(session, writer);
		fight.wait_until(62'000'000'101);
		const auto stop = writer.stall_stop;
		bool staged = false;
		writer.stall_stop = [&](u64 ms, const std::function<bool()>& current)
		{
			return stop(ms, [&]
				{
					staged = true;
					check(!std::filesystem::exists(file) && current());
					if (what == change::session_ending)
						engine.reason.store(session_runtime::user_stopped);
					else if (what == change::boundary)
					{
						callback.enter();
						callback.entered_at(62'000'000'102);
						callback.leave(62'000'000'103);
					}
					else
						link.watched_valid_us.store(0);
					return current();
				});
		};
		fight.check_stall();
		check(staged && !writer.stall_stopped && !link.stop_noticed && !link.stop_recorded && !link.stop_failure_logged);
		check(!std::filesystem::exists(file));
		if (what != change::boundary)
			continue;
		writer.stall_stop = stop;
		// The other player must not wait for a game that has given up.
		u32 told = 0;
		link.end_transport = [&](std::span<const u8>, const peer_endpoint::endpoint&)
		{
			++told;
		};
		link.wait_between_notices = [](std::chrono::milliseconds) {};
		engine.session.failstop = true;
		peer_auth::key secret{};
		secret[0] = 17;
		check(link.auth.install(secret, session.match().peer.role));
		fight.wait_until(callback.last_ns() + 60'000'000'000);
		fight.check_stall();
		callback.leave(fight.now_ns + 1);
		check(writer.stall_stopped && link.stop_noticed && link.stop_recorded);
		check(told == 5 && engine.session.end_sent.load());
		const auto text = json::read_text(file);
		check(text.value && text.value->find("game_stall_timeout") != std::string::npos);
	}
}

PBD_TEST(PbdSessionEnd, ACallbackDuringTheFreezeReportInvalidatesTheStall)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& callback = session.engine().callback;
	auto writer = session.make_record_writer();
	auto fight = watch_fight(session, writer);
	std::vector<u64> stops;
	writer.stall_stop = [&](u64 ms, const auto&)
	{
		stops.push_back(ms);
		return true;
	};
	fight.wait_until(62'000'000'101);
	callback.enter();
	fight.check_stall();
	check(stops.empty());
	callback.entered_at(60'000'000'000);
	callback.leave(61'000'000'000);
	fight.check_stall();
	check(stops.empty());
	fight.wait_until(callback.last_ns() + 60'000'000'000);
	fight.check_stall();
	fight.check_stall();
	check(stops == std::vector<u64>{60'000});
}

// Practice and every other session without a peer: no configuration names the launcher's STOP file to its readers, so
// the first live boundary does when it takes STOP from the boot watch. The player's End then ends play as the
// player's stop, with the records written as after any other end.
PBD_TEST(PbdSessionEnd, ASessionWithoutAPeerEndsOnTheLaunchersStop)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& match = session.match();
	auto& playback = session.playback();
	engine.rows.inputs.resize(64);
	engine.rows.extend(playback.match_replay.requested);
	match.lobby.set.reset();
	match.peer.enabled = false;
	const auto flag = test.directory / "STOP.flag";
	const pbd::test::test_switches switches{{"PBD_STOP_FILE", env::to_utf8(flag)}};
	{
		const stop_request::boot_scope booting{true};
	}
	auto call = session.make_boundary();
	call.take_stop_request();
	check(engine.stop_handed_over && engine.stop_file.named(), "the session's readers have no STOP file to read");
	check(stop_request::watch_step(false, false) == stop_request::watch_action::retire,
		"the boot watch still answers STOP during play");
	// The writer runs already when the first live boundary names the file.
	auto writer = session.make_record_writer();
	writer.look_for_stop();
	constexpr u32 index = 16;
	auto& row = engine.rows.claim_sample(index);
	row.completed = true;
	engine.rows.published.store(index);
	call.complete_live_row(index, row);
	check(engine.active.load(), "play ended before the player asked");
	std::ofstream(flag) << "stop\n";
	writer.stop_next_ns = 0;
	writer.look_for_stop();
	engine.rows.published.store(index + 16);
	auto& next = engine.rows.claim_sample(index + 16);
	next.completed = true;
	call.complete_live_row(index + 16, next);
	check(!engine.active.load() && engine.reason.load() == session_runtime::user_stopped,
		"End did not end play as the player's stop");
}

// Practice answers the launcher's End as Exit Practice answers the player: the player's stop, then the game closed from
// the main thread. Ending only the session would leave the game running until the launcher killed it. `ended`: the
// paused controls already saw STOP on an update the other readers skip.
PBD_TEST(PbdSessionEnd, PracticeEndsOnTheLaunchersStopAsExitPracticeDoes)
{
	for (const auto& [index, ended, refuse] : {std::tuple{16u, false, false}, std::tuple{17u, true, false}, std::tuple{16u, false, true}})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto& engine = session.engine();
		auto& match = session.match();
		auto& playback = session.playback();
		auto& practice = session.practice();
		engine.rows.inputs.resize(64);
		engine.rows.extend(playback.match_replay.requested);
		match.lobby.set.reset();
		match.peer.enabled = false;
		practice.enabled = true;
		const auto flag = test.directory / "STOP.flag";
		const pbd::test::test_switches switches{{"PBD_STOP_FILE", env::to_utf8(flag)}};
		{
			const stop_request::boot_scope booting{true};
		}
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
		auto call = session.make_boundary();
		// Hold a diagnostic sink across the STOP and the owner's close request. Advance the next poll by hand.
		engine.checkpoint.capture_directory = test.directory;
		auto writer = session.make_record_writer();
		stalled_output output{session, writer};
		output.start(refuse);
		// The owner can name the file after the writer is already blocked.
		call.take_stop_request();
		check(engine.stop_file.named());
		output.request(flag);
		if (ended)
			engine.session.pending_end = session_runtime::user_stopped;
		const auto result = call.practice_controls_at(index);
		const bool closed = main_thread.size() == 1;
		output.leave();
		output.resume();
		check(stop_request::watch_step(false, false) == stop_request::watch_action::retire);
		check(result == session_runtime::replay_control_result::stopped && closed, "Practice did not answer End while output was stalled");
		check(engine.session.pending_end == session_runtime::user_stopped && engine.reason.load() == session_runtime::user_stopped &&
				  !engine.active.load(),
			"End did not end Practice as the player's stop");
		check(main_thread.size() == 1, "End left the Practice game running");
	}
}

// A restore that failed after it wrote to the game leaves its reason, and the boundary ends the run with it. Nothing
// about the online match changes.
PBD_TEST(PbdSessionEnd, AFailedRestoreEndsTheRunWithItsReason)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& match = session.match();
	auto& playback = session.playback();
	auto call = session.make_boundary();
	check(!call.end_failed_restore() && engine.active.load(), "a run without a failed restore ended");
	playback.replay.paused = true;
	session_runtime::takeover_restore_steps restore{call.replays(), playback.takeover.keyframe, {},
		replay_takeover::action::again, replay_takeover::owner::left, 9};
	check(!restore.refuse(replay_takeover::refusal::restore_write_failed));
	restore.stop_failed_restore();
	check(engine.active.load() && engine.reason.load() == session_runtime::collecting, "the restore ended the run itself");
	check(!playback.replay.paused, "a paused replay would never reach its end");
	check(call.end_failed_restore());
	check(!engine.active.load() && engine.reason.load() == session_runtime::guard_failed);
	check(std::string_view(engine.guard_failure.load()) == "restore_write_failed", "the run's end lost the restore's reason");
	check(!match.peer.fault, "a replay's restore wrote to the online match");
}

#if defined(_WIN32) || defined(__linux__)
PBD_TEST(PbdSessionEnd, OnlyAPublishedTimeoutSurvivesRecoveryBeforeALiveQuit)
{
	for (const bool published : {false, true})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto& engine = session.engine();
		auto& peer = session.match().peer;
		engine.session.failstop = true;
		const auto directory = published ? test.directory : test.directory / "missing";
		session_runtime::peer_receiver receiver{peer.link, peer.rx, 1, 77, directory, pbd::socket::invalid, true};
		peer_auth::key secret{};
		secret[0] = 19;
		check(peer.link.auth.install(secret, 1));
		const auto epoch = peer.link.auth.epoch();
		receiver.key_epoch = epoch;
		auto& recovery = peer.link.recovery;
		recovery.configure({"session", "set", 77, epoch}, {peer_endpoint::family::v4, {10, 0, 0, 2}, 0x1234}, 1000);
		recovery.sent(epoch, 1000);
		peer.link.heard(1000);
		recovery.received(epoch, 1000);
		check(!receiver.timeout_at(501'000));
		constexpr u64 expired = 90'501'000;
		const auto timeout = receiver.timeout_at(expired);
		check(timeout && std::string_view(timeout) == "peer_recovery_timeout");
		receiver.peer_notice(expired, nullptr, timeout);
		check(peer.link.stop_recorded.load() == published && peer.link.stop_failure_logged.load() != published);
		peer.link.heard(expired + 1);
		recovery.received(epoch, expired + 1, 1000);
		check(!receiver.timeout_at(expired + 2));
		peer.link.end_time_us = []
		{
			return expired + 3;
		};
		session.runtime.finish(session_runtime::user_stopped);
		engine.callback.release();
		session.runtime = thread_state::destroying_context;
		check(session.match().lobby.channel->last_event() == (published ? 0 : 1));
		if (!published)
			check(json::is(test.read(1).find("action"), "leave_seat"));
	}
}

PBD_TEST(PbdSessionEnd, TheFirstEndSurvivesAnUnwritableDirectoryAndNoMoreTraffic)
{
	const temporary_directory folder;
	const auto directory = folder.path / "late";
	const auto record = directory / "session-peer-stop.json";
	auto match = std::make_unique<session_runtime::peer_match>();
	auto& peer = match->peer;
	session_runtime::peer_receiver receiver{peer.link, peer.rx, 1, 77, directory, pbd::socket::invalid, true};
	peer.link.heard(9);
	for (u32 i = 0; i < 5; ++i)
	{
		const peer_message::end_message end{0, 77, 3 + i, 42 + i};
		receiver.peer_notice(1'000'000 + i * 25'000, &end);
		check(peer.link.stop_noticed.load() && peer.link.stop_failure_logged.load() && !peer.link.stop_recorded.load());
		peer.link.heard(10 + i);
	}
	check(std::filesystem::create_directory(directory));
	receiver.peer_notice(1'100'001);
	check(!std::filesystem::exists(record), "a failed file was retried on every pass");
	receiver.peer_notice(1'200'000);
	check(peer.link.stop_recorded.load() && !receiver.pending_end);
	check(json::read_text(record).value ==
		  R"({"schema":1,"reason":"peer_session_ended","peer_role":0,"session":77,"remote_reason":3,"remote_tick":42,"last_valid_receive_us":9})"
		  "\n");
}
#endif

PBD_TEST(PbdSessionEnd, AReaderOfAnEarlierRecordNeverSeesTheNewOneHalfWritten)
{
	const temporary_directory folder;
	const auto record = folder.path / "session-peer-stop.json", reader = folder.path / "reader.json";
	std::ofstream(record) << "earlier";
	// A second name for the earlier file: it follows every change made to that file in place.
	std::filesystem::create_hard_link(record, reader);
	const auto text = [](const std::filesystem::path& file)
	{
		return json::read_text(file).value;
	};

	auto match = std::make_unique<session_runtime::peer_match>();
	auto& peer = match->peer;
	peer.role = 1;
	peer.session = 77;
	check(session_runtime::write_peer_stop(peer.link, peer.role, peer.session, folder.path, "remote_silent", 3, 42, 9));
	check(text(reader) == "earlier", "the record was written over a file that may be open for reading");
	const std::string expected =
		R"({"schema":1,"reason":"remote_silent","peer_role":0,"session":77,"remote_reason":3,"remote_tick":42,"last_valid_receive_us":9})"
		"\n";
	check(text(record) == expected);
	// The first record stands, and its temporary file is gone.
	check(!session_runtime::write_peer_stop(peer.link, peer.role, peer.session, folder.path, "remote_ended", 4, 43, 10));
	check(text(record) == expected);
	check(std::distance(std::filesystem::directory_iterator(folder.path), std::filesystem::directory_iterator{}) == 2);
}
