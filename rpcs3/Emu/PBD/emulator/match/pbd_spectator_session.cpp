// The start of a watch, how fast its boundaries run, and a held game's wait for what it shall show.
#include "stdafx.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/match/pbd_spectator_session.h"
#include "Emu/PBD/emulator/match/pbd_spectator_standby.h"
#include "Emu/PBD/emulator/replay/pbd_replay_standby.h"
#include "Emu/PBD/emulator/match/pbd_spectator_boundary_steps.h"
#include "Emu/PBD/emulator/match/pbd_rank_screens.h"
#include "Emu/PBD/emulator/session/pbd_host_pace.h"
#include "Emu/PBD/emulator/session/pbd_memory_wait.h"
#include "Emu/PBD/emulator/session/pbd_launcher_files.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"
#include "Emu/PBD/emulator/session/pbd_setup_checks.h"
#include "Emu/PBD/emulator/session/pbd_emulation_stop.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/session/pbd_supported_title.h"
#include "Emu/RSX/RSXThread.h"
#include "Emu/PBD/emulator/match/pbd_character_rule_native.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"
#include "Emu/PBD/emulator/input/pbd_input_ring.h"

using namespace pbd::session_runtime;

bool pbd::session_runtime::spectator_session::run_boundary(const match_pass& view)
{
	if (spectator.channel)
		return spectator_boundary_steps{*this, *spectator.channel}.run(view);
	return false;
}

// This install's own clean character select at the session's first boundary, before any seed is applied: the checkpoint
// this process booted, the pinned game code and tables, the setup recipe, the scene, the rules and the button maps.
bool pbd::session_runtime::spectator_session::start_clean()
{
	std::array<be_t<u32>, 2> scene{};
	be_t<u8> rounds{};
	const auto identity = Emu.PBDGetCheckpointBootIdentity();
	const auto* recipe = engine.configuration.find("PBD_MATCH_REPLAY_RECIPE_SHA256");
	return identity && identity->emulation_generation == engine.generation && pbd::supported_title::running() &&
	       pbd::hidden_selection::pinned_binary() && pbd::hidden_selection::read_native_tables() && recipe && *recipe &&
	       !engine.next_index && !engine.session.matches &&
	       pbd::guest_memory::read_array(pbd::supported_game::scene_address, scene) && scene[0] == pbd::supported_game::scene::character_select &&
	       scene[1] == pbd::supported_game::scene::nothing_pending &&
	       pbd::guest_memory::access(game_address::rounds_option, &rounds, sizeof(rounds), false) && u8{rounds} == 3 && mapping_matches(0) &&
	       mapping_matches(1);
}

