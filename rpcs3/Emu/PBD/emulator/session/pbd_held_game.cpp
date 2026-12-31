// A game held for its match: it waits for the launcher's bind, starts the match or the watch it names, and after the set
// is replaced by the next one. A Practice or replay game held on this PC alone waits here as well.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/display/pbd_held_presentation.h"
#include "Emu/PBD/core/display/pbd_watch_view.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/match/pbd_match_bind.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/session/pbd_match_return.h"
#include "Emu/PBD/core/session/pbd_stop_request.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "Emu/PBD/emulator/display/pbd_present_identity.h"
#include "Emu/PBD/emulator/match/pbd_spectator_session.h"
#include "Emu/PBD/emulator/match/pbd_spectator_standby.h"
#include "Emu/Memory/vm_locking.h"
#include "Emu/RSX/RSXThread.h"
#include "Input/pad_thread.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"
#include "Emu/PBD/emulator/session/pbd_launcher_files.h"
#include "Emu/PBD/emulator/session/pbd_memory_wait.h"
#include "Emu/PBD/emulator/session/pbd_upstream_counters.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"
#include "Emu/PBD/emulator/session/pbd_setup_checks.h"
#include "Emu/PBD/emulator/session/pbd_emulation_stop.h"

#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>

using namespace pbd::session_runtime;

#if defined(_WIN32) || defined(__linux__)
#include "Emu/PBD/emulator/peer/pbd_peer_configuration.h"
#include "Emu/PBD/core/input/pbd_match_pad.h"
#include "Emu/PBD/core/display/pbd_shader_build.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"

namespace
{
	void wait_for_status()
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(25));
	}

	bool held_stop(ppu_thread& ppu, const std::filesystem::path& stop, std::error_code& error)
	{
		return pbd_emulation_stopping(ppu) || (!stop.empty() && std::filesystem::exists(stop, error));
	}

	bool held_cancelled(ppu_thread& ppu, const std::filesystem::path& stop)
	{
		return pbd::launcher_files::known_status([&](std::error_code& error)
			{
				return held_stop(ppu, stop, error);
			},
			wait_for_status);
	}

	// Runs once the old guest is fully torn down, before any setting changes. The executable and its private profile stay
	// owned. False when the next game could not be started.
	bool boot_next_game(const std::filesystem::path& root, const std::string& generation, const pbd::match_return::request& request)
	{
		// The next set's seed bind and every reseed count start from a fresh game's values.
		if (!pbd::fn_hook::reset_for_next_game())
			return false;
		pbd_flip_forget_owed();
		if (!pbd::env::set_utf8(request.environment))
			return false;
		// The renderer that read the old labels has ended. A label lost there must not keep the next game hidden.
		pbd::frame_presentation::frame_tags.reset();
		pbd::held_presentation::output().rearm();
		pbd::watch_view::next_game();
		if (!pbd::launcher_files::publish(root / "match-released.json",
				pbd::json::object_writer{}
					.string("schema", "pbd-match-released-1")
					.string("nativeGeneration", generation)
					.string("channel", request.channel)
					.line()))
			return false;
		Emu.SetForceBoot(true);
		return Emu.BootGame(request.checkpoint, "", true, cfg_mode::custom_selection, request.config) == game_boot_result::no_errors;
	}

	// The request the launcher left in match-return.json, or the reason this game cannot take it.
	pbd::json::result<pbd::match_return::request> read_return_request(const std::string& text, const pbd_checkpoint_boot_identity& checkpoint)
	{
		auto parsed = pbd::match_return::parse(text, std::to_string(checkpoint.emulation_generation), checkpoint.sha256, checkpoint.path);
		if (parsed.value)
			if (const auto fixed = pbd::match_return::fixed_switch_changed(*parsed.value, pbd::configuration::current()); !fixed.empty())
				return {{}, std::string(fixed) + " needs a new process"};
		return parsed;
	}

	// On the main thread: ends the game that is running and starts the next one in the same process.
	void replace_game(const std::filesystem::path& root, const pbd_checkpoint_boot_identity& checkpoint, const pbd::match_return::request& request)
	{
		if (static_cast<u64>(Emu.GetEmulationIdentifier()) != checkpoint.emulation_generation || Emu.IsStopped() || Emu.after_kill_callback)
			return;
		pbd::held_presentation::output().park(true);
		Emu.after_kill_callback = [root, generation = std::to_string(checkpoint.emulation_generation), request]
		{
			if (!boot_next_game(root, generation, request))
				Emu.Quit(true);
		};
		Emu.Kill(false);
	}

	// Holds the game at this boundary while it waits for the launcher. The thread's share of the memory lock is away meanwhile,
	// and it comes back only in go_on(): a paused thread that asks for it waits until the game goes on. A held game that ends
	// instead leaves the callback without it, since the writer finishes the run only once the callback is left.
	bool park(ppu_thread& ppu)
	{
		vm::temporary_unlock(ppu);
		pbd::held_presentation::output().park(true);
		return Emu.Pause(false, false);
	}

	void go_on(ppu_thread& ppu)
	{
		pbd::held_presentation::output().park(false);
		Emu.Resume();
		pbd::take_memory_share(ppu);
	}

	// Waits for the launcher's return request until the game stops. A request this game cannot take ends the wait.
	void watch_match_return(std::stop_token stop, const std::filesystem::path& root, const pbd_checkpoint_boot_identity& checkpoint)
	{
		try
		{
			bool read_failure_named = false;
			std::mutex sleeping;
			std::condition_variable_any woken;
			while (!stop.stop_requested())
			{
				const auto text = pbd::json::read_text(root / "match-return.json");
				if (text.value)
				{
					auto parsed = read_return_request(*text.value, checkpoint);
					if (parsed.value)
						Emu.CallFromMainThread([root, checkpoint, request = std::move(*parsed.value)]
							{
								replace_game(root, checkpoint, request);
							});
					else
						pbd_session_log.error("Warm game: the return request was refused (%s).", parsed.error);
					return;
				}
				if (text.error != "unavailable" && !std::exchange(read_failure_named, true))
					pbd_session_log.warning("Warm game: the return request cannot be read yet (%s).", text.error);
				std::unique_lock lock(sleeping);
				woken.wait_for(lock, stop, std::chrono::milliseconds(100), []
					{
						return false;
					});
			}
		}
		catch (...)
		{
			pbd_session_log.error("Warm game: the return request could not be read.");
		}
	}
} // namespace

