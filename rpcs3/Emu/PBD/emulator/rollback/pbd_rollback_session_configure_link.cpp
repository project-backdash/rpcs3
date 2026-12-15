// configure()'s steps for a session and its peer link: the session switches, the peer parameters and socket, and the
// thread that receives the other peer's datagrams.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/display/pbd_held_presentation.h"
#include "Emu/PBD/core/input/pbd_input_script_format.h"
#include "Emu/PBD/core/input/pbd_match_bind.h"
#include "Emu/PBD/core/session/pbd_match_return.h"
#include "Emu/PBD/core/session/pbd_stop_request.h"
#include "Emu/PBD/emulator/match/pbd_spectator_standby.h"
#include "Emu/Cell/Modules/pbd_input_script_runtime.h"

void pbd_flip_forget_owed(); // sys_rsx.cpp

#if defined(_WIN32) || defined(__linux__)
#include "Emu/PBD/emulator/session/pbd_session_options.h"
#include "Emu/PBD/emulator/peer/pbd_peer_configuration.h"
#include "Emu/PBD/emulator/peer/pbd_peer_receiver.h"

namespace
{
	// The old guest is fully torn down before any setting changes. The executable and its private profile stay owned.
	void watch_match_return(std::filesystem::path root, pbd_checkpoint_boot_identity checkpoint)
	{
		std::thread([root = std::move(root), checkpoint = std::move(checkpoint)]
			{
				try
				{
					const auto generation = std::to_string(checkpoint.emulation_generation);
					while (static_cast<u64>(Emu.GetEmulationIdentifier()) == checkpoint.emulation_generation && !Emu.IsStopped())
					{
						auto text = pbd::json::detail::read_text(root / "match-return.json");
						if (text.value)
						{
							auto parsed = pbd::match_return::parse(*text.value, generation, checkpoint.sha256, checkpoint.path);
							if (!parsed.value)
							{
								// The watch ends here: a request this game cannot take is not waited on again.
								pbd_session_log.error("Warm game: the return request was refused (%s).", parsed.error);
								return;
							}
							Emu.CallFromMainThread([root, checkpoint, generation, request = std::move(*parsed.value)]
								{
									if (static_cast<u64>(Emu.GetEmulationIdentifier()) != checkpoint.emulation_generation ||
										Emu.IsStopped() || Emu.after_kill_callback)
										return;
									pbd::held_presentation::output().park(true);
									Emu.after_kill_callback = [root, generation, request]
									{
										// The next set's seed bind and every reseed count start from a fresh game's values.
										if (!pbd::fn_hook::reset_for_next_game())
										{
											Emu.Quit(true);
											return;
										}
										pbd_flip_forget_owed();
										for (const auto& [key, value] : request.environment)
											if (!pbd::env::set_utf8(key, value))
											{
												Emu.Quit(true);
												return;
											}
										pbd::held_presentation::output().rearm();
										if (!pbd::spectator_standby::publish(root / "match-released.json",
												"{\"schema\":\"pbd-match-released-1\",\"nativeGeneration\":" + pbd::json::quoted(generation) +
													",\"channel\":" + pbd::json::quoted(request.channel) + "}\n"))
										{
											Emu.Quit(true);
											return;
										}
										Emu.SetForceBoot(true);
										if (Emu.BootGame(request.checkpoint, "", true, cfg_mode::custom_selection, request.config) != game_boot_result::no_errors)
											Emu.Quit(true);
									};
									Emu.Kill(false);
								});
							return;
						}
						std::this_thread::sleep_for(std::chrono::milliseconds(100));
					}
				}
				catch (...)
				{
					pbd_session_log.error("Warm game: the return request could not be read.");
				}
			})
			.detach();
	}
} // namespace

#include "Emu/PBD/emulator/session/pbd_match_standby_steps.h"

void pbd::rollback_session::configure_session()
{
	session_configuration{*m_engine, *m_playback}.run();
}

