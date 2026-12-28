#include "peer_match_fixture.h"
#include "Emu/PBD/emulator/match/pbd_lobby_session.h"
#include "Emu/PBD/emulator/peer/pbd_peer_boundary_steps.h"
#include "Emu/PBD/emulator/rollback/pbd_rollback_tick_dispatch.h"
#include "Emu/PBD/emulator/session/pbd_segment_agreement.h"
#include "Emu/PBD/core/peer/pbd_peer_recovery.h"
#include "Emu/PBD/core/session/pbd_session_wait.h"

#include <atomic>
#include <fstream>
#include <stop_token>
#include <string_view>

using namespace pbd;
using namespace pbd::session_runtime;
using pbd::test::check;
using pbd::test::peer_match_fixture;
using pbd::test::running_ppu;

namespace
{
	using wait_step = bool (*)(session_runtime::boundary&);

	bool wait_for_start(session_runtime::boundary& call)
	{
		return call.segments().wait_start_digest(0);
	}
	bool wait_for_input(session_runtime::boundary& call)
	{
		session_runtime::tick_dispatch tick{call, 1, call.engine.rows.claim_sample(1)};
		bool correction = false;
		return tick.peer_boundary(correction) && !correction;
	}
	bool wait_at_the_segment_barrier(session_runtime::boundary& call)
	{
		return !call.segments().wait_peer_segment(1, 1);
	}
	bool wait_at_the_exit_gate(session_runtime::boundary& call)
	{
		return call.segments().wait_exit_gate(1, 1, 0);
	}

	// The launcher writes the stop file while this PC waits and ends the process 2 s later. The wait must end as the player's
	// stop long before that, so the end notice reaches the other PC instead of leaving it to its silence watch.
	void check_stop_during(wait_step wait)
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto timeout = session.deadline();
		auto& engine = session.engine();
		const auto stop = test.directory / "session.stop";
		engine.stop_file.name(stop);
		// Written once the wait holds the game, which it says by giving up the guest thread's share of the memory lock.
		session_clock::time_point written{};
		std::jthread launcher([&]
			{
				const auto give_up = session_clock::now() + std::chrono::milliseconds(1500);
				while (!(session.owner->state & cpu_flag::memory) && session_clock::now() < give_up)
					std::this_thread::yield();
				{
					std::ofstream file(stop, std::ios::binary);
					file << "stop";
				}
				written = session_clock::now();
				engine.stop_file.look();
			});
		const running_ppu guest{*session.owner};
		auto call = session.make_boundary();
		const bool ended = wait(call);
		const auto seen = session_clock::now();
		launcher.join();
		check(ended && engine.reason.load() == session_runtime::user_stopped && !engine.active.load(), "the wait ends as the player's stop");
		check(seen - written < std::chrono::milliseconds(500), "the stop is taken long before the launcher ends the process");
		check(guest.has_share(), "the wait went on into the session without the game's share of the memory lock");
	}
} // namespace

PBD_TEST(PbdPeerWait, ProtectedWaitsHonorTheLobbyEnding)
{
	for (const wait_step wait : {&wait_for_start, &wait_for_input, &wait_at_the_exit_gate})
	{
		lobby_test_state::sample_document test;
		{
			std::ofstream file(test.directory / "set-command-1.json", std::ios::binary);
			file << R"({"schema":"pbd-set-contract-1","serial":1,"sessionId":"session-test","setId":"set-test","type":"end_set","reason":"left"})";
			check(file.good());
		}
		peer_match_fixture session(test.directory);
		auto timeout = session.deadline();
		auto& engine = session.engine();
		auto& match = session.match();
		auto call = session.make_boundary();
		check(wait(call));
		// Each wait returns to its caller, which ends the callback once.
		check(engine.callback.inside() && engine.boundary_slot.read().sequence == 0);
		engine.end_callback();
		check(!engine.active.load() && engine.reason.load() == session_runtime::lobby_set_ended);
		check(!engine.callback.inside() && engine.boundary_slot.read().sequence == 1 && engine.callback.last_ns());
		check(match.lobby.channel->last_command() == 1 && match.lobby.channel->last_event() == 1);
		check(!match.lobby.set->complete() && !match.lobby.set->sealed_game());
		check(!match.lobby.leave_decided.load() && !match.peer.fault);
		check(engine.next_index == 0 && engine.stage == 0 && !engine.rows.sample_at(0).completed && !engine.rows.sample_at(1).completed);
		check(json::is(test.read(1).find("type"), "command_applied"));
	}
}