namespace pbd::session_runtime
{
	// A held game parked at its first boundary until the launcher binds it to a set as a player or a watcher.
	struct match_standby_steps : boundary
	{
		match_standby_steps(boundary call, const std::filesystem::path& directory, const session_clock::time_point& from)
			: boundary(call), root(directory), started(from) {}

		const std::filesystem::path& root;
		const session_clock::time_point& started;

		bool run()
		{
			try
			{
				const auto stop = pbd::stop_request::session_path();
				if (!watcher().start_clean() || engine.session.start_synced || match.peer.enabled || match.lobby.channel || executable_sha256().empty())
					return end("clean_start_unverified", guard_failed);
				const auto checkpoint = Emu.PBDGetCheckpointBootIdentity();
				const pbd::match_bind::identity expected{engine.generation, checkpoint->sha256, executable_sha256(),
					pbd::configuration::current().find("PBD_MATCH_REPLAY_RECIPE_SHA256")};
				const bool assign_side = []
				{
					std::lock_guard lock(pad::g_pad_mutex);
					const auto handler = pad::get_pad_thread(true);
					return handler && handler->match_side_available();
				}();
				if (!park(ppu))
					return end("match_standby_pause_failed", guard_failed);
				if (!pbd::launcher_files::publish(root / "match-standby.json", pbd::match_bind::ready_text(expected, assign_side)))
					return end("match_standby_report_failed", guard_failed);
				const pbd::spectator_standby::ready watch_ready{engine.generation, ppu.id, checkpoint->sha256,
					executable_sha256(), expected.recipe, watcher_policy(engine.session, engine.battle_clock)};
				if (!pbd::launcher_files::publish(root / pbd::spectator_standby::ready_file, pbd::spectator_standby::ready_text(watch_ready)))
					return end("watch_standby_report_failed", guard_failed);
				pbd_session_log.notice("Warm game: parked at boundary 0 (generation %u).", engine.generation);
				bool watching = false;
				const auto cancelled = [&](std::error_code& error)
				{
					return held_stop(ppu, stop, error);
				};
				const auto exists = [&](const char* name, std::error_code& error)
				{
					return std::filesystem::exists(root / name, error);
				};
				for (;;)
				{
					using pbd::launcher_files::held_choice;
					const auto next = pbd::launcher_files::choose_bind(watching, cancelled, exists, wait_for_status);
					if (next == held_choice::cancelled)
					{
						// A parked match belongs to the watch once its manifest has been published.
						std::error_code ignored;
						const bool watch_closed = pbd::session_mode::window_closed_by_player() &&
						                          (watching || exists("spectator-session.json", ignored));
						return end(pbd::launcher_files::end_reason("match_standby_cancelled", watch_closed), user_stopped);
					}
					if (next == held_choice::conflict)
						return end("watch_bind_conflict", guard_failed);
					if (next == held_choice::watch)
					{
						if (const auto result = activate_spectator(*checkpoint))
							return *result;
						std::this_thread::sleep_for(std::chrono::milliseconds(50));
						continue;
					}
					auto text = pbd::json::read_text(root / "match-bind.json");
					if (text.value)
						return activate_match(*text.value, expected, *checkpoint, assign_side, stop);
					if (!pbd::launcher_files::look_again(text.error))
						return end("match_bind_read_failed", guard_failed);
					std::this_thread::sleep_for(std::chrono::milliseconds(50));
				}
			}
			catch (const session_error& error)
			{
				return end(error.message, guard_failed);
			}
			catch (...)
			{
				pbd_session_log.error("Warm game: the match could not be set up: %s", pbd::current_exception_text());
				return end("match_bind_setup_failed", guard_failed);
			}
		}

