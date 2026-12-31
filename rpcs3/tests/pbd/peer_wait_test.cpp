#include "peer_match_fixture.h"
#include "Emu/PBD/emulator/match/pbd_lobby_session.h"
#include "Emu/PBD/emulator/peer/pbd_peer_boundary_steps.h"
#include "Emu/PBD/emulator/rollback/pbd_rollback_tick_dispatch.h"
#include "Emu/PBD/emulator/session/pbd_segment_agreement.h"
#include "Emu/PBD/core/peer/pbd_peer_recovery.h"
#include "Emu/PBD/core/session/pbd_session_wait.h"
#include "Emu/system_config.h"
#include "Input/pad_thread.h"

#include <atomic>
#include <fstream>
#include <stop_token>
#include <string_view>

extern atomic_t<bool> g_game_window_focused;

using namespace pbd;
using namespace pbd::session_runtime;
using pbd::test::check;
using pbd::test::peer_match_fixture;
using pbd::test::running_ppu;

namespace
{
	// The waits without a clock parameter need a start that fits their unsigned wire time.
	void clock_too_young()
	{
#ifdef GTEST_SKIP
		GTEST_SKIP() << "steady clock too young for the live wait";
#else
		FAIL() << "This GoogleTest cannot report skips. Run after 181 seconds of uptime.";
#endif
	}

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

PBD_TEST(PbdPeerWait, ABlockedGateChecksTheRestOfTheQueueBeforeTimingOut)
{
	// The other player may have finished loading just as the wait expired. A missing ready report still leaves the gate closed.
	if (session_clock::now().time_since_epoch() < std::chrono::seconds(100))
		return clock_too_young();
	for (const bool ready : {true, false})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		peer_message::input_message packet;
		for (u32 i = 0; i < 256; ++i)
			session.queue_message(packet, 0);
		if (ready)
		{
			packet.gate = {.segment = 1, .ready = 1, .through = 1};
			session.queue_message(packet, 0);
		}
		const running_ppu guest{*session.owner};
		auto call = session.make_boundary();
		const auto from = session_clock::now() - std::chrono::seconds(100);
		check(call.segments().wait_exit_gate(1, 1, 0, from) == !ready);
		check(guest.has_share() && session.engine().active.load() == ready);
		if (ready)
			check(!session.match().peer.fault && session.engine().session.gate.peer_ready.known(1));
		else
			check(session.match().peer.fault && std::string_view(session.match().peer.fault) == "session_exit_gate_timeout");
	}
}

PBD_TEST(PbdPeerWait, ALoadChecksTheQueuedAnnouncementAndLastInputAtExpiry)
{
	// One PC is ready to change scenes but still needs the other player’s last word and scene announcement.
	constexpr session_clock::time_point from{std::chrono::seconds(1)};
	const auto expired = []
	{
		return session_clock::time_point{std::chrono::seconds(122)};
	};
	for (const bool last_word : {false, true})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto& engine = session.engine();
		auto& segments = engine.session.segments;
		segments.number = 1;
		segments.scene = supported_game::scene::resource_load;
		peer_message::input_message packet;
		for (u32 i = 0; i < 256; ++i)
			session.queue_message(packet, 0);
		packet.segment.number = 1;
		packet.segment.first_index = 1;
		packet.segment.scene = segments.scene;
		session.queue_message(packet, 0);
		if (last_word)
		{
			packet.count = 1;
			packet.inputs[0] = {0, 0};
			session.queue_message(packet, 0);
		}
		const running_ppu guest{*session.owner};
		auto call = session.make_boundary();
		const auto start = call.segments().wait_peer_segment(1, 1, from, {}, expired);
		check(guest.has_share() && segments.peer.known(1) && engine.active.load() == last_word);
		const auto fault = session.match().peer.fault;
		if (last_word)
			check(start && start->boundary == 1 && !fault);
		else
			check(!start && fault && std::string_view(fault) == "session_barrier_timeout");
	}
}