PBD_TEST(PbdPeerWait, AStopDuringTheStartWaitEndsTheSessionBeforeTheLauncherEndsTheGame)
{
	check_stop_during(wait_for_start);
}

PBD_TEST(PbdPeerWait, AStopDuringAnInputHoldEndsTheSessionBeforeTheLauncherEndsTheGame)
{
	check_stop_during(wait_for_input);
}

PBD_TEST(PbdPeerWait, AStopAtTheSegmentBarrierEndsTheSessionBeforeTheLauncherEndsTheGame)
{
	check_stop_during(wait_at_the_segment_barrier);
}

PBD_TEST(PbdPeerWait, AStopAtTheExitGateEndsTheSessionBeforeTheLauncherEndsTheGame)
{
	check_stop_during(wait_at_the_exit_gate);
}

PBD_TEST(PbdPeerWait, StartWaitPreservesReadinessFaultAndCallbackOwnership)
{
	enum class start_control
	{
		ready,
		fault,
		stop,
		recovery
	};
	for (const auto control : {start_control::ready, start_control::fault, start_control::stop, start_control::recovery})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto timeout = session.deadline();
		auto& engine = session.engine();
		auto& match = session.match();
		auto call = session.make_boundary();
		if (control == start_control::ready)
		{
			auto& digests = engine.session.digests;
			digests.options.take(digests.start_options_seq, 5);
			digests.options.receive(digests.start_options_seq, 5);
			check(!call.segments().wait_start_digest(0) && !match.peer.fault && engine.active.load());
		}
		else if (control == start_control::fault)
		{
			match.peer.fault = "session_options_mismatch";
			check(!call.segments().wait_start_digest(0) && engine.active.load());
			check(std::string_view(match.peer.fault) == "session_options_mismatch");
		}
		else if (control == start_control::stop)
		{
			session.owner->state += cpu_flag::exit;
			check(call.segments().wait_start_digest(0) && !engine.active.load());
			check(engine.reason.load() == session_runtime::emulation_stopped);
		}
		else
		{
			const auto now = session_us();
			auto& recovery = match.peer.link.recovery;
			const peer_endpoint::endpoint direct{peer_endpoint::family::v4, {10, 0, 0, 2}, 47001};
			recovery.configure({"session-test", "set-test", 42, 7}, direct, now - 100'000'000);
			recovery.received(7, now - 100'000'000);
			recovery.poll(now - 99'500'000);
			check(!call.segments().wait_start_digest(0) && engine.active.load());
			check(std::string_view(match.peer.fault) == "peer_recovery_timeout");
		}
		check(engine.callback.inside() && engine.boundary_slot.read().sequence == 0);
		check(match.lobby.channel->last_event() == 0 && !match.lobby.set->sealed_game());
		check(engine.next_index == 0 && !engine.update_active && !engine.rows.sample_at(0).completed);
		check(!session_wait::showing().load());
	}
}

PBD_TEST(PbdPeerWait, AnEndingWithAFailedAcknowledgementStillEndsTheStart)
{
	lobby_test_state::sample_document test;
	{
		std::ofstream file(test.directory / "set-command-1.json", std::ios::binary);
		file << R"({"schema":"pbd-set-contract-1","serial":1,"sessionId":"session-test","setId":"set-test","type":"end_set","reason":"left"})";
		check(file.good());
	}
	std::filesystem::create_directory(test.directory / "set-event-1.json");
	peer_match_fixture session(test.directory);
	auto timeout = session.deadline();
	auto& engine = session.engine();
	auto& match = session.match();
	auto call = session.make_boundary();
	check(call.segments().wait_start_digest(0));
	check(engine.reason.load() == session_runtime::lobby_set_ended && !engine.active.load());
	check(engine.callback.inside() && engine.boundary_slot.read().sequence == 0 && !match.lobby.pending_command);
	check(!match.lobby.channel->healthy() && match.lobby.channel->last_command() == 0);
	check(match.lobby.channel->last_event() == 0 && !match.lobby.set->sealed_game());
}