		bool wait_activation(const pbd::match_bind::configuration& bound, const pbd::match_bind::identity& expected, const std::filesystem::path& stop)
		{
			if (bound.activate)
			{
				const auto deadline = session_clock::now() + std::chrono::seconds(10);
				for (;;)
				{
					if (held_cancelled(ppu, stop))
						return end("match_activation_cancelled", user_stopped);
					auto request = pbd::json::read_text(root / "match-activate.json");
					if (request.value)
					{
						if (!pbd::match_bind::activates(*request.value, expected, bound.set_id))
							return end("match_activation_mismatch", guard_failed);
						break;
					}
					if (!pbd::launcher_files::look_again(request.error) || session_clock::now() >= deadline)
						return end("match_activation_timeout", guard_failed);
					wait_for_status();
				}
			}
			return false;
		}

		std::optional<bool> activate_spectator(const pbd_checkpoint_boot_identity& checkpoint)
		{
			if (!watcher().start_clean())
				return end("watch_bind_conflict", guard_failed);
			auto manifest = pbd::spectator::read_manifest(root);
			if (!manifest.value)
			{
				// The file is there. Another program can still hold it, but once seen it may not disappear.
				if (std::string_view(manifest.error) == "read_failed")
					return std::nullopt;
				pbd_session_log.error("Warm game: the spectator session file was refused (%s).", manifest.error);
				return end("watch_bind_invalid", guard_failed);
			}
			// No tick has run. The watcher consumes confirmed input and never owns a prediction ring or a fighter's menu.
			engine.correction.enabled = false;
			engine.checkpoint.ring.clear();
			engine.game_overlay.enabled = false;
			match.peer.live.enabled = false;
			// The players' held games bind this seed before the first fight frame reseeds the generator; so must the watcher.
			if (!pbd::fn_hook::bind_match_seed(manifest.value->seed))
				return end("watch_seed_bind_failed", guard_failed);
			engine.session.seed = manifest.value->seed;
			engine.session.seed_set = true;
			spectator.saved_frame_limit_disabled = g_disable_frame_limit.load();
			spectator.saved_skip_draws = engine.pacing.skip_draws.load(std::memory_order_relaxed);
			spectator.saved_exact_withhold = engine.pacing.suspend_exact_withhold();
			engine.session.failstop = true;
			if (const char* refusal = accept_spectator(engine, match.peer.enabled, playback.replay, practice, spectator, root, std::move(*manifest.value)))
				return end(refusal, guard_failed);
			pbd::watch_view::bind_view(root);
			if (!pbd::held_presentation::output().bound_watch())
				return end("watch_presentation_bind_failed", guard_failed);
			resume_bound(checkpoint);
			return false;
		}