PBD_TEST(PbdPeerWait, OptionsInTheFinalBatchMustStillMatch)
{
	// Both games must start with the same rules, even when the last packet arrives at expiry.
	if (session_clock::now().time_since_epoch() < std::chrono::seconds(181))
		return clock_too_young();
	for (const u32 value : {0u, 5u, 6u})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto& digests = session.engine().session.digests;
		digests.options.take(digests.start_options_seq, 5);
		peer_message::input_message packet;
		for (u32 i = 0; i < 256; ++i)
			session.queue_message(packet, 0);
		if (value)
		{
			packet.digests.options_seq = digests.start_options_seq;
			packet.digests.options = value;
			session.queue_message(packet, 0);
		}
		const running_ppu guest{*session.owner};
		auto call = session.make_boundary();
		check(!call.segments().wait_start_digest(0, session_clock::now() - std::chrono::seconds(181)));
		const auto fault = session.match().peer.fault;
		if (value == 5)
			check(!fault && digests.options.compared());
		else
			check(fault && std::string_view(fault) == (value ? "session_options_mismatch" : "session_start_timeout"));
	}
}

PBD_TEST(PbdPeerWait, ABlockedInputChecksTheQueueBeforeEndingTheRecoveryLease)
{
	// During a disconnect a queued input can let the fight resume. Without it the recovery lease runs out.
	if (session_clock::now().time_since_epoch() < std::chrono::seconds(91))
		return clock_too_young();
	for (const bool arrived : {false, true})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto& peer = session.match().peer;
		const auto from = session_clock::now() - std::chrono::seconds(91);
		const peer_endpoint::endpoint direct{peer_endpoint::family::v4, {10, 0, 0, 2}, 47001};
		peer.link.recovery.configure({"session-test", "set-test", 42, 7}, direct, session_us(from));
		peer.link.recovery.received(7, session_us(from));
		peer.link.recovery.received(7, session_us());
		peer_message::input_message packet;
		for (u32 i = 0; i < 256; ++i)
			session.queue_message(packet, 0);
		if (arrived)
		{
			packet.count = 1;
			packet.inputs[0] = {0, 0x10};
			session.queue_message(packet, 0);
		}
		const running_ppu guest{*session.owner};
		auto call = session.make_boundary();
		session_runtime::tick_dispatch tick{call, 0, session.engine().rows.claim_sample(0)};
		bool correction = false;
		session_runtime::peer_boundary_steps steps{tick, correction};
		steps.lockstep = true;
		steps.hold_from = from;
		steps.wait_inputs();
		if (arrived)
			check(!peer.fault && call.readiness().remote_word(0, 0) == 0x10);
		else
			check(peer.fault && std::string_view(peer.fault) == "peer_recovery_timeout");
	}
}

PBD_TEST(PbdPeerWait, AReleaseBeforeTheNextWaitShowsCancelsThePreviousHold)
{
	using namespace std::chrono_literals;
	session_wait_modal waiting{session_wait::leave_kind::set};
	waiting.from = session_clock::now() - 31950ms;
	waiting.leave_read = session_wait::read_leave(30s, waiting.kind, 0, {});
	waiting.leave_read = session_wait::read_leave(30s, waiting.kind, session_wait::leave_button, waiting.leave_read);
	waiting.leave_read = session_wait::read_leave(31950ms, waiting.kind, session_wait::leave_button, waiting.leave_read);
	check(waiting.leave_read.held_ms == 1950);
	// There is no controller down in this fixture. The wait has not yet reached show_frame.
	check(!waiting.poll(false) && !waiting.shown && !session_wait::showing().load());
	check(!waiting.leave_read.held_from && !waiting.leave_read.held_ms);
	const auto pressed = session_wait::read_leave(32060ms, waiting.kind, session_wait::leave_button, waiting.leave_read);
	check(!pressed.chosen && !pressed.held_ms);
}

