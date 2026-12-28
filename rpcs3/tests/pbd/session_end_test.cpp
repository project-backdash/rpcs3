#ifdef _WIN32
#include <winsock2.h>
#endif

#include "pbd_test_directory.h"
#include "test_switches.h"
#include "peer_match_fixture.h"
#include "Emu/PBD/emulator/match/pbd_lobby_session.h"
#include "Emu/PBD/emulator/replay/pbd_takeover_restore_steps.h"
#include "Emu/PBD/core/peer/pbd_peer_auth.h"
#include "Emu/PBD/core/peer/pbd_peer_recovery.h"
#include "Emu/PBD/core/practice/pbd_practice_display_model.h"
#include "Emu/PBD/core/session/pbd_stop_request.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"
#include "Emu/emu_callbacks.h"

#include <fstream>
#include <functional>
#include <future>
#include <iterator>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

using namespace pbd;
using namespace pbd::session_runtime;
using pbd::test::check;
using pbd::test::peer_match_fixture;
using pbd::test::temporary_directory;

#ifdef _WIN32
// A failstop session parks its owner at the end until the host ends the process, so finalize() never runs there.
// The owner sends the end notice before it parks, spread in time and on both paths of the match; a later finalize()
// finds it sent.
PBD_TEST(PbdSessionEnd, AParkedOwnerSendsTheSessionEnd)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& match = session.match();
	WSADATA wsa{};
	check(::WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
	struct loopback
	{
		SOCKET sender = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP), receiver = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		SOCKET staged = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		~loopback()
		{
			for (const SOCKET open : {sender, receiver, staged})
				if (open != INVALID_SOCKET)
					::closesocket(open);
			::WSACleanup();
		}
	} sockets;
	check(sockets.sender != INVALID_SOCKET && sockets.receiver != INVALID_SOCKET && sockets.staged != INVALID_SOCKET);
	const auto bind_loopback = [](SOCKET socket)
	{
		sockaddr_in bound{};
		bound.sin_family = AF_INET;
		bound.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		int bound_len = static_cast<int>(sizeof(bound));
		check(::bind(socket, reinterpret_cast<const sockaddr*>(&bound), bound_len) == 0);
		check(::getsockname(socket, reinterpret_cast<sockaddr*>(&bound), &bound_len) == 0);
		return peer_endpoint::make_v4(bound.sin_addr.s_addr, bound.sin_port);
	};
	auto& link = match.peer.link;
	link.target.store(bind_loopback(sockets.receiver));
	link.socket_handle = static_cast<u64>(sockets.sender);
	// The fixture's teardown must not reach a socket this test closes.
	struct detach
	{
		u64& handle;
		~detach()
		{
			handle = ~u64{0};
		}
	} detached{link.socket_handle};
	// The other PC accepts a sequence once, so every copy that counts has its own.
	peer_auth::key secret{};
	secret[0] = 17;
	peer_auth::state other_pc;
	check(link.auth.install(secret, 0) && other_pc.install(secret, 1));
	const auto receive = [&](SOCKET socket, DWORD wait_ms) -> std::optional<peer_message::end_message>
	{
		check(::setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&wait_ms), static_cast<int>(sizeof(wait_ms))) == 0);
		std::array<u8, 256> datagram{};
		const int size = ::recv(socket, reinterpret_cast<char*>(datagram.data()), static_cast<int>(datagram.size()), 0);
		if (size <= 0)
			return std::nullopt;
		const auto opened = other_pc.receive(std::span<const u8>(datagram.data(), static_cast<usz>(size)));
		check(opened.has_value(), "the other PC refuses this copy");
		return peer_message::read_end(opened->payload, 1, 42);
	};

	match.peer.role = 0;
	match.peer.session = 42;
	engine.session.failstop = true;
	engine.callback.release();
	// A route that the launchers have staged and not committed yet.
	const peer_recovery::context identity{"session", "set", 42, link.auth.epoch()};
	link.recovery.configure(identity, link.target.load(), 1);
	check(link.recovery.apply({identity, 1, peer_recovery::operation::stage, 1}, bind_loopback(sockets.staged), {}, 1));
	session.runtime.finish(session_runtime::user_stopped);
	// The host's stop request lets the parked owner return, as the process would otherwise end around it.
	session.owner->state += cpu_flag::exit;
	const auto parked_at = session_runtime::session_clock::now();
	session.runtime.observe(*session.owner, session.pc);
	check(session_runtime::session_clock::now() - parked_at >= std::chrono::milliseconds(80), "one bad moment of the link loses every copy");
	check(engine.session.end_sent.load() && !engine.callback.inside());
	// finalize()'s own send, with the reason it would read later, adds nothing.
	session.send_session_end(session_runtime::emulation_stopped);
	for (const SOCKET path : {sockets.receiver, sockets.staged})
	{
		u32 copies = 0;
		for (DWORD wait_ms = 1000;; wait_ms = 100)
		{
			const auto end = receive(path, wait_ms);
			if (!end)
				break;
			check(end->role == 0 && end->reason == session_runtime::user_stopped, "every copy names the player's own stop");
			copies++;
		}
		check(copies > 1, "the other PC hears the end before the host ends the process");
	}
}
#endif