// The other PC is still heard but has let through only single inputs for most of a minute. The hold in the fight shows
// the wait and its Leave, as the start's hold does.
PBD_TEST(PbdPeerWait, AFightHeldByAPcThatIsStillHeardOffersLeave)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto timeout = session.deadline();
	auto& engine = session.engine();
	auto& match = session.match();
	auto& playback = session.playback();
	engine.rows.inputs.resize(64);
	engine.rows.extend(playback.match_replay.requested);
	const u32 index = match.peer.window_begin + 6;
	check(!match.peer.link.recovery.traffic().recovering);
	match.peer.prediction.stall.add(std::chrono::seconds(40));
	const auto stop = test.directory / "session.stop";
	engine.stop_file.name(stop);
	std::atomic<bool> offered{false};
	std::jthread player([&](std::stop_token ended)
		{
			while (!ended.stop_requested() && !session_wait::showing().load())
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			offered.store(session_wait::leave().load() == session_wait::leave_kind::set &&
						  session_wait::leave_open(session_wait::seconds().load(), session_wait::leave().load()));
			std::ofstream(stop, std::ios::binary) << "stop";
			engine.stop_file.look();
		});
	auto call = session.make_boundary();
	session_runtime::tick_dispatch tick{call, index, engine.rows.claim_sample(index)};
	bool correction = false;
	check(tick.peer_boundary(correction));
	player.request_stop();
	player.join();
	check(offered.load(), "a fight held by a PC that is still heard offers no way out");
	check(engine.reason.load() == session_runtime::user_stopped && !session_wait::showing().load());
	check(match.peer.prediction.stall.enter(index) > std::chrono::seconds(40), "the hold counts towards the next one");
}

PBD_TEST(PbdPeerWait, AnEmptyLobbyRetainsTheProtectedRecoveryBudget)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& match = session.match();
	auto call = session.make_boundary();
	const auto now = session_clock::now();
	const auto from = now - std::chrono::seconds(80);
	const auto from_us = session_us(from);
	auto& recovery = match.peer.link.recovery;
	const peer_endpoint::endpoint direct{peer_endpoint::family::v4, {10, 0, 0, 2}, 47001};
	recovery.configure({"session-test", "set-test", 42, 7}, direct, from_us);
	recovery.received(7, from_us);
	recovery.poll(from_us + 500000);
	const auto credit = call.peer().pause_credit();
	check(!call.lobby().wait_end() && !call.peer().wait_expired(from, 60, credit));
	check(engine.active.load() && !match.peer.fault && engine.callback.inside());
	recovery.configure({"session-test", "set-test", 42, 8}, direct, from_us - 20'000'000);
	recovery.received(8, from_us - 20'000'000);
	recovery.poll(from_us - 19'500'000);
	check(call.peer().wait_expired(now - std::chrono::seconds(100), 60, credit));
	check(std::string_view(match.peer.fault) == "peer_recovery_timeout");
	check(match.lobby.channel->last_event() == 0 && !match.lobby.set->sealed_game());
}

PBD_TEST(PbdPeerWait, ZeroSessionDelaySkipsOnlyTheFreshInputWait)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto& engine = session.engine();
	auto& match = session.match();
	auto& playback = session.playback();
	engine.rows.inputs.resize(64);
	engine.rows.extend(playback.match_replay.requested);
	constexpr u32 index = 16;
	match.peer.prediction.wait_ns = 1'000'000'000;
	auto call = session.make_boundary();
	session_runtime::tick_dispatch tick{call, index, engine.rows.claim_sample(index)};
	bool correction = false;
	session_runtime::peer_boundary_steps steps{tick, correction};
	steps.hold_from = session_clock::now();
	for (const bool lockstep : {false, true})
		for (const u32 phase_delay : {0u, 3u})
		{
			steps.lockstep = lockstep;
			match.peer.prediction.arrival_delay = phase_delay;
			match.peer.delay.input_delay = 0;
			check(!steps.wait_for_fresh_input());
			for (const u32 delay : {1u, 2u, 3u, 4u, 5u})
			{
				match.peer.delay.input_delay = delay;
				check(steps.wait_for_fresh_input());
			}
		}
	match.peer.prediction.wait_ns = 0;
	check(!steps.wait_for_fresh_input());
	match.peer.prediction.wait_ns = 1'000'000'000;
	// Per seat, the other seat's word is late only when its own delay is above zero: its latest report, or its opening
	// delay until one arrives.
	steps.lockstep = false;
	match.peer.delay.per_seat = true;
	match.peer.delay.input_delay = 0;
	match.peer.delay.opponent_delay = 2;
	check(steps.wait_for_fresh_input(), "this seat at zero still waits for an opponent above zero");
	match.peer.delay.remote_reported = 1;
	check(!steps.wait_for_fresh_input(), "an opponent reporting zero is predicted");
	match.peer.delay.input_delay = 3;
	check(!steps.wait_for_fresh_input(), "this seat's own delay does not decide it");
	match.peer.delay.remote_reported = 2;
	check(steps.wait_for_fresh_input());
	match.peer.delay.per_seat = false;
	engine.rows.peer_remote_arrival.claim(index) = index;
	check(!steps.wait_for_fresh_input());
}