PBD_TEST(PbdPeerWait, AMomentWithoutAReadingEndsAHoldFromTheWaitBefore)
{
	using namespace std::chrono_literals;
	const bool background = g_cfg.io.background_input_enabled.get();
	g_cfg.io.background_input_enabled.set(true);
	session_wait_modal waiting{session_wait::leave_kind::set};
	waiting.from = session_clock::now() - 31950ms;
	waiting.leave_read = session_wait::read_leave(30s, waiting.kind, 0, {});
	waiting.leave_read = session_wait::read_leave(30s, waiting.kind, session_wait::leave_button, waiting.leave_read);
	{
		std::lock_guard busy(pad::g_pad_mutex);
		check(!waiting.poll(false));
	}
	check(waiting.leave_read.released && !waiting.leave_read.held_from);
	const auto seen = session_wait::read_leave(32060ms, waiting.kind, session_wait::leave_button, waiting.leave_read);
	check(!seen.chosen && seen.held_from == 32060ms, "the hold starts where it is seen again");
	g_cfg.io.background_input_enabled.set(background);
}

// The other PC answers at 12 s, goes quiet, and answers again at 16 s: Leave closes and opens again.
PBD_TEST(PbdPeerWait, APressBeforeLeaveClosedDoesNotCountOnceItOpensAgain)
{
	using namespace std::chrono_literals;
	session_wait_modal waiting{session_wait::leave_kind::set};
	waiting.from = session_clock::now() - 12s;
	const auto answering = session_wait::fight_leave_after;
	waiting.open_leave_after(answering);
	waiting.leave_read = session_wait::read_leave(10s, waiting.kind, 0, {}, answering);
	waiting.leave_read = session_wait::read_leave(12s, waiting.kind, session_wait::leave_button, waiting.leave_read, answering);
	waiting.open_leave_after(answering);
	check(waiting.leave_read.released && waiting.leave_read.held_from == 12s, "an open Leave keeps its hold");
	waiting.open_leave_after(session_wait::leave_after);
	check(!waiting.leave_read.offered && !waiting.leave_read.released && !waiting.leave_read.held_from);
	waiting.open_leave_after(answering);
	const auto pressed = session_wait::read_leave(16s, waiting.kind, session_wait::leave_button, waiting.leave_read, answering);
	check(!pressed.chosen && !pressed.held_from, "a press must begin after Leave opens again");
}

PBD_TEST(PbdPeerWait, AWaitWithoutPermissionToReadCountsNoReleaseAndNoHold)
{
	using namespace std::chrono_literals;
	const bool background = g_cfg.io.background_input_enabled.get();
	const bool focused = g_game_window_focused;
	g_cfg.io.background_input_enabled.set(false);
	g_game_window_focused = false;
	session_wait_modal waiting{session_wait::leave_kind::set};
	waiting.from = session_clock::now() - 31950ms;
	waiting.leave_read = session_wait::read_leave(30s, waiting.kind, 0, {});
	waiting.leave_read = session_wait::read_leave(30s, waiting.kind, session_wait::leave_button, waiting.leave_read);
	check(!waiting.poll(false) && !waiting.leave_read.released && !waiting.leave_read.held_from);
	// Circle still reads as down when the window returns: it has not been seen released, so no hold starts.
	const auto pressed = session_wait::read_leave(32060ms, waiting.kind, session_wait::leave_button, waiting.leave_read);
	check(!pressed.chosen && !pressed.held_from);
	g_cfg.io.background_input_enabled.set(background);
	g_game_window_focused = focused;
}