// The launcher closes the game as soon as it reads the end, which would cut off notices that are still going out.
PBD_TEST(PbdSessionEnd, TheEndIsRecordedOnlyAfterTheOtherPcWasTold)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	engine.status_directory = test.directory;
	engine.session.failstop = true;
	engine.callback.release();
	session.runtime.finish(session_runtime::user_stopped);
	auto writer = session.make_record_writer();
	const auto record = test.directory / "session-ended.json", rows = test.directory / "update-inputs.jsonl";
	check(engine.file.open(env::to_utf8(rows), fs::rewrite));
	// The owner sends its notices under this lock.
	std::unique_lock sending(session.match().peer.link.socket_mutex);
	engine.session.end_sent.store(true);
	std::promise<void> telling;
	writer.announce_end = [&, announce = writer.announce_end](u32 reason)
	{
		telling.set_value();
		announce(reason);
	};
	std::jthread publisher([&]
		{
			writer.run();
		});
	const bool reached = telling.get_future().wait_for(std::chrono::seconds(5)) == std::future_status::ready;
	std::this_thread::sleep_for(std::chrono::milliseconds(50));
	const bool early = std::filesystem::exists(record) || std::filesystem::file_size(rows) != 0;
	sending.unlock();
	publisher.join();
	check(reached, "the end was never announced");
	check(!early, "the end was recorded while the notices were still going out");
	engine.file.close();
	check(std::filesystem::exists(record) && std::filesystem::file_size(rows) != 0, "the end was not recorded");
}

PBD_TEST(PbdSessionEnd, QuitEligibilityPrecedesTheShutdownDrain)
{
	for (const bool window_close : {true, false})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto& engine = session.engine();
		auto& match = session.match();
		engine.session.failstop = true;
		engine.callback.release();
		// Hold the actual writer join past the peer-silence threshold after the abort stops reception.
		engine.writer = std::thread([&match]
			{
				while (!match.peer.rx.stop.load(std::memory_order_acquire))
					std::this_thread::sleep_for(std::chrono::milliseconds(1));
				std::this_thread::sleep_for(std::chrono::milliseconds(1200));
			});
		const auto heard = session_clock::now() - std::chrono::milliseconds(100);
		match.peer.link.last_valid_us.store(session_us(heard));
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
		session.runtime = thread_state::finished;
		check(session_clock::now() - heard > std::chrono::seconds(1));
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
		const auto now = session_us();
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
	for (const auto& [index, ended] : {std::pair{16u, false}, std::pair{17u, true}})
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
		engine.stop_file.name(flag);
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
		std::ofstream(flag) << "stop\n";
		engine.stop_file.look();
		if (ended)
			engine.session.pending_end = session_runtime::user_stopped;
		check(call.practice_controls_at(index) == session_runtime::replay_control_result::stopped, "Practice did not answer End");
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