void pbd::rollback_session::configure_peer(const match_bind::configuration* bound)
{
	peer_configuration{*m_engine, *m_match, *m_playback, *m_practice, bound}.run();
}

void pbd::session_runtime::start_peer_receiver(rollback_engine& engine, peer_match& match)
{
	if (match.peer.enabled)
	{
		match.peer.rx.thread = std::thread([&engine, &match]
			{
				peer_receiver{match.peer, engine.checkpoint.capture_directory, static_cast<pbd::socket::handle>(match.peer.link.socket_handle), engine.session.enabled && engine.session.failstop}.run();
			});
	}
}
#endif

bool pbd::session_runtime::boundary::match_standby()
{
#if defined(_WIN32) || defined(__linux__)
	if (!match.lobby.match_standby || pc != pcs[0] || engine.update_active || engine.reexecution.active)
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
	if (match.lobby.local_standby_done || pc != pcs[0] || engine.update_active || engine.reexecution.active)
		return false;
	const auto root = pbd::env::path("PBD_LOCAL_STANDBY_CHANNEL");
	if (root.empty())
		return false;
	match.lobby.local_standby_done = true;
	const auto end = [&]
	{
		finish(guard_failed);
		engine.end_callback();
		return true;
	};
	try
	{
		// From this boundary's entry the held game's reader answers STOP, paused or not.
		const auto stop = pbd::stop_request::session_path();
		const char* token = pbd::env::find("PBD_LOCAL_STANDBY_TOKEN");
		u32 scene = 0, subscene = 0;
		if (!token || std::string_view(token).size() != 36 || !root.is_absolute() || match.peer.enabled || match.lobby.match_standby ||
			(!practice.rewind && !engine.direct_match.enabled()) ||
			!read_word(pbd::supported_game::scene_address, scene) || !read_word(pbd::supported_game::subscene_address, subscene) ||
			scene != 3 || subscene != 44 || executable_sha256().empty())
			return end();
		vm::temporary_unlock(ppu);
		pbd::held_presentation::output().park(true);
		if (!Emu.Pause(false, false))
			return end();
		const std::string generation = std::to_string(engine.generation);
		if (!pbd::spectator_standby::publish(root / "local-ready.json",
				"{\"schema\":\"pbd-local-standby-1\",\"token\":" + pbd::json::quoted(token) +
					",\"nativeGeneration\":" + pbd::json::quoted(generation) + ",\"emulatorSha256\":" +
					pbd::json::quoted(executable_sha256()) + "}\n"))
			return end();
		pbd_session_log.notice("Local game: parked at character select (generation %u).", engine.generation);
		pbd::spectator_standby::bind_wait waiting;
		for (;;)
		{
			if (pbd_emulation_stopping(ppu) || (!stop.empty() && std::filesystem::exists(stop)))
				return end();
			auto request = pbd::json::detail::read_text(root / "local-activate.json");
			if (request.value)
			{
				const auto parsed = pbd::json::detail::json_parser(*request.value).parse();
				if (!parsed.value)
					return end();
				const auto& value = *parsed.value;
				if (value.kind != pbd::json::json_kind::object || value.fields.size() != 3 ||
					!pbd::json::detail::is(value.find("schema"), "pbd-local-activate-1") ||
					!pbd::json::detail::is(value.find("token"), token) ||
					!pbd::json::detail::is(value.find("nativeGeneration"), generation))
					return end();
				if (!pbd::held_presentation::output().bound(pbd::held_presentation::purpose::local))
					return end();
				pbd::held_presentation::output().park(false);
				pbd::host::normal_priority();
				Emu.Resume();
				pbd_session_log.notice("Local game: activated at character select.");
				return false;
			}
			if (!waiting.again(request.error, session_clock::now()))
				return end();
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
		}
	}
	catch (...)
	{
		return end();
	}
#else
	return false;
#endif
}