PBD_TEST(PbdPeerWait, AFullLoadingWindowPollsForTheOldestMissingWord)
{
	// A long load filled the lobby history while the other player’s earlier packet was missing.
	if (session_clock::now().time_since_epoch() < std::chrono::seconds(91))
		return clock_too_young();
	for (const bool arrived : {false, true})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto& peer = session.match().peer;
		auto& set = *session.match().lobby.set;
		auto& rows = session.engine().rows;
		constexpr u32 index = 4095;
		rows.inputs.resize(index + 2);
		rows.extend(session.playback().match_replay.requested);
		rows.peer_remote_arrival.fill(-1);
		rows.claim_neutral(index) = 1;
		check(set.begin(0, 0x8000007b, {123, 7, std::string(64, 'b'), "NPUB30009", true}));
		for (u32 i = 0; i <= index; ++i)
			check(lobby_test_state::add_observation(set, i, match_recording::phase::loading));
		const auto from = session_clock::now() - std::chrono::seconds(91);
		peer.link.recovery.configure({"session-test", "set-test", 42, 7}, peer.link.target.load(), session_us(from));
		peer.link.recovery.received(7, session_us(from));
		peer_message::input_message packet;
		for (u32 i = 0; i < 256; ++i)
			session.queue_message(packet, index);
		if (arrived)
		{
			packet.count = 1;
			packet.inputs[0] = {0, 0x10};
			session.queue_message(packet, index);
		}
		const running_ppu guest{*session.owner};
		auto call = session.make_boundary();
		session_runtime::tick_dispatch tick{call, index, rows.claim_sample(index)};
		bool correction = false;
		session_runtime::peer_boundary_steps steps{tick, correction};
		steps.lockstep = true;
		steps.hold_from = from;
		steps.wait_inputs();
		if (!arrived)
			check(peer.fault && std::string_view(peer.fault) == "peer_recovery_timeout");
		else
		{
			check(!peer.fault && call.readiness().first_unconfirmed(index) == 1);
			check(lobby_test_state::publish_rows(set, 1));
			check(lobby_test_state::add_observation(set, index + 1, match_recording::phase::loading));
		}
	}
}

