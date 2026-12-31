#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/rollback/pbd_confirmed_rows.h"
#include "Emu/PBD/emulator/rollback/pbd_rollback_tick_dispatch.h"
#include "Emu/PBD/emulator/match/pbd_lobby_session.h"
#include "Emu/PBD/emulator/peer/pbd_peer_session.h"
#include "Emu/PBD/emulator/session/pbd_memory_wait.h"
#include "Emu/PBD/emulator/session/pbd_segment_agreement.h"
#include "Emu/PBD/emulator/session/pbd_setup_checks.h"
#include "Emu/PBD/emulator/session/pbd_emulation_stop.h"
#include "Emu/PBD/emulator/match/pbd_spectator_session.h"
#include "Emu/PBD/emulator/replay/pbd_replay_session.h"
#include "Emu/PBD/emulator/practice/pbd_practice_steps.h"
#include "Emu/PBD/core/rollback/pbd_checkpoint_compatibility.h"
#include "Emu/PBD/emulator/match/pbd_character_rule_native.h"
#include "Emu/PBD/emulator/replay/pbd_replay_carry.h"
#include "Emu/PBD/core/session/pbd_output_gain.h"
#include "Emu/PBD/core/display/pbd_held_presentation.h"
#include "Emu/PBD/emulator/replay/pbd_replay_standby.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/session/pbd_supported_title.h"
#include "Emu/PBD/core/util/pbd_base64.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"

namespace
{
	// The loader captured this identity before opening the actual savestate reader. Its accessor rejects an old boot generation.
	// Bind to that file, so an environment flag cannot bless a continuing match or a different checkpoint with a similar name.
	bool replay_clean_checkpoint(const std::filesystem::path& declared, std::string_view expected_hash)
	{
		std::error_code error;
		if (!declared.is_absolute() || !pbd::json::is_sha256(expected_hash))
			return false;
		const auto identity = Emu.PBDGetCheckpointBootIdentity();
		if (!identity || identity->bytes < 8 || identity->bytes > 2ull * 1024 * 1024 * 1024 || identity->sha256 != expected_hash)
			return false;
		const auto actual = std::filesystem::weakly_canonical(pbd::env::from_utf8(identity->path), error);
		if (error)
			return false;
		const auto wanted = std::filesystem::weakly_canonical(declared, error);
		return !error && std::filesystem::equivalent(actual, wanted, error) && !error;
	}
} // namespace

bool pbd::session_runtime::boundary::check_checkpoint_compatibility()
{
	// The key comes from the launcher at start, or from a match return before its reboot; guest
	// callbacks cannot change it. It is read once per boot: bit 0 holds the answer, the rest the boot it was read for.
	static std::atomic<u64> checked{~u64{0}};
	constexpr u64 boot_bits = ~u64{0} >> 1;
	const u64 boot = static_cast<u64>(Emu.GetEmulationIdentifier()) & boot_bits;
	u64 known = checked.load(std::memory_order_acquire);
	if (known >> 1 != boot)
	{
		known = (boot << 1) | static_cast<u64>(pbd::checkpoint_compatibility::accepts(engine.configuration.find("PBD_CHECKPOINT_COMPATIBILITY_KEY")));
		checked.store(known, std::memory_order_release);
	}
	if (!(known & 1))
	{
		pbd_session_log.error("Checkpoint compatibility changed; run setup again.");
		end_at_guard("checkpoint_compatibility_mismatch", guard_record::detail);
		return true;
	}

	return false;
}

bool pbd::session_runtime::boundary::prepare_live_boundary()
{
	if (diagnostic_hooks::saved_fighter_probe(*this))
		return true;
	if (engine.session.enabled && fresh_boundary() && !engine.direct_match.owns_game() &&
		!pbd::character_rule::normalize(ppu, engine.generation))
	{
		match.peer.fault = "character_rule_unverified";
		end_at_guard(match.peer.fault);
		engine.release_callback();
		return true;
	}
	if (engine.session.enabled && fresh_boundary() && !engine.session.start_synced &&
		engine.direct_match.enabled())
	{
		// The file supplies the match context. Keep menu alignment and its seed sync out of direct entry.
		// Start resources only after the ordinary entry checks have observed the clean startup below.
		engine.session.start_synced = true;
	}

	return false;
}

void pbd::session_runtime::boundary::open_boundary_presentation()
{
	// The launcher can miss the report even though the replay is ready to show.
	if (!fresh_boundary() || (engine.direct_match.enabled() && !engine.direct_match.begun()))
		return;
	pbd::held_presentation::output().play(engine.next_index);
	pbd::output_gain::output().open(pbd::output_gain::fade_in_ms);
	if (!pbd::replay_standby::playback_publish_presentation())
		pbd_session_log.warning("Replay: the picture report could not be written; playback goes on.");
}

