// Watcher admission, boundary pacing and standby binding.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/match/pbd_spectator_standby.h"
#include "Emu/PBD/emulator/replay/pbd_replay_standby.h"
#include "Emu/PBD/emulator/match/pbd_spectator_boundary_steps.h"
#include "Emu/PBD/emulator/match/pbd_rank_screens.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

bool pbd::session_runtime::boundary::spectator_boundary()
{
	if (spectator.channel && pc == pcs[0] && !engine.update_active && !engine.reexecution.active)
		return spectator_boundary_steps{*this, *spectator.channel}.run();
	return false;
}

// This install's own clean character select at the session's first boundary, before any seed is applied: the checkpoint
// this process booted, the pinned game code and tables, the setup recipe, the scene, the rules and the button maps.
bool pbd::session_runtime::boundary::spectator_start_clean()
{
	std::array<be_t<u32>, 2> scene{};
	be_t<u8> rounds{};
	const auto identity = Emu.PBDGetCheckpointBootIdentity();
	const auto* recipe = engine.configuration.find("PBD_MATCH_REPLAY_RECIPE_SHA256");
	return identity && identity->emulation_generation == engine.generation && Emu.GetTitleID() == pbd::supported_game::title_id &&
	       pbd::hidden_selection::pinned_binary() && pbd::hidden_selection::read_native_tables() && recipe && *recipe &&
	       !engine.next_index && !engine.start_index && !engine.session.matches &&
	       vm::try_access(pbd::supported_game::scene_address, scene.data(), sizeof(scene), false) && scene[0] == 3u && scene[1] == 44u &&
	       vm::try_access(game_address::rounds_option, &rounds, sizeof(rounds), false) && u8{rounds} == 3 && mapping_matches(0) &&
	       mapping_matches(1);
}

// Catch-up runs at correction pace: frame limit off and one virtual vblank per frame. Under the cover every frame skips
// draws; on screen one frame per live period is drawn.
void pbd::session_runtime::boundary::spectator_pacing(bool fast, bool covered)
{
	auto& watch = spectator;
	// The watcher's steps reach the pacing through its owner, the renderer, which a session cannot start without.
	auto& pacing = rsx::get_current_renderer()->pbd_pacing;
	if (fast != watch.fast)
	{
		watch.fast = fast;
		// Raising vblank alone still leaves flips capped to the display refresh rate.
		g_disable_frame_limit = fast || watch.saved_frame_limit_disabled;
		const u32 rate = fast ? 960u : static_cast<u32>(watch.saved_vblank);
		g_cfg.video.vblank_rate.set(rate);
		pacing.vblank_request.store(rate, std::memory_order_release);
		pacing.armed.store(fast || playback.replay.vblank ? 1u : 0u, std::memory_order_release);
	}
	// A frame without its draw calls still flips, so the guest's flip wait ends at once. The renderer reads the level at the
	// end of each frame for the frame after it.
	const auto now = std::chrono::duration_cast<std::chrono::microseconds>(session_clock::now().time_since_epoch());
	const u32 live_period_us = 1'000'000u / static_cast<u32>(std::max(watch.saved_vblank, 1));
	const bool skip = watch.draws.skip(fast, covered, static_cast<u64>(now.count()), live_period_us);
	if (skip != watch.skips_draws)
	{
		watch.skips_draws = skip;
		pacing.skip_draws.store(skip || watch.saved_skip_draws, std::memory_order_release);
	}
	// This frame passed its vblank wait before the boundary; the credit serves the next one's.
	if (fast)
		pacing.grant_now();
}

// What every watcher runs with: one session with the round lifecycle and the tick checks, the start skip, the exit gate
// and the second battle clock, and none of the fighter or diagnostic modes.
bool pbd::session_runtime::watcher_mode(const rollback_engine& engine, const peer_match& match, const replay_playback& playback, const practice_state& practice)
{
	return engine.session.enabled && engine.round_lifecycle && engine.checkpoint.tick && engine.session.start_skip && engine.battle_clock.version == 2 && engine.session.gate.enabled &&
	       !match.peer.enabled && !engine.correction.active && !practice.rewind && !playback.replay.session_replay &&
	       (!playback.replay.controls || pbd::replay_standby::requested()) && !engine.game_overlay.enabled &&
	       !pbd::set_channel::requested_directory();
}

// The input policy this process runs with, as a set's manifest declares one.
pbd::spectator_standby::policy pbd::session_runtime::watcher_policy(const rollback_engine& engine)
{
	return {engine.session.start_skip, engine.session.gate.enabled, pbd::fn_hook::keyed_draws_enabled(), engine.battle_clock.version,
		engine.session.menu_hash_mask};
}