		void resume_bound(const pbd_checkpoint_boot_identity& checkpoint)
		{
			go_on(ppu);
			if (!match.lobby.start_return_watch(watch_match_return, root, checkpoint))
				pbd_session_log.warning("Warm game: the return watcher could not start.");
		}

		bool activate_match(const std::string& text, const pbd::match_bind::identity& expected, const pbd_checkpoint_boot_identity& checkpoint,
			bool assign_side, const std::filesystem::path& stop)
		{
			auto bound = pbd::match_bind::parse(text, expected);
			if (!bound.value || !watcher().start_clean())
			{
				pbd_session_log.error("Warm game: the match was refused (%s).", bound.value ? "this game has already started" : bound.error);
				return end("match_bind_unverified", guard_failed);
			}
			if (!pbd::fn_hook::bind_match_seed(bound.value->seed))
				return end("match_seed_bind_failed", guard_failed);
			engine.session.seed = bound.value->seed;
			engine.session.seed_set = true;
			if (bound.value->activate)
				match.lobby.match_spectator_from_start = bound.value->spectator_from_start;
			configure_peer(engine, match, playback, practice, &*bound.value);
			configure_lobby_channel(engine, match, playback, practice, root, true);
			if (playback.match_replay.requested && !playback.match_replay.attempted)
				configure_match_replay(engine, playback);
			if (match.lobby.channel->identity().set_id != bound.value->set_id)
				return end("match_bind_set_mismatch", guard_failed);
			// The live port check is delayed along with its assigned side; an absent real device never starts a match.
			if (match.peer.live.enabled)
			{
				const auto result = pbd::match_pad::await_player([&]
					{
						std::lock_guard lock(pad::g_pad_mutex);
						if (const auto handler = pad::get_pad_thread(true))
						{
							if (assign_side && !handler->bind_match_side(match.peer.role))
								return false;
							assign_side = false;
							const auto& owned = handler->GetPads()[match.peer.role];
							return owned && owned->is_connected() && !owned->ldd && owned->m_pad_handler != pad_handler::null;
						}
						return false;
					},
					[]
					{
						std::lock_guard lock(pad::g_pad_mutex);
						const auto handler = pad::get_pad_thread(true);
						return handler && handler->controller_asleep();
					},
					[&]
					{
						return held_cancelled(ppu, stop);
					},
					wait_for_status, [&](bool wanted)
					{
						if (wanted)
							pbd_session_log.notice("Warm game: waiting for the assigned controller to reconnect.");
						pbd::launcher_files::controller_wait(engine.status_directory, engine.generation, match.peer.session, match.peer.role, wanted);
					});
				if (result != pbd::match_pad::connection_result::ready)
					return end(result == pbd::match_pad::connection_result::cancelled ? "match_controller_wait_cancelled" : "match_controller_wait_timeout",
						result == pbd::match_pad::connection_result::cancelled ? user_stopped : setup_failed);
			}
			configure_live_recording(engine, match, playback, practice);
			if (engine.live_stats)
				engine.live_pub.configure(
					{pbd::live_stats::mode_session, match.peer.delay.input_delay, match.peer.link.route == pbd::peer_endpoint::route::relay});
			start_peer_receiver(engine.checkpoint, engine.session, match.peer);
			// Fixed picks hide the checkpoint select until VS; lobby picks must show the select as soon as play resumes.
			if (!pbd::held_presentation::output().bound_match(match.lobby.preselect))
				return end("match_presentation_bind_failed", guard_failed);
			if (!pbd::launcher_files::publish(root / "match-bound.json", pbd::match_bind::bound_text(expected, bound.value->set_id, &*bound.value)))
				return end("match_bind_report_failed", guard_failed);
			if (wait_activation(*bound.value, expected, stop))
				return true;
			resume_bound(checkpoint);
			pbd::try_optional([&]
				{
					pbd_session_log.notice("Warm game: activated set %s at boundary 0; %s.", bound.value->set_id,
						pbd::shader_build::prebuild_text(pbd::shader_build::renderer().read()));
				});
			return false;
		}