// Catch-up runs at correction pace: frame limit off and one virtual vblank per frame. Under the cover every frame skips
// draws; on screen one frame per live period is drawn.
void pbd::session_runtime::spectator_session::pace(bool fast, bool covered)
{
	auto& watch = spectator;
	// The watcher's steps reach the pacing through its owner, the renderer, which a session cannot start without.
	auto& pacing = rsx::get_current_renderer()->pbd_pacing;
	if (fast != watch.fast)
	{
		watch.fast = fast;
		// Raising vblank alone still leaves flips capped to the display refresh rate.
		g_disable_frame_limit = fast || watch.saved_frame_limit_disabled;
		if (fast)
			pbd::host_pace::run_at(pacing, 960);
		else
			pbd::host_pace::put_back(pacing);
		pacing.armed.store(fast || playback.replay.vblank ? 1u : 0u, std::memory_order_release);
	}
	// A frame without its draw calls still flips, so the guest's flip wait ends at once. The renderer reads the level at the
	// end of each frame for the frame after it.
	const u64 now_us = session_us();
	const u32 live_period_us = 1'000'000u / pbd::host_pace::player(pacing);
	const bool skip = watch.draws.skip(fast, covered, now_us, live_period_us);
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
bool pbd::session_runtime::watcher_mode(const rollback_engine& engine, bool peer_enabled, const replay_state& replay, bool practice_enabled)
{
	return engine.session.enabled && engine.round_lifecycle && engine.checkpoint.tick && engine.session.start_skip && engine.battle_clock.version() == 2 &&
	       engine.session.gate.enabled && !peer_enabled && !engine.correction.enabled && !practice_enabled && !replay.session_replay &&
	       !engine.configuration.launch().replay_game && (!replay.controls || pbd::replay_standby::requested()) && !engine.game_overlay.enabled &&
	       !pbd::set_channel::requested_directory();
}

// The input policy this process runs with, as a set's manifest declares one.
pbd::spectator_standby::policy pbd::session_runtime::watcher_policy(const session_state& session, const battle_clock_state& battle_clock)
{
	return {.start_skip = session.start_skip,
		.exit_gate = session.gate.enabled,
		.battle_clock_version = battle_clock.version(),
		.menu_hash_mask = session.menu_hash_mask};
}

void pbd::rollback_session::configure_spectator(const std::filesystem::path& root)
{
	// The saved view is in place before the watch's first frame.
	pbd::watch_view::start_from_environment();
	m_spectator->saved_frame_limit_disabled = g_disable_frame_limit.load();
	m_spectator->saved_skip_draws = m_engine->pacing.skip_draws.load(std::memory_order_relaxed);
	m_spectator->saved_exact_withhold = m_engine->pacing.suspend_exact_withhold();
	m_engine->session.failstop = true;
	// The shared replay can bind to a live watch after the writer starts. Prepare copies only for a requested trace.
	m_engine->prepare_trace(m_spectator->quiet);
	// A live watcher retires published history; a replay viewer keeps every row for rewind.
	if (!pbd::replay_standby::requested())
		m_engine->rows.roll_watch_history(m_playback->match_replay.requested);
	if (pbd::spectator_standby::requested())
	{
		// The set and its seed come with the bind; everything else is checked now, as for a watcher launched for a set.
		require(session_runtime::watcher_mode(*m_engine, m_match->peer.enabled, m_playback->replay, m_practice->enabled) && !m_engine->session.seed_set,
			"spectator_standby_conflict");
		m_spectator->standby = root;
		return;
	}
	auto manifest = pbd::launcher_files::read_published([&]
		{
			return pbd::spectator::read_manifest(root);
		});
	if (!manifest.value)
		pbd_session_log.error("Spectator: the session file was refused (%s).", manifest.error);
	require(manifest.value.has_value(), "spectator_manifest_invalid");
	const char* refusal =
		session_runtime::accept_spectator(*m_engine, m_match->peer.enabled, m_playback->replay, *m_practice, *m_spectator, root, std::move(*manifest.value));
	require(!refusal, refusal);
}

const char* pbd::session_runtime::accept_spectator(rollback_engine& engine, bool peer_enabled, const replay_state& replay, practice_state& practice,
	spectator_state& spectator, const std::filesystem::path& root, pbd::spectator::manifest&& manifest)
{
	if (!watcher_mode(engine, peer_enabled, replay, practice.enabled) || !engine.session.seed_set || engine.session.seed != manifest.seed)
		return "spectator_mode_conflict";
	if (!lobby_executable_matches(manifest.emulator))
		return "spectator_emulator_build_mismatch";
	if (const char* refusal = pbd::spectator_standby::policy_refusal(watcher_policy(engine.session, engine.battle_clock), manifest))
		return refusal;
	pbd::character_rule::configure(engine.generation, manifest.ban_jinpachi);
	if (!manifest.start_capsule.empty() &&
		!engine.direct_match.configure_capsule_start(engine.generation, !peer_enabled && !replay.session_replay && !practice.enabled,
			engine.session.seed, manifest.watch_source_game, manifest.start_capsule, manifest.watch_paired))
		return engine.direct_match.refusal();
	spectator.channel = std::make_unique<pbd::spectator::local_channel>(root, std::move(manifest), true);
	if (!spectator.channel->healthy())
		return "spectator_channel_invalid";
	configure_throw_break_playback(engine.direct_match, engine.throw_break, peer_enabled, practice, spectator);
	return diagnostic_hooks::open_spectator_trace(spectator);
}

namespace pbd::session_runtime
{
	namespace
	{
		// A held game's looks for a file that the launcher has still to write.
		struct file_wait
		{
			enum class step
			{
				look_again,
				refused, // the file is there and cannot be read
				stopped
			};
			ppu_thread& ppu;
			u32 looks = 0;

			// Waits a little after a look that failed with `error`, while the window goes on drawing.
			step after(std::string_view error)
			{
				if (!pbd::launcher_files::look_again(error))
					return step::refused;
				if (pbd_emulation_stopping(ppu))
					return step::stopped;
				if (++looks % 10 == 0)
					rsx::set_native_ui_flip();
				sleep_unlocked(ppu, std::chrono::milliseconds(10));
				return step::look_again;
			}
		};

		// A game that starts before the launcher knows what it is for. It proves its clean start, reports it, and holds its
		// first boundary until the launcher binds it to a set or to a recorded game. run, end and the bind functions return
		// true when the game ended instead.
		struct held_start
		{
			spectator_session& watch;
			const std::filesystem::path root;
			const session_clock::time_point from = session_clock::now();

			u64 waited_ms() const
			{
				return static_cast<u64>(std::chrono::duration_cast<std::chrono::milliseconds>(session_clock::now() - from).count());
			}

			bool end(const char* reason, u32 how = guard_failed)
			{
				namespace standby = pbd::spectator_standby;
				namespace files = pbd::launcher_files;
				reason = files::end_reason(reason, how == emulation_stopped && pbd::session_mode::window_closed_by_player());
				files::publish(root / standby::end_file, files::ended_text(standby::schema, reason, waited_ms()));
				pbd_session_log.warning("Spectator standby ended unbound after %u ms: %s", waited_ms(), reason);
				if (how == guard_failed)
					watch.end_at_guard(reason, guard_record::detail);
				else
					watch.finish(how);
				return true;
			}

			bool run()
			{
				namespace standby = pbd::spectator_standby;
				auto& engine = watch.engine;
				const auto identity = Emu.PBDGetCheckpointBootIdentity();
				if (!watch.start_clean() || executable_sha256().empty())
					return end("clean_start_unverified");
				const standby::ready ready{engine.generation, watch.ppu.id, identity->sha256, executable_sha256(),
					engine.configuration.find("PBD_MATCH_REPLAY_RECIPE_SHA256"), watcher_policy(engine.session, engine.battle_clock)};
				if (!pbd::launcher_files::publish(root / standby::ready_file, standby::ready_text(ready)))
					return end("report_publish_failed");
				pbd_session_log.notice("Spectator standby: clean character select proved; waiting for a set.");
				return pbd::replay_standby::requested() ? bind_replay_or_set(ready) : bind_set();
			}

			// A game held for a replay may be held for a set as well. The launcher then writes the file of the one it wants.
			bool bind_replay_or_set(const pbd::spectator_standby::ready& ready)
			{
				using namespace pbd::replay_standby;
				const auto exists = [&](std::string_view file, std::error_code& ec)
				{
					return std::filesystem::exists(root / file, ec);
				};
				file_wait waiting{watch.ppu};
				for (;;)
				{
					auto binding = pbd::replay_standby::read(root);
					const auto choice = shared() ? shared_choice(binding.value.has_value(), exists) : bind_choice::replay;
					if (choice == bind_choice::conflict)
						return end("standby_bind_conflict");
					if (choice == bind_choice::watch)
					{
						watch.watch_live_set();
						return bind_set();
					}
					if (choice == bind_choice::replay && binding.value)
						return bind_replay(*binding.value, ready);
					const char* error = choice == bind_choice::read_failed ? "read_failed" : binding.error;
					const auto next = waiting.after(error);
					if (next == file_wait::step::refused)
						return end(error);
					if (next == file_wait::step::stopped)
						return end("emulation_stopped", emulation_stopped);
				}
			}

			bool bind_replay(const pbd::replay_standby::bind_record& bound, const pbd::spectator_standby::ready& ready)
			{
				if (const char* refusal = pbd::replay_standby::identity_refusal(bound, ready))
					return end(refusal);
				if (watch.engine.session.seed_set)
					return end("replay_start_conflict");
				if (!watch.engine.direct_match.configure_file(
						watch.engine.generation, watcher_mode(watch.engine, watch.match.peer.enabled, watch.playback.replay, watch.practice.enabled), bound.seed, bound.file, bound.replay))
					return end(watch.engine.direct_match.refusal());
				configure_throw_break_playback(watch.engine.direct_match, watch.engine.throw_break, watch.match.peer.enabled, watch.practice, watch.spectator);
				watch.engine.session.seed = bound.seed;
				watch.engine.session.seed_set = true;
				// Display only: the set score going into this game, and the view the player saved since this game booted.
				pbd::try_optional([&]
					{
						if (const auto set = pbd::json::read_text(root / pbd::replay_set::file_name); set.value)
							watch.playback.replay.set = pbd::replay_set::parse(*set.value, bound.replay);
					});
				pbd::watch_view::bind_view(root);
				if (!pbd::replay_standby::bind_presentation(root, bound))
					return end("replay_standby_presentation_conflict");
				if (!pbd::launcher_files::publish(root / pbd::replay_standby::bound_file, pbd::replay_standby::bound_text(bound)))
					return end("replay_standby_report_failed");
				pbd_session_log.notice("Replay standby: completed game bound after %u ms.", waited_ms());
				return false;
			}

			bool bind_set()
			{
				auto manifest = pbd::spectator::read_manifest(root);
				for (file_wait waiting{watch.ppu}; !manifest.value; manifest = pbd::spectator::read_manifest(root))
				{
					const auto next = waiting.after(manifest.error);
					if (next == file_wait::step::refused)
					{
						pbd_session_log.error("Spectator standby: the bound manifest was refused (%s).", manifest.error);
						return end("spectator_manifest_invalid");
					}
					if (next == file_wait::step::stopped)
						return end("emulation_stopped", emulation_stopped);
				}
				// A standby starts without PBD_MATCH_SEED, so the first fight frame's reseed needs the bound set's seed here.
				if (!pbd::fn_hook::bind_match_seed(manifest.value->seed))
					return end("spectator_seed_bind_failed");
				pbd::watch_view::bind_view(root);
				watch.engine.session.seed = manifest.value->seed;
				watch.engine.session.seed_set = true;
				if (const char* refusal = accept_spectator(watch.engine, watch.match.peer.enabled, watch.playback.replay, watch.practice, watch.spectator, root, std::move(*manifest.value)))
					return end(refusal);
				if (pbd::replay_standby::shared() && !pbd::held_presentation::output().bound())
					return end("spectator_standby_presentation_conflict");
				pbd::held_presentation::output().give();
				pbd_session_log.notice("Spectator standby: bound to a set after %u ms; the start sync applies its seed.", waited_ms());
				return false;
			}
		};
	} // namespace
} // namespace pbd::session_runtime

bool pbd::session_runtime::spectator_session::hold_standby()
{
	if (!spectator.standby)
		return false;
	return held_start{*this, *std::exchange(spectator.standby, std::nullopt)}.run();
}

// A held replay game bound to a live set instead: it watches like an ordinary watcher, with rolling history.
void pbd::session_runtime::spectator_session::watch_live_set()
{
	playback.replay.controls = false;
	playback.replay.takeover = false;
	playback.replay.takeover_fast = false;
	playback.rewind.enabled = false;
	engine.pacing.suspend_exact_withhold();
	engine.rows.roll_watch_history(playback.match_replay.requested);
}