// The view the launcher hands a held game as it binds it (pbd_watch_view.h). Without a valid file the view stays as it
// started.
static void take_handed_view(const std::filesystem::path& root)
{
	if (const auto text = pbd::json::detail::read_text(root / pbd::watch_view::file_name); text.value)
		if (const auto view = pbd::watch_view::handed(*text.value))
			pbd::watch_view::hand(*view);
}

void pbd::rollback_session::configure_spectator(const std::filesystem::path& root)
{
	// The saved view is in place before the watch's first frame.
	pbd::watch_view::start_from_environment();
	m_spectator->saved_vblank = g_cfg.video.vblank_rate.get();
	m_spectator->saved_frame_limit_disabled = g_disable_frame_limit.load();
	m_spectator->saved_skip_draws = m_engine->pacing.skip_draws.load(std::memory_order_relaxed);
	m_spectator->saved_exact_withhold = m_engine->pacing.suspend_exact_withhold();
	m_engine->session.failstop = true;
	// A live watcher retires published history; a replay viewer keeps every row for rewind.
	if (!pbd::replay_standby::requested())
		m_engine->roll_watch_history(m_playback->match_replay.requested);
	if (pbd::spectator_standby::requested())
	{
		// The set and its seed come with the bind; everything else is checked now, as for a watcher launched for a set.
		require(session_runtime::watcher_mode(*m_engine, *m_match, *m_playback, *m_practice) && !m_engine->session.seed_set, "spectator_standby_conflict");
		m_spectator->standby = root;
		return;
	}
	auto manifest = pbd::spectator::read_manifest(root);
	require(manifest.value.has_value(), "spectator_manifest_invalid");
	const char* refusal = session_runtime::accept_spectator(*m_engine, *m_match, *m_playback, *m_practice, *m_spectator, root, std::move(*manifest.value));
	require(!refusal, refusal);
}

const char* pbd::session_runtime::accept_spectator(rollback_engine& engine, peer_match& match, replay_playback& playback, practice_state& practice, spectator_state& spectator, const std::filesystem::path& root, pbd::spectator::manifest&& manifest)
{
	if (!watcher_mode(engine, match, playback, practice) || !engine.session.seed_set || engine.session.seed != manifest.seed)
		return "spectator_mode_conflict";
	if (!lobby_executable_matches(manifest.emulator))
		return "spectator_emulator_build_mismatch";
	if (const char* refusal = pbd::spectator_standby::policy_refusal(watcher_policy(engine), manifest))
	{
		if (refusal == pbd::spectator_standby::keyed_draws_refusal)
			pbd_session_log.error("%s", pbd::spectator::keyed_policy_refusal);
		return refusal;
	}
	pbd::character_rule::configure(engine.generation, manifest.ban_jinpachi);
	if (!manifest.start_capsule.empty() &&
		!engine.direct_match.configure_capsule_start(engine.generation, !match.peer.enabled && !playback.replay.session_replay && !practice.rewind,
			engine.session.seed, manifest.watch_source_game, manifest.start_capsule, manifest.watch_paired))
		return "spectator_capsule_initializer_refused";
	spectator.channel = std::make_unique<pbd::spectator::local_channel>(root, std::move(manifest));
	if (!spectator.channel->healthy())
		return "spectator_channel_invalid";
	if (const char* refusal = configure_throw_break_playback(engine, match, practice, spectator))
		return refusal;
	return diagnostic_hooks::open_spectator_trace(spectator);
}

