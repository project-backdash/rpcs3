// The session's first boundary: the same menu state on both PCs, then the options digest they exchange.
#include "stdafx.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/session/pbd_agreement_wait.h"
#include "Emu/PBD/emulator/match/pbd_profile_steps.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/util/pbd_fnv1a.h"
#include "Emu/PBD/emulator/match/pbd_character_rule_native.h"
#include "util/sysinfo.hpp"

namespace
{
	// What the player reads when the session start refuses with `guard`; nullptr for a guard that is not a start refusal.
	const char* start_refusal(std::string_view guard)
	{
		if (guard == "session_options_mismatch")
			return pbd::lobby_set::start_policy_refusal;
		if (guard == pbd::setup_digest::start_state_mismatch)
			return utils::has_avx2() && utils::has_fma3() ? pbd::setup_digest::setup_refusal : pbd::setup_digest::processor_refusal;
		if (guard == pbd::setup_digest::setup_unreadable_guard)
			return pbd::setup_digest::setup_unreadable_refusal;
		return nullptr;
	}
} // namespace

bool pbd::session_runtime::segment_agreement::start_sync()
{
	if (!engine.session.enabled || engine.session.start_synced)
		return false;
	// The first frame gets the same menu sync as every later segment, so the first stage roulette stops alike on
	// both peers.
	engine.session.start_synced = true;
	if (engine.session.seed_set && seed_start())
		return true;
	// Names and ranks from the first frame on; with a peer PLAYER DATA waits for the first barrier where both PCs
	// announce the same.
	u32 scene = 0;
	if (pbd::guest_memory::read_word(pbd::supported_game::scene_address, scene) && !profiles().write_game_profiles(engine.next_index, scene))
	{
		end_at_guard("custom_catalogue_rejected");
		return true;
	}
	return match.peer.enabled && exchange_start_digest();
}

bool pbd::session_runtime::segment_agreement::seed_start()
{
	be_t<u32> counter_word = 0x80000000u | (engine.session.seed & 0x00ffffffu);
	const bool ok = pbd::guest_memory::access(pbd::supported_game::frame_counter, &counter_word, sizeof(counter_word), true) &&
	                seed_generator(engine.session.seed, match.peer.enabled);
	pbd_session_log.warning("Session: start sync at boundary %u: frame counter %u, generator reseeded from %u (%s)", engine.next_index,
		u32{counter_word}, engine.session.seed, ok ? "ok" : "FAILED");
	if (ok)
		engine.session.generator_syncs++;
	// The random-panel characters the checkpoint carries are replaced by seed-derived ones on both peers (segment 0).
	if (match.peer.fault || !sync_random_panel(0))
	{
		if (!match.peer.fault)
			match.peer.fault = "character_rule_panel_sync";
		end_at_guard(match.peer.fault);
		engine.release_callback();
		return true;
	}
	take_segment_digest(0);
	return false;
}

// Options digest at the session start. This is a barrier: nothing of the session runs until both peers have each other's
// digest.
bool pbd::session_runtime::segment_agreement::exchange_start_digest()
{
	if (!record_start_digest())
		pbd_session_log.warning("Session: the options could not be read at the start; reading again.");
	const u32 announce = engine.next_index > 0 ? engine.next_index - 1 : 0;
	if (wait_start_digest(announce))
		return true;
	peer().send(announce); // the other peer may still be waiting for this one's digest
	if (!match.peer.fault)
		match.peer.fault = engine.session.digests.mismatch();
	if (match.peer.fault)
	{
		if (const char* refusal = start_refusal(match.peer.fault))
		{
			if (match.peer.fault == std::string_view(pbd::setup_digest::start_state_mismatch))
				pbd_session_log.error("Session: start state differs. Compare the segment digest, save, records and code target in both logs.");
			else
				pbd_session_log.error("%s", refusal);
			if (match.lobby.set)
				match.lobby.set->refuse(match.peer.fault, refusal);
		}
		// A successful read records its digest even when the first attempt failed.
		pbd_session_log.error("Guard '%s' failed at the session start. %s", match.peer.fault, engine.session.digests.start_agreement());
		end_at_guard(match.peer.fault);
		return true;
	}
	pbd_session_log.warning("%s", engine.session.digests.start_agreement());
	return false;
}

// False, with no digest taken, when an option could not be read.
bool pbd::session_runtime::segment_agreement::record_start_digest()
{
	// The order of the ranges and of the bytes within each range is part of the peer agreement.
	constexpr std::pair<u32, u32> ranges[] = {
		{pbd::supported_game::game_mode_address, 4},
		{game_address::round_options, 13},
		{game_address::rounds_option, 1},
		{pbd::replay_memory::left_wins, 8},
		{game_address::game_rules, 8},
		{game_address::game_rules + 0x10, 12},
		{game_address::pause_flag, 4},
		{game_address::save_preferences, 6},
		{game_address::save_last_characters[0], 8},
		{game_address::select_record(0), 4},
		{game_address::select_record(1), 4},
		{game_address::select_record(0) + game_address::select_handicap, 2},
		{game_address::select_record(1) + game_address::select_handicap, 2},
	};
	pbd::fnv1a32 digest;
	for (const auto& [address, size] : ranges)
	{
		std::array<u8, 64> bytes{};
		if (size > bytes.size() || !pbd::guest_memory::access(address, bytes.data(), size, false))
			return false;
		digest.add_bytes(std::span(bytes).first(size));
	}
	auto& digests = engine.session.digests;
	digests.options.take(digests.start_options_seq, pbd::lobby_set::start_policy_digest(digest.value(), pbd::character_rule::banned(engine.generation)));
	pbd_session_log.warning("Session: options digest %08x at the start.", digests.options.value);
	return true;
}

// Hold the first boundary until both options digests arrive, polling Leave and the lobby without advancing the guest.
bool pbd::session_runtime::segment_agreement::wait_start_digest(u32 announce, session_clock::time_point from)
{
	agreement_wait waiting{*this, announce, from};
	while (!match.peer.fault)
	{
		waiting.poll();
		if (match.peer.fault)
			break; // a failed local retry must not replace the reason the poll stopped
		// The game is held here, so what could not be read for a digest is read again until it can be.
		auto& digests = engine.session.digests;
		if (!digests.options.number)
			record_start_digest();
		if (engine.session.seed_set && !digests.segment.number)
			take_segment_digest(0);
		if (match.peer.fault)
			break;
		if (digests.options.compared())
			break;
		if (waiting.emulation_stopping() || waiting.left() || waiting.lobby_ended() || waiting.stop_seen())
			break;
		waiting.resend();
		if (waiting.expired(peer_recovery::session_start, "session_start_timeout", [&]
				{
					return digests.options.compared();
				}))
			break;
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	return waiting.close("session start", 0, announce);
}