		bool end(const char* reason, u32 how)
		{
			if (how == setup_failed)
				engine.setup_failure = reason;
			const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(session_clock::now() - started).count();
			pbd::launcher_files::publish(root / "match-standby-end.json",
				pbd::launcher_files::ended_text(pbd::match_bind::standby_schema, reason, static_cast<u64>(waited)));
			pbd_session_log.warning("Warm game: ended before its match after %d ms: %s", waited, reason);
			if (how == guard_failed)
				end_at_guard(reason);
			else
				finish(how);
			return true;
		}
	};
} // namespace pbd::session_runtime
#endif

bool pbd::session_runtime::boundary::match_standby()
{
#if defined(_WIN32) || defined(__linux__)
	if (!match.lobby.match_standby || !fresh_boundary())
		return false;
	const auto root = *std::exchange(match.lobby.match_standby, std::nullopt);
	const auto started = session_clock::now();
	return match_standby_steps{*this, root, started}.run();
#else
	return false;
#endif
}

bool pbd::session_runtime::boundary::local_standby()
{
#if defined(_WIN32) || defined(__linux__)
	if (match.lobby.local_standby_done || !fresh_boundary())
		return false;
	const auto root = pbd::configuration::current().path("PBD_LOCAL_STANDBY_CHANNEL");
	if (root.empty())
		return false;
	match.lobby.local_standby_done = true;
	const auto end = [&](const char* reason)
	{
		pbd_session_log.warning("Local game: ended before it was activated: %s", reason);
		end_at_guard(reason);
		return true;
	};
	try
	{
		// From this boundary's entry the held game's reader answers STOP, paused or not.
		const auto stop = pbd::stop_request::session_path();
		const char* token = pbd::configuration::current().find("PBD_LOCAL_STANDBY_TOKEN");
		const bool channel_named = token && std::string_view(token).size() == 36 && root.is_absolute();
		// Practice or a replay, on this PC alone.
		const bool local_mode = (practice.enabled || engine.direct_match.enabled()) && !match.peer.enabled && !match.lobby.match_standby;
		u32 scene = 0, subscene = 0;
		const bool character_select = read_word(pbd::supported_game::scene_address, scene) && read_word(pbd::supported_game::subscene_address, subscene) &&
		                              scene == pbd::supported_game::scene::character_select && subscene == pbd::supported_game::scene::nothing_pending;
		if (!channel_named)
			return end("local_standby_channel_invalid");
		if (!local_mode)
			return end("local_standby_mode_invalid");
		if (!character_select || executable_sha256().empty())
			return end("local_standby_start_unverified");
		if (!park(ppu))
			return end("local_standby_pause_failed");
		const std::string generation = std::to_string(engine.generation);
		if (!pbd::launcher_files::publish(root / "local-ready.json",
				pbd::json::object_writer{}
					.string("schema", "pbd-local-standby-1")
					.string("token", token)
					.string("nativeGeneration", generation)
					.string("emulatorSha256", executable_sha256())
					.line()))
			return end("local_standby_report_failed");
		pbd_session_log.notice("Local game: parked at character select (generation %u).", engine.generation);
		for (;;)
		{
			if (held_cancelled(ppu, stop))
			{
				finish(user_stopped);
				return true;
			}
			auto request = pbd::json::read_text(root / "local-activate.json");
			if (request.value)
			{
				const auto parsed = pbd::json::json_parser(*request.value).parse();
				if (!parsed.value)
					return end("local_activation_invalid");
				const auto& value = *parsed.value;
				if (value.kind != pbd::json::json_kind::object || value.fields.size() != 3 ||
					!pbd::json::is(value.find("schema"), "pbd-local-activate-1") ||
					!pbd::json::is(value.find("token"), token) ||
					!pbd::json::is(value.find("nativeGeneration"), generation))
					return end("local_activation_mismatch");
				if (!pbd::held_presentation::output().bound(pbd::held_presentation::purpose::local))
					return end("local_presentation_bind_failed");
				pbd::host::normal_priority();
				go_on(ppu);
				pbd_session_log.notice("Local game: activated at character select.");
				return false;
			}
			if (!pbd::launcher_files::look_again(request.error))
				return end("local_activation_read_failed");
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
		}
	}
	catch (...)
	{
		pbd_session_log.error("Local game standby failed: %s", pbd::current_exception_text());
		return end("local_standby_failed");
	}
#else
	return false;
#endif
}