// A standby watcher's first boundary: prove the clean start, report it and hold until the launcher writes the manifest,
// then sync the bound seed here. True when the standby ended instead.
bool pbd::session_runtime::boundary::spectator_standby()
{
	namespace standby = pbd::spectator_standby;
	if (!spectator.standby || pc != pcs[0] || engine.update_active || engine.reexecution.active)
		return false;
	const auto root = *std::exchange(spectator.standby, std::nullopt);
	const auto from = session_clock::now();
	const auto waited_ms = [&]()
	{
		return static_cast<u64>(std::chrono::duration_cast<std::chrono::milliseconds>(session_clock::now() - from).count());
	};
	const auto end = [&](const char* reason, u32 how)
	{
		return end_spectator_standby(root, from, reason, how);
	};
	const auto identity = Emu.PBDGetCheckpointBootIdentity();
	if (!spectator_start_clean() || executable_sha256().empty())
		return end("clean_start_unverified", guard_failed);
	const standby::ready ready{engine.generation, ppu.id, identity->sha256, executable_sha256(),
		engine.configuration.find("PBD_MATCH_REPLAY_RECIPE_SHA256"), watcher_policy(engine)};
	if (!standby::publish(root / standby::ready_file, standby::ready_text(ready)))
		return end("report_publish_failed", guard_failed);
	pbd_session_log.notice("Spectator standby: clean character select proved; waiting for a set.");
	vm::temporary_unlock(ppu);
	if (pbd::replay_standby::requested())
	{
		auto binding = pbd::replay_standby::read(root);
		standby::bind_wait waiting;
		for (u32 polls = 1; !binding.value; ++polls)
		{
			if (pbd::replay_standby::shared() && std::filesystem::exists(root / "spectator-session.json"))
			{
				if (std::filesystem::exists(root / pbd::replay_standby::bind_file))
					return end("standby_bind_conflict", guard_failed);
				break;
			}
			if (!waiting.again(binding.error, session_clock::now()))
				return end(binding.error, guard_failed);
			if (pbd_emulation_stopping(ppu))
				return end("emulation_stopped", emulation_stopped);
			if (polls % 10 == 0)
				rsx::set_native_ui_flip();
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
			binding = pbd::replay_standby::read(root);
		}
		if (binding.value)
		{
			if (pbd::replay_standby::shared() && std::filesystem::exists(root / "spectator-session.json"))
				return end("standby_bind_conflict", guard_failed);
			if (const char* refusal = pbd::replay_standby::identity_refusal(*binding.value, ready))
				return end(refusal, guard_failed);
			if (engine.session.seed_set || !engine.direct_match.configure_file(engine.generation,
											   watcher_mode(engine, match, playback, practice), binding.value->seed, binding.value->file, binding.value->replay))
				return end("replay_standby_file_refused", guard_failed);
			if (const char* refusal = configure_throw_break_playback(engine, match, practice, spectator))
				return end(refusal, guard_failed);
			engine.session.seed = binding.value->seed;
			engine.session.seed_set = true;
			// Display only: the set score going into this game, and the view the player saved since this game booted.
			if (const auto set = pbd::json::detail::read_text(root / pbd::replay_set::file_name); set.value)
				playback.replay.set = pbd::replay_set::parse(*set.value, binding.value->replay);
			take_handed_view(root);
			if (!pbd::replay_standby::bind_presentation(root, *binding.value))
				return end("replay_standby_presentation_conflict", guard_failed);
			if (!standby::publish(root / pbd::replay_standby::bound_file,
					pbd::replay_standby::bound_text(*binding.value)))
				return end("replay_standby_report_failed", guard_failed);
			pbd_session_log.notice("Replay standby: completed game bound after %u ms.", waited_ms());
			return false;
		}
		watch_live_set();
	}
	auto manifest = pbd::spectator::read_manifest(root);
	standby::bind_wait waiting;
	for (u32 polls = 1; !manifest.value; ++polls)
	{
		if (!waiting.again(manifest.error, session_clock::now()))
		{
			pbd_session_log.error("Spectator standby: the bound manifest was refused (%s).", manifest.error);
			return end("spectator_manifest_invalid", guard_failed);
		}
		if (pbd_emulation_stopping(ppu))
			return end("emulation_stopped", emulation_stopped);
		if (polls % 10 == 0)
			rsx::set_native_ui_flip();
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
		manifest = pbd::spectator::read_manifest(root);
	}
	// A standby starts without PBD_MATCH_SEED, so the first fight frame's reseed needs the bound set's seed here.
	if (!pbd::fn_hook::bind_match_seed(manifest.value->seed))
		return end("spectator_seed_bind_failed", guard_failed);
	take_handed_view(root);
	engine.session.seed = manifest.value->seed;
	engine.session.seed_set = true;
	if (const char* refusal = accept_spectator(engine, match, playback, practice, spectator, root, std::move(*manifest.value)))
		return end(refusal, guard_failed);
	if (pbd::replay_standby::shared() && !pbd::held_presentation::output().bound())
		return end("spectator_standby_presentation_conflict", guard_failed);
	pbd_session_log.notice("Spectator standby: bound to a set after %u ms; the start sync applies its seed.", waited_ms());
	return false;
}

// A held replay game bound to a live set instead: it watches like an ordinary watcher, with rolling history.
void pbd::session_runtime::boundary::watch_live_set()
{
	playback.replay.controls = false;
	playback.replay.viewer_enabled = false;
	playback.replay.takeover = false;
	playback.replay.takeover_fast = false;
	playback.rewind.enabled = false;
	engine.roll_watch_history(playback.match_replay.requested);
}

bool pbd::session_runtime::boundary::end_spectator_standby(const std::filesystem::path& root, session_clock::time_point from, const char* reason, u32 how)
{
	const auto waited_ms = [&]()
	{
		return static_cast<u64>(std::chrono::duration_cast<std::chrono::milliseconds>(session_clock::now() - from).count());
	};
	namespace standby = pbd::spectator_standby;
	reason = standby::end_reason(reason, how == emulation_stopped && pbd::session_mode::window_closed_by_player());
	standby::publish(root / standby::end_file, standby::end_text(reason, waited_ms()));
	pbd_session_log.warning("Spectator standby ended unbound after %u ms: %s", waited_ms(), reason);
	finish(how);
	engine.end_callback();
	return true;
}
