// configure()'s session step: the switches of a session and of the replay controls that run in one.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/replay/pbd_replay_session.h"
#include "Emu/PBD/core/input/pbd_input_script_format.h"
#include "Emu/PBD/core/replay/pbd_replay_capture.h"
#include "Emu/PBD/core/session/pbd_diagnostic_harness.h"
#include "Emu/PBD/emulator/session/pbd_setup_checks.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>

#if defined(_WIN32) || defined(__linux__)
using namespace pbd::session_runtime;

namespace
{
	struct session_configuration
	{
		rollback_engine& engine;
		replay_playback& playback;

		u32 number(const char* name, u32 fallback, unsigned base = 10)
		{
			const auto text = engine.configuration.find_native(name);
			if (!text || !*text)
				return fallback;
			u32 value = 0;
			require(pbd::env::parse_u32(text, value, base), name);
			return value;
		}

		bool on(const char* name) const
		{
			return switch_is(engine.configuration.find_native(name), "1");
		}

		void run()
		{
			if (engine.launch.direct() || on("PBD_SESSION"))
			{
				require(engine.round_lifecycle, "session_requires_round_lifecycle");
				engine.session.enabled = true;
				if (engine.launch.direct())
				{
					engine.session.start_skip = engine.session.failstop = true;
					engine.session.gate.enabled = engine.launch.exit_gate;
					engine.session.gate.lag = pbd::session_policy::gate_lag;
				}
				if (on("PBD_SESSION_MASK_START"))
					engine.session.mask_start = true;
				if (on("PBD_SESSION_START_SKIP"))
				{
					engine.session.start_skip = true;
					engine.session.mask_start = false;
				}
				if (on("PBD_SESSION_FAILSTOP"))
					engine.session.failstop = true;
				if (const auto mask = engine.configuration.find_native("PBD_SESSION_MENU_HASH"); mask && *mask)
				{
					engine.session.menu_hash_mask = number("PBD_SESSION_MENU_HASH", 7, 0);
					require(engine.session.menu_hash_mask <= 7, "session_menu_hash_invalid");
				}
				if (const auto seed = engine.configuration.find_native("PBD_MATCH_SEED"); seed && *seed)
				{
					engine.session.seed = number("PBD_MATCH_SEED", 0, 0);
					engine.session.seed_set = true;
				}
#ifdef PBD_DIAGNOSTIC_BUILD
				configure_diagnostic_session();
#endif
				if (on("PBD_SESSION_EXIT_GATE"))
					engine.session.gate.enabled = true;
				diagnostic_hooks::configure_replay_script(engine, playback);
				configure_controls();
#ifdef PBD_DIAGNOSTIC_BUILD
				const auto lag = pbd::session_policy::recipe_number(
					engine.launch.direct(), engine.configuration.find_native("PBD_SESSION_EXIT_GATE_LAG"), engine.session.gate.lag, 1, 60);
				require(lag.has_value(), "session_exit_gate_lag_invalid");
				engine.session.gate.lag = *lag;
#endif
			}
		}

#ifdef PBD_DIAGNOSTIC_BUILD
		// Match dumps and snapshots.
		void configure_diagnostic_session()
		{
			if (on("PBD_SESSION_DUMP_MATCH"))
				engine.diagnostic.dump_matches = true;
			configure_match_snapshots();
		}

		void configure_match_snapshots()
		{
			if (const auto snap = engine.configuration.find_native("PBD_SESSION_MATCH_SNAPSHOT"); snap && *snap)
			{
				const pbd::env::native_string_view text(snap);
				if (pbd::env::is(text, "1"))
					engine.diagnostic.match_snapshot_ranges.push_back({pbd::supported_game::data_block.begin, pbd::supported_game::data_block.end});
				else
				{
					usz pos = 0;
					while (pos < text.size())
					{
						const usz comma = std::min(text.find(L',', pos), text.size());
						const pbd::env::native_string item(text.substr(pos, comma - pos));
						const usz dash = item.find(L'-');
						require(dash != pbd::env::native_string::npos, "bad_match_snapshot_range");
						u64 begin = 0, end = 0;
						require(pbd::env::parse_unsigned(pbd::env::native_string_view(item).substr(0, dash), begin, 0x100000000ull, 16) &&
									pbd::env::parse_unsigned(pbd::env::native_string_view(item).substr(dash + 1), end, 0x100000000ull, 16),
							"bad_match_snapshot_range");
						begin &= ~0xfffull;
						require(end > begin && end <= 0x100000000ull, "bad_match_snapshot_range");
						engine.diagnostic.match_snapshot_ranges.push_back({begin, end});
						pos = comma + 1;
					}
				}
			}
		}
#endif

		void configure_viewer()
		{
			// The saved view is in place before the viewer's first frame. A game held ready may be handed a newer one at bind.
			pbd::watch_view::start_from_environment();
			if (const char* set = engine.configuration.find("PBD_REPLAY_SET"); set && *set)
				playback.replay.set = pbd::replay_set::parse(set);
		}

		void configure_takeover()
		{
			const auto setting = [this](const char* name)
			{
				return engine.configuration.find(name);
			};
			if (const char* takeover = setting("PBD_REPLAY_TAKEOVER"); !takeover || !*takeover)
				return;
			require(pbd::replay_capture::requested(setting), "replay_takeover_invalid");
			playback.replay.takeover = playback.replay.takeover_fast = true;
			// The first boundary after a restore is a replay bridge, whose frame must not show.
			engine.correction.frames = replayed_frames::withheld;
			// Rewind and round jumps restore the same in-memory anchors as Take Control.
			playback.rewind.enabled = true;
		}

		void configure_controls()
		{
			if (playback.replay.session_replay || pbd::direct_match::requested())
			{
				// The controls are the viewer's, so both switches are needed.
				if (on("PBD_REPLAY_CONTROLS") && on("PBD_REPLAY_VIEWER"))
				{
					auto control_dir = engine.checkpoint.capture_directory;
					if (control_dir.empty())
					{
						const auto trace = engine.configuration.find_native("PBD_TICK_TRACE");
						require(trace && *trace, "replay_controls_need_probe_dir");
						control_dir = std::filesystem::path(trace).parent_path();
						require(control_dir.is_absolute(), "replay_control_directory_not_absolute");
					}
					playback.replay.controls = true;
					configure_viewer();
					configure_takeover();
					if (const auto secs = engine.configuration.find_native("PBD_REPLAY_TAKE_SECONDS"); secs && *secs)
					{
						const auto value = number("PBD_REPLAY_TAKE_SECONDS", 0);
						require(value >= 1 && value <= 60, "replay_take_seconds_invalid");
						playback.takeover.frames = static_cast<u32>(value * 60);
					}
					const auto control_path = pbd::env::to_utf8(control_dir / "replay-control.jsonl");
					playback.replay.bookmark_reply = control_dir / "replay-bookmark.json";
					if (!playback.replay.control_file.open(control_path, fs::write_new + fs::isfile))
						pbd_session_log.error("Replay control diagnostics unavailable; replay continues.");
					pbd_session_log.warning("Replay: controls on.");
				}
			}
		}
	};
} // namespace

void pbd::rollback_session::configure_session()
{
	session_configuration{*m_engine, *m_playback}.run();
}
#endif