void pbd::session_runtime::boundary::start_match_recording()
{
	if (playback.match_replay.requested && fresh_boundary() && !playback.match_replay.attempted)
	{
		playback.match_replay.attempted = true;
		// The first boundary copies the checkpoint's identity and paths. A failure refuses the recording alone.
		if (!pbd::try_optional([&]
				{
					if (!playback.match_replay.setup_error && engine.rows.match_replay_observed.size() < engine.rows.samples.size())
						playback.match_replay.setup_error = "replay_memory_unavailable";
					if (!playback.match_replay.setup_error && !match.peer.file)
						playback.match_replay.setup_error = "marker_write_failed";
					if (playback.match_replay.setup_error)
					{
						confirmed().replay_refuse(engine.next_index, playback.match_replay.setup_error);
						return;
					}
					// A set begins at boundary 0 in character select, with nothing of Practice or a replay in it.
					const bool fresh_set = !engine.next_index && !engine.session.matches && !practice.enabled && !playback.replay.taken;
					std::array<be_t<u32>, 2> scene{};
					const bool character_select = pbd::guest_memory::read_array(pbd::supported_game::scene_address, scene) &&
			                                      scene[0] == pbd::supported_game::scene::character_select && scene[1] == pbd::supported_game::scene::nothing_pending;
					static constexpr pbd::code_digest::site<6> phase_words{{0x413a4, 0x413a8, 0x413e4, 0x443c4, 0x44790, 0x448d8},
						pbd::code_digest::parse("8c9e9b43bf41ee8ae5815f25f8a6d99402f504a00fefb70a4a818938dba21519")};
					const bool supported_code = pbd::supported_title::running() && pbd::guest_code::matches(phase_words);
					// The game still stands at the seed that the session start wrote, and its generators were set with it.
					u32 counter = 0;
					const bool seeded = pbd::guest_memory::read_word(pbd::supported_game::frame_counter, counter) && counter == (0x80000000u | (engine.session.seed & 0x00ffffffu)) &&
			                            engine.session.generator_syncs && engine.session.random_panel_syncs;
					u8 rounds = 0;
					const bool rounds_known = pbd::guest_memory::read(game_address::rounds_option, rounds) && rounds >= 1 && rounds <= 5;
					if (!fresh_set || !character_select || !supported_code)
						confirmed().replay_refuse(engine.next_index, "fresh_character_select_required");
					else if (!replay_clean_checkpoint(playback.match_replay.clean_state, playback.match_replay.state_sha256))
						confirmed().replay_refuse(engine.next_index, "checkpoint_identity_mismatch");
					else if (!seeded || !rounds_known)
						confirmed().replay_refuse(engine.next_index, "clean_seed_or_rules_unverified");
					else
					{
						playback.match_replay.next = engine.next_index;
						confirmed().replay_events(playback.match_replay.lifecycle.begin(1, engine.next_index, counter, rounds, true));
					}
				}))
			confirmed().replay_refuse(engine.next_index, "replay_memory_unavailable");
	}
}

bool pbd::session_runtime::boundary::reclaim_session_history(u32 index)
{
	if (engine.rows.session_history_rolling && fresh_boundary())
	{
		const auto deadline = session_clock::now() + std::chrono::milliseconds(500);
		while (!pbd::session_history::buffer<u8, max_updates>::reclaimable(
			index + 64, history_retired(engine.rows, engine.written_through, engine.detached_trace(), match.peer)))
		{
			if (pbd_emulation_stopping(ppu) || session_clock::now() >= deadline)
			{
				pbd_session_log.error("Session history could not retire boundary %u before reuse: rows are written through %u and settled through %u.", index,
					engine.written_through.load(), history_retired(engine.rows, engine.written_through, true, match.peer));
				finish(output_failed);
				engine.release_callback();
				return true;
			}
			sleep_unlocked(ppu, std::chrono::milliseconds(1));
		}
	}
	return false;
}

bool pbd::session_runtime::boundary::claim_practice_history(u32 index)
{
	if (engine.rows.practice_continuous)
	{
		const auto refuse_history = [&](const char* reason)
		{
			pbd_session_log.error("Practice history refused at boundary %u: %s", index, reason);
			end_at_guard(reason, guard_record::detail);
			engine.release_callback();
		};
		if (index >= 0x7fff0000u - std::min(engine.start.input_counter, 0x7fff0000u))
		{
			refuse_history("counter_safety_ceiling");
			return true;
		}
		if (!engine.rows.contains(index))
		{
			if (!fresh_boundary())
			{
				refuse_history("stale_or_unclaimed_boundary");
				return true;
			}
			if (!engine.rows.practice_window.claim(index, engine.rows.published.load(std::memory_order_acquire)))
			{
				refuse_history("unpublished_practice_row");
				return true;
			}
			engine.rows.claim_sample(index) = {};
			engine.rows.claim_tick(index) = {};
			engine.rows.claim_match(index) = 0;
			engine.rows.claim_neutral(index) = 0;
			engine.rows.claim_start_executed(index) = 0;
		}
	}
	return false;
}

