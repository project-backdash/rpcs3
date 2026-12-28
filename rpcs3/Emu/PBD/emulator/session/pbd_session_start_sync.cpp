// The session's first boundary: the same menu state on both PCs, then the options digest they exchange.
#include "stdafx.h"
#include "Emu/PBD/emulator/session/pbd_agreement_wait.h"
#include "Emu/PBD/emulator/match/pbd_profile_steps.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/util/pbd_fnv1a.h"
#include "Emu/PBD/emulator/match/pbd_character_rule_native.h"

namespace
{
	// What the player reads when the session start refuses with `guard`; nullptr for a guard that is not a start refusal.
	const char* start_refusal(std::string_view guard)
	{
		if (guard == "session_options_mismatch")
			return pbd::lobby_set::start_policy_refusal;
		if (guard == "session_setup_mismatch")
			return pbd::setup_digest::setup_refusal;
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
	read_word(pbd::supported_game::scene_address, scene);
	profiles().write_game_profiles(engine.next_index, scene);
	return match.peer.enabled && exchange_start_digest();
}

bool pbd::session_runtime::segment_agreement::seed_start()
{
	be_t<u32> counter_word = 0x80000000u | (engine.session.seed & 0x00ffffffu);
	const u32 r13 = static_cast<u32>(ppu.gpr[13]);
	be_t<u32> seed_word = engine.session.seed;
	u8 flag = 0;
	const bool ok = vm::try_access(pbd::supported_game::frame_counter, &counter_word, sizeof(counter_word), true) &&
	                vm::try_access(r13 - pbd::supported_game::random_tls::seed_before_r13, &seed_word, sizeof(seed_word), true) &&
	                vm::try_access(r13 + pbd::supported_game::random_tls::flag_after_r13, &flag, 1, true);
	pbd_session_log.warning("Session: start sync at boundary %u: frame counter %u, generator reseeded from %u (%s)", engine.next_index,
		u32{counter_word}, engine.session.seed, ok ? "ok" : "FAILED");
	if (ok)
		engine.session.generator_syncs++;
	// The random-panel characters the checkpoint carries are replaced by seed-derived ones on both peers (segment 0).
	if (!sync_random_panel(0))
	{
		match.peer.fault = "character_rule_panel_sync";
		finish(guard_failed);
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
	std::string listing;
	if (!record_start_digest(listing))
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
			pbd_session_log.error("%s", refusal);
			if (match.lobby.set)
				match.lobby.set->refuse(match.peer.fault, refusal);
		}
		pbd_session_log.error("Guard '%s' failed at the session start (local options %08x: %s; the other peer logs its own).", match.peer.fault,
			engine.session.digests.options.value, listing);
		finish(guard_failed);
		return true;
	}
	pbd_session_log.warning("Session: start digests equal.");
	return false;
}

// False, with no digest taken, when an option could not be read.
bool pbd::session_runtime::segment_agreement::record_start_digest(std::string& listing)
{
	bool complete = true;
	listing.clear();
	const auto digest_ranges = [&](std::initializer_list<std::pair<u32, u32>> ranges, std::string& listing) -> u32
	{
		pbd::fnv1a32 digest;
		for (const auto& [address, size] : ranges)
		{
			std::array<u8, 64> bytes{};
			complete = size <= bytes.size() && vm::try_access(address, bytes.data(), size, false) && complete;
			fmt::append(listing, "%s0x%x:", listing.empty() ? "" : " ", address);
			for (u32 i = 0; i < size; i++)
			{
				digest.add_byte(bytes[i]);
				fmt::append(listing, "%02x", bytes[i]);
			}
		}
		return digest.value();
	};
	const u32 applied = digest_ranges({{pbd::supported_game::game_mode_address, 4},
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
										  {game_address::select_record(1) + game_address::select_handicap, 2}},
		listing);
	if (!complete)
		return false;
	auto& digests = engine.session.digests;
	digests.options.take(digests.start_options_seq, pbd::lobby_set::start_policy_digest(applied, pbd::character_rule::banned(engine.generation)));
	pbd_session_log.warning("Session: options digest %08x at the start (%s)", digests.options.value, listing);
	return true;
}

// Hold the first boundary until both start digests arrive, polling Leave and the lobby without advancing the guest.
bool pbd::session_runtime::segment_agreement::wait_start_digest(u32 announce)
{
	agreement_wait waiting{*this, announce};
	while (!match.peer.fault)
	{
		waiting.poll();
		// The game is held here, so what could not be read for a digest is read again until it can be.
		auto& digests = engine.session.digests;
		std::string reread;
		if (!digests.options.number)
			record_start_digest(reread);
		if (engine.session.seed_set && !digests.segment.number)
			take_segment_digest(0);
		if (match.peer.fault)
			break;
		if (digests.options.compared())
			break;
		if (waiting.emulation_stopping() || waiting.left() || waiting.lobby_ended() || waiting.stop_seen())
			break;
		waiting.resend();
		if (waiting.expired(180, "session_start_timeout"))
			break;
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	return waiting.close("during the session start wait", announce);
}