PBD_TEST(PbdPeerWait, AnOpeningDelayLostWhileLoadingIsWaitedFor)
{
	if (session_clock::now().time_since_epoch() < std::chrono::seconds(91))
		return clock_too_young();
	enum class role_0
	{
		silent,
		announces,
		never_announced,
	};
	for (const role_0 other : {role_0::silent, role_0::announces, role_0::never_announced})
	{
		lobby_test_state::sample_document test;
		peer_match_fixture session(test.directory);
		auto& peer = session.match().peer;
		auto& rows = session.engine().rows;
		constexpr u32 index = session_runtime::peer_boundary_steps::opening_delay_due;
		peer.role = 1;
		peer.delay.opening = delay_opening::deciding;
		peer.delay.input_delay = 4;
		rows.inputs.resize(index + 2);
		rows.extend(session.playback().match_replay.requested);
		rows.peer_remote_arrival.fill(-1);
		rows.claim_neutral(index) = 1;
		const auto from = session_clock::now() - std::chrono::seconds(91);
		peer.link.recovery.configure({"session-test", "set-test", 42, 7}, peer.link.target.load(), session_us(from));
		peer.link.recovery.received(7, session_us(from));
		if (other != role_0::silent)
		{
			peer_message::input_message packet;
			packet.role = 0;
			packet.sync.boundary = other == role_0::announces ? 31 : index;
			packet.sync.delay_announce = other == role_0::announces ? 3 : 0;
			session.queue_message(packet, index);
			// A boundary counts only once every input before it has arrived.
			if (other == role_0::never_announced)
			{
				for (u32 tick = 0; tick < index; tick++)
				{
					rows.peer_remote_value.claim(tick) = 0;
					rows.peer_remote_arrival.claim(tick) = static_cast<s32>(tick);
				}
			}
		}
		const running_ppu guest{*session.owner};
		auto call = session.make_boundary();
		session_runtime::tick_dispatch tick{call, index, rows.claim_sample(index)};
		bool correction = false;
		session_runtime::peer_boundary_steps steps{tick, correction};
		check(!steps.auto_input_delay() && steps.awaits_opening_delay(), "ten silent seconds of loading do not end the session");
		steps.lockstep = true;
		steps.hold_from = from;
		steps.wait_inputs();
		if (other == role_0::announces)
			check(!peer.fault && !steps.auto_input_delay() && peer.delay.opening == delay_opening::decided && peer.delay.input_delay == 2);
		else
			check(peer.fault && std::string_view(peer.fault) == (other == role_0::silent ? "peer_recovery_timeout" : "peer_delay_announce_missing"));
	}
}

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
	match.peer.prediction.stall.enter(index);
	match.peer.prediction.stall.add(std::chrono::seconds(12));
	const auto stop = test.directory / "session.stop";
	engine.stop_file.name(stop);
	std::atomic<bool> offered{false};
	std::jthread player([&](std::stop_token ended)
		{
			while (!ended.stop_requested() && !session_wait::showing().load())
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			offered.store(session_wait::leave().load() == session_wait::leave_kind::set &&
						  session_wait::leave_open(session_wait::seconds().load(), session_wait::leave().load(), session_wait::opens_after().load()));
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
	check(match.peer.prediction.stall.enter(index) > std::chrono::seconds(12), "the hold counts towards the next one");
}

PBD_TEST(PbdPeerWait, ALoadingFriendIsHeardWithoutPathRecovery)
{
	lobby_test_state::sample_document test;
	peer_match_fixture session(test.directory);
	auto call = session.make_boundary();
	auto& link = session.match().peer.link;
	const auto now = session_clock::now();
	const auto from = now - std::chrono::seconds(105);
	check(!link.recovery.traffic().enabled);
	link.heard(session_us(now));
	check(!call.peer().wait_timeout(from, peer_recovery::exit_gate, 0, "session_exit_gate_timeout"), "a friend still loading lost the gate after one minute");
	check(call.peer().wait_timeout(now - std::chrono::seconds(121), peer_recovery::exit_gate, 0, "session_exit_gate_timeout"));
	check(call.peer().wait_timeout(from, peer_recovery::input_hold, 0, "peer_hold_timeout"));
	link.watch_no_key();
	check(call.peer().wait_timeout(from, peer_recovery::exit_gate, 0, "session_exit_gate_timeout") && !session.match().peer.fault);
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
	check(!call.lobby().wait_end() && !call.peer().wait_timeout(from, peer_recovery::input_hold, credit, "peer_hold_timeout"));
	check(engine.active.load() && !match.peer.fault && engine.callback.inside());
	recovery.configure({"session-test", "set-test", 42, 8}, direct, from_us - 20'000'000);
	recovery.received(8, from_us - 20'000'000);
	recovery.poll(from_us - 19'500'000);
	const char* timeout = call.peer().wait_timeout(now - std::chrono::seconds(100), peer_recovery::input_hold, credit, "peer_hold_timeout");
	check(timeout && std::string_view(timeout) == "peer_recovery_timeout" && !match.peer.fault);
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
	match.peer.delay.input_delay = 0;
	match.peer.delay.opponent_delay = 2;
	check(steps.wait_for_fresh_input(), "this seat at zero still waits for an opponent above zero");
	match.peer.delay.remote_reported = 1;
	check(!steps.wait_for_fresh_input(), "an opponent reporting zero is predicted");
	match.peer.delay.input_delay = 3;
	check(!steps.wait_for_fresh_input(), "this seat's own delay does not decide it");
	match.peer.delay.remote_reported = 2;
	check(steps.wait_for_fresh_input());
	match.peer.delay.opponent_delay.reset();
	engine.rows.peer_remote_arrival.claim(index) = index;
	check(!steps.wait_for_fresh_input());
}

PBD_TEST(PbdPeerWait, AnExpiredIntervalDoesNotDependOnHostUptime)
{
	using namespace pbd::peer_recovery;
	constexpr u64 start = 1'000'000;
	peer_recovery::state unheard;
	for (const auto limit : {peer_recovery::exit_gate, peer_recovery::scene_barrier, peer_recovery::session_start})
	{
		check(unheard.timeout(start, start, limit, 0, false) == wait_result::pending);
		check(unheard.timeout(start, start + limit.unheard_us + 1, limit, 0, false) == wait_result::deadline);
	}
	peer_recovery::state heard;
	const peer_endpoint::endpoint direct{peer_endpoint::family::v4, {10, 0, 0, 2}, 47001};
	heard.configure({"session-test", "set-test", 42, 7}, direct, start);
	heard.received(7, start);
	for (const auto limit : {peer_recovery::opening_input, peer_recovery::input_hold})
		check(heard.timeout(start, start + 91'000'000, limit, 0, false) == wait_result::recovery_exhausted);
}