pbd::session_runtime::lobby_session pbd::session_runtime::boundary::lobby() noexcept
{
	return {engine, match, spectator.channel, ppu};
}

pbd::session_runtime::spectator_session pbd::session_runtime::boundary::watcher() noexcept
{
	return {engine, match, playback, practice, spectator, ppu};
}

pbd::session_runtime::peer_session pbd::session_runtime::boundary::peer() noexcept
{
	return {engine, match, lobby()};
}

pbd::session_runtime::segment_agreement pbd::session_runtime::boundary::segments() noexcept
{
	return {engine, match, playback.replay.sync, playback.match_replay, spectator.channel, ppu};
}

pbd::session_runtime::confirmed_rows pbd::session_runtime::boundary::confirmed() noexcept
{
	return {engine, match, playback.match_replay};
}

pbd::session_runtime::replay_session pbd::session_runtime::boundary::replays() noexcept
{
	return {engine, playback, practice, ppu};
}

bool pbd::session_runtime::boundary::run_practice_controls(u32 index)
{
	if (practice.enabled && fresh_boundary())
	{
		const auto result = practice_controls_at(index);
		if (result == replay_control_result::restored)
		{
			playback.takeover.redispatch = false;
			return true;
		}
		if (result == replay_control_result::stopped)
		{
			finish(emulation_stopped);
			return true;
		}
		// After the controls, so a restart or placement made at this boundary is what the sample sees.
		practice.sides.read(ppu);
		practice_steps{*this}.side_log().follow(index);
		practice_steps{*this}.move_reader().read_moves(index);
		practice_steps{*this}.contacts().watch_contact(index);
		practice_steps{*this}.offense_begin(index);
	}
	return false;
}

void pbd::session_runtime::boundary::dispatch_tick(u32 index, update_sample& row, session_clock::time_point start)
{
	pbd::stall_metrics::scope measure_dispatch("tick_dispatch", pc, engine.stage, true, 200'000);
	row.stage = engine.stage;
	row.last_pc = pc;
	tick_dispatch dispatch{*this, index, row};
	if (pc == boundary_pc && !pbd::fn_hook::voice_boundary_ok())
	{
		dispatch.fail("voice_lease_imbalance");
		return;
	}

	// Round-transition mode (ordinary runs only): one-round contract guards are recorded and injection continues, so
	// round ends and starts are observed. Corrections and peers keep them fatal.
	const bool soft_mode = engine.round_transitions && !engine.correction.enabled && !match.peer.enabled;
	dispatch.handle(soft_mode);
	dispatch.commit_spectator();
	const auto end = session_clock::now();
	row.host_end_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(end - engine.origin).count();
	row.hook_duration_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count();
	measure_dispatch.finish();
	if (row.completed && row.host_end_ns >= row.host_start_ns)
		if (auto* const kept = engine.session.combat_history.find(index))
			kept->transition.update_ns = row.host_end_ns - row.host_start_ns;
	complete_row(index, row);
}

void pbd::session_runtime::tick_dispatch::commit_spectator()
{
	if (spectator.channel && row.completed && !engine.reexecution.active() && (!engine.direct_match.live_inputs() || spectator.frame))
	{
		const u32 played = spectator.channel->consumed();
		const bool committed = spectator.channel->commit(ppu.id, pc, index, row, spectator.expected);
		if (!committed)
			fail("spectator_completed_row_unverified");
		if (committed && spectator.execution_file)
			spectator.execution_file->write_line([&]
				{
					auto facts = sync_facts_at(engine.rows, engine.session.menu_hash_mask, index);
					facts.boundary = spectator.channel->recorded_boundary(index);
					const auto encoded = pbd::lobby_set::sync_record(facts);
					const auto sync_facts = pbd::json::object_writer{}
				                                .string("encoding", pbd::lobby_set::sync_encoding)
				                                .string("definition", pbd::lobby_set::sync_definition)
				                                .string("data", pbd::base64::encode(encoded, pbd::base64::alphabet::url))
				                                .string("digest", hash_hex(encoded.data(), encoded.size()))
				                                .text();
					return pbd::json::object_writer{}
				        .string("type", "spectator_frame")
				        .integer("gameNumber", spectator.channel->game())
				        .integer("frame", played)
				        .integer("boundary", facts.boundary)
				        .integer("leftPadWord", row.raw[0])
				        .integer("rightPadWord", row.raw[1])
				        .integer("leftInjectedWord", row.ports[0].injected_r3.value_or(0))
				        .integer("rightInjectedWord", row.ports[1].injected_r3.value_or(0))
				        .value("syncFacts", sync_facts)
				        .line();
				});
		spectator.frame.reset();
	}
}
