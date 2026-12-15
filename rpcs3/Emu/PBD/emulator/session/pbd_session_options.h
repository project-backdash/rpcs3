#pragma once

#include "Emu/PBD/core/session/pbd_diagnostic_harness.h"

namespace pbd::session_runtime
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

		void run()
		{
			if (const auto session = engine.configuration.find_native("PBD_SESSION"); engine.launch.direct() || (session && pbd::env::native_string_view(session) == pbd::env::from_utf8("1").native()))
			{
				require(engine.round_lifecycle, "session_requires_round_lifecycle");
				engine.session.enabled = true;
				if (engine.launch.direct())
				{
					engine.session.start_skip = engine.session.failstop = true;
					engine.session.gate.enabled = engine.launch.exit_gate;
					engine.session.gate.lag = pbd::session_policy::gate_lag;
				}
				if (const auto v = engine.configuration.find_native("PBD_SESSION_MASK_START"); v && pbd::env::native_string_view(v) == pbd::env::from_utf8("1").native())
					engine.session.mask_start = true;
				if (const auto v = engine.configuration.find_native("PBD_SESSION_START_SKIP"); v && pbd::env::native_string_view(v) == pbd::env::from_utf8("1").native())
				{
					engine.session.start_skip = true;
					engine.session.mask_start = false;
				}
				if (const auto v = engine.configuration.find_native("PBD_SESSION_FAILSTOP"); v && pbd::env::native_string_view(v) == pbd::env::from_utf8("1").native())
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
			if (const auto gate = engine.configuration.find_native("PBD_SESSION_EXIT_GATE"); gate && pbd::env::native_string_view(gate) == pbd::env::from_utf8("1").native())
				engine.session.gate.enabled = true;
#ifdef PBD_DIAGNOSTIC_BUILD
			configure_replay();
#endif
			configure_controls();
#ifdef PBD_DIAGNOSTIC_BUILD
			const auto lag = pbd::session_policy::recipe_number(engine.launch.direct(), engine.configuration.find_native("PBD_SESSION_EXIT_GATE_LAG"), engine.session.gate.lag, 1, 60);
			require(lag.has_value(), "session_exit_gate_lag_invalid");
			engine.session.gate.lag = *lag;
#endif
		}
		}

#ifdef PBD_DIAGNOSTIC_BUILD
	// Loading-gate timing, match dumps and snapshots, and the options digest switch. Player builds keep the policy's values.
	void configure_diagnostic_session()
	{
		if (const auto settle = engine.configuration.find_native("PBD_SESSION_SETTLE_MS"); settle && *settle)
			engine.session.gate.settle_ms = number("PBD_SESSION_SETTLE_MS", 0);
		if (const auto dumps = engine.configuration.find_native("PBD_SESSION_DUMP_MATCH"); dumps && pbd::env::native_string_view(dumps) == pbd::env::from_utf8("1").native())
			engine.session.dump_matches = true;
		configure_match_snapshots();
		if (const auto scene = engine.configuration.find_native("PBD_SESSION_SETTLE_SCENE"); scene && *scene)
			engine.session.gate.settle_scene = number("PBD_SESSION_SETTLE_SCENE", 0);
		if (const auto opts = engine.configuration.find_native("PBD_SESSION_OPTIONS"); opts && pbd::env::native_string_view(opts) == pbd::env::from_utf8("0").native())
			engine.session.digests.enabled = false;
	}

	// A legacy session replay (PBD_SESSION_REPLAY) and its fast-forward targets.
	void configure_replay()
	{
		if (const auto rep = engine.configuration.find_native("PBD_SESSION_REPLAY"); rep && *rep)
		{
			read_replay(rep);
			configure_fast_target();
			configure_fast_playback();
		}
	}

	void configure_match_snapshots()
	{
		if (const auto snap = engine.configuration.find_native("PBD_SESSION_MATCH_SNAPSHOT"); snap && *snap)
		{
			const pbd::env::native_string_view text(snap);
			if (text == pbd::env::from_utf8("1").native())
				engine.session.snapshot_ranges.push_back({pbd::supported_game::data_block.begin, pbd::supported_game::data_block.end});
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
					engine.session.snapshot_ranges.push_back({begin, end});
					pos = comma + 1;
				}
			}
		}
	}

	void configure_fast_target()
	{
		if (const auto to = engine.configuration.find_native("PBD_REPLAY_FAST_TO"); to && *to)
		{
			std::array<u32, 2> fields{};
			require(pbd::env::parse_decimal_fields(to, fields) && fields[0] >= 1, "replay_fast_to_invalid");
			playback.replay.fast.to_match = fields[0];
			playback.replay.fast.to_frame = fields[1];
		}
		else if (const auto at = pbd::diagnostic_harness::find_native(engine.configuration, "PBD_REPLAY_TAKE_AT"); at && *at)
		{
			// Trying a moment again runs to it fast, like watching from it.
			std::array<u32, 3> fields{};
			require(pbd::env::parse_decimal_fields(at, fields) && fields[0] >= 1 && (fields[2] == 1 || fields[2] == 2), "replay_take_at_invalid");
			playback.replay.fast.to_match = fields[0];
			playback.replay.fast.to_frame = fields[1];
		}
	}

	void configure_fast_playback()
	{
		if (playback.replay.fast.to_match)
		{
			if (const auto rate = engine.configuration.find_native("PBD_REPLAY_FAST_RATE"); rate && *rate)
				playback.replay.fast.rate = std::clamp<u32>(number("PBD_REPLAY_FAST_RATE", 60), 60u, 600u);
			playback.replay.fast.saved_vblank = g_cfg.video.vblank_rate.get();
			g_cfg.video.vblank_rate.set(playback.replay.fast.rate);
			pbd::player_volume::mute();
			playback.replay.fast.active = true;
			pbd_session_log.warning("Replay: fast forward at %u Hz with the sound off to frame %u of match %u.", playback.replay.fast.rate, playback.replay.fast.to_frame, playback.replay.fast.to_match);
		}
		else if (const auto until = engine.configuration.find_native("PBD_REPLAY_FAST_UNTIL_MATCH"); until && *until)
		{
			const u32 n = number("PBD_REPLAY_FAST_UNTIL_MATCH", 0);
			if (const auto rate = engine.configuration.find_native("PBD_REPLAY_FAST_RATE"); rate && *rate)
				playback.replay.fast.rate = std::clamp<u32>(number("PBD_REPLAY_FAST_RATE", 60), 60u, 600u);
			if (n >= 2)
			{
				playback.replay.fast.until_match = n;
				playback.replay.fast.saved_vblank = g_cfg.video.vblank_rate.get();
				g_cfg.video.vblank_rate.set(playback.replay.fast.rate);
				pbd::player_volume::mute();
				playback.replay.fast.active = true;
				pbd_session_log.warning("Replay: fast forward at %u Hz with the sound off until match %u starts.", playback.replay.fast.rate, n);
			}
		}
	}

	void read_replay(const pbd::env::native_char* rep)
	{
		const pbd::env::native_string wide(rep);
		const auto u8 = std::filesystem::path(wide).u8string();
		fs::file in(std::string(u8.begin(), u8.end()));
		require(!!in, "session_replay_unreadable");
		const auto bytes = in.size();
		require(bytes <= pbd::input_script::maximum_legacy_bytes, "session_replay_too_large");
		std::string text;
		text.resize(bytes);
		require(in.read(text.data(), text.size()) == text.size(), "session_replay_short_read");
		auto parsed = pbd::input_script::parse_legacy(text);
		if (parsed.error)
			pbd_session_log.error("Session replay line %u: %s", parsed.line, parsed.error);
		require(!parsed.error, parsed.error ? parsed.error : "session_replay_invalid");
		playback.replay.inputs = std::move(parsed.inputs);
		playback.replay.sync = std::move(parsed.sync);
		playback.replay.session_replay = true;
	}
#endif

	void configure_viewer()
	{
		if (const auto viewer = engine.configuration.find_native("PBD_REPLAY_VIEWER"); viewer && pbd::env::native_string_view(viewer) == pbd::env::from_utf8("1").native())
		{
			playback.replay.viewer_enabled = true;
			// The saved view is in place before the viewer's first frame. A game held ready may be handed a newer one at bind.
			pbd::watch_view::start_from_environment();
			if (const char* set = engine.configuration.find("PBD_REPLAY_SET"); set && *set)
				playback.replay.set = pbd::replay_set::parse(set);
#ifdef PBD_DIAGNOSTIC_BUILD
			if (const auto events = pbd::diagnostic_harness::find_native(engine.configuration, "PBD_REPLAY_VIEWER_EVENTS"); events && *events)
			{
				const std::filesystem::path path(events);
				require(path.is_absolute(), "replay_viewer_events_not_absolute");
				const auto utf8 = path.u8string();
				require(playback.replay.viewer_event_file.open(std::string(utf8.begin(), utf8.end()), fs::write + fs::append + fs::isfile), "replay_viewer_events_unavailable");
				require(playback.replay.viewer_event_file.size() <= 65536, "replay_viewer_events_too_large");
			}
			if (const auto rounds = engine.configuration.find_native("PBD_REPLAY_ROUNDS"); rounds && *rounds)
			{
				const pbd::env::native_string_view wide(rounds);
				require(wide.size() <= 16384, "replay_viewer_rounds_too_large");
				std::string manifest;
				for (const pbd::env::native_char c : wide)
				{
					require(c < 128, "replay_viewer_rounds_non_ascii");
					manifest.push_back(static_cast<char>(c));
				}
				require(pbd::replay_viewer::parse_rounds(manifest, playback.replay.viewer_rounds), "replay_viewer_rounds_invalid");
			}
#endif
		}
	}

#ifdef PBD_DIAGNOSTIC_BUILD
	// PBD_REPLAY_REWIND=0 turns rewind off; PBD_REPLAY_REWIND_MIB sets its memory budget.
	bool rewind_turned_off() const
	{
		const auto rewind = engine.configuration.find_native("PBD_REPLAY_REWIND");
		return rewind && pbd::env::native_string_view(rewind) == pbd::env::from_utf8("0").native();
	}
	u32 rewind_budget_mib()
	{
		return number("PBD_REPLAY_REWIND_MIB", 0);
	}
#else
	static constexpr bool rewind_turned_off()
	{
		return false;
	}
	static constexpr u32 rewind_budget_mib()
	{
		return 0;
	}
#endif

	void configure_takeover()
	{
		if (const auto takeover = engine.configuration.find_native("PBD_REPLAY_TAKEOVER"); takeover && *takeover)
		{
			const pbd::env::native_string_view mode(takeover);
			require(mode == pbd::env::from_utf8("1").native() || mode == pbd::env::from_utf8("relaunch").native() || mode == pbd::env::from_utf8("fast").native(), "replay_takeover_invalid");
			playback.replay.takeover = true;
			playback.replay.takeover_fast = mode == pbd::env::from_utf8("fast").native();
			if (const auto fast = engine.configuration.find_native("PBD_REPLAY_TAKEOVER_FAST"); fast && pbd::env::native_string_view(fast) == pbd::env::from_utf8("1").native())
				playback.replay.takeover_fast = true;
			// The first boundary after an in-memory rewind is a replay bridge, so exact withhold is part of fast-mode
			// correctness.
			if (playback.replay.takeover_fast)
			{
				engine.correction.replay_skip_draws = true;
				engine.correction.withhold_exact = true;
			}
			// Rewind and round jumps restore the same in-memory anchors as Take Control.
			if (playback.replay.viewer_enabled && playback.replay.takeover_fast && !rewind_turned_off())
			{
				playback.rewind.enabled = true;
				playback.rewind.budget = pbd::replay_rewind::budget_from_mib(rewind_budget_mib());
			}
		}
	}

#ifdef PBD_DIAGNOSTIC_BUILD
	void configure_control_actions()
	{
		if (const auto test = pbd::diagnostic_harness::find_native(engine.configuration, "PBD_REPLAY_CONTROL_TEST"); test && *test)
		{
			const auto u8 = std::filesystem::path(pbd::env::native_string(test)).u8string();
			std::string text(u8.begin(), u8.end());
			usz pos = 0;
			while (pos < text.size())
			{
				const usz end = std::min(text.find(',', pos), text.size());
				const std::string item = text.substr(pos, end - pos);
				pos = end + 1;
				replay_test_action a;
				char kind[8]{};
				int value = 0;
				unsigned word = 0;
				const int got = std::sscanf(item.c_str(), "%u:%7[a-z]%d=%u", &a.boundary, kind, &value, &word);
				require(got >= 2, "replay_control_test_invalid");
				const std::string_view k(kind);
				a.kind = k == "pause" ? 'p' : k == "step" ? 's' :
				                          k == "speed"    ? 'v' :
				                          k == "take"     ? 't' :
				                          k == "pad"      ? 'w' :
				                          k == "tk"       ? 'k' :
				                          k == "null"     ? 'u' :
				                          k == "l3"       ? 'l' :
				                          k == "r3"       ? 'h' :
				                          k == "again"    ? 'g' :
				                          k == "rewind"   ? 'g' :
				                          k == "return"   ? 'r' :
				                          k == "end"      ? 'e' :
				                          k == "prev"     ? 'b' :
				                          k == "next"     ? 'n' :
				                          k == "seek"     ? 'x' :
				                          k == "seekto"   ? 'y' :
				                          k == "round"    ? 'o' :
				                          k == "control"  ? 'c' :
				                                            0;
				require(got >= 3 || (a.kind != 'p' && a.kind != 's' && a.kind != 'v' && a.kind != 't' && a.kind != 'k' && a.kind != 'u' && a.kind != 'w' &&
										a.kind != 'x' && a.kind != 'y' && a.kind != 'o' && a.kind != 'c'),
					"replay_control_test_invalid");
				require(a.kind, "replay_control_test_invalid");
				require((a.kind != 't' && a.kind != 'k' && a.kind != 'u') || (value >= 0 && value <= 2 && word <= 0xffff), "replay_control_test_invalid");
				require(a.kind != 'u' || value == 1 || value == 2, "replay_control_test_invalid");
				require(a.kind != 'w' || (value >= 0 && value <= 0xffff), "replay_control_test_invalid");
				a.value = value;
				a.word = static_cast<u16>(word);
				playback.replay.test.actions.push_back(a);
			}
		}
	}
#endif

	void configure_controls()
	{
		if (playback.replay.session_replay || pbd_direct_match::requested())
		{
			if (const auto controls = engine.configuration.find_native("PBD_REPLAY_CONTROLS"); controls && pbd::env::native_string_view(controls) == pbd::env::from_utf8("1").native())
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
				if (!playback.replay.fast.active)
				{
					playback.replay.fast.saved_vblank = g_cfg.video.vblank_rate.get();
				}
#ifdef PBD_DIAGNOSTIC_BUILD
				if (const auto at = pbd::diagnostic_harness::find_native(engine.configuration, "PBD_REPLAY_TAKE_AT"); at && *at)
				{
					std::array<u32, 3> fields{};
					require(pbd::env::parse_decimal_fields(at, fields) && fields[0] >= 1 && (fields[2] == 1 || fields[2] == 2), "replay_take_at_invalid");
					playback.replay.take.match = fields[0];
					playback.replay.take.frame = fields[1];
					playback.replay.take.port = fields[2];
					if (const auto ms = pbd::diagnostic_harness::find_native(engine.configuration, "PBD_REPLAY_TAKE_RESUME_MS"); ms && *ms)
						playback.replay.take.resume_ms = number("PBD_REPLAY_TAKE_RESUME_MS", 0);
				}
#endif
				configure_takeover();
#ifdef PBD_DIAGNOSTIC_BUILD
				if (const auto audit = engine.configuration.find_native("PBD_TAKEOVER_AUDIT"); audit && pbd::env::native_string_view(audit) == pbd::env::from_utf8("1").native())
					playback.takeover.audit = true;
#endif
				if (const auto secs = engine.configuration.find_native("PBD_REPLAY_TAKE_SECONDS"); secs && *secs)
				{
					const auto value = number("PBD_REPLAY_TAKE_SECONDS", 0);
					require(value >= 1 && value <= 60, "replay_take_seconds_invalid");
					playback.takeover.frames = static_cast<u32>(value * 60);
					playback.takeover.timed_take = playback.replay.takeover;
				}
#ifdef PBD_DIAGNOSTIC_BUILD
				if (const auto end = engine.configuration.find_native("PBD_REPLAY_END_INDEX"); end && *end)
				{
					const auto value = number("PBD_REPLAY_END_INDEX", 0);
					require(value > engine.start_index && value <= engine.extent(), "replay_end_index_invalid");
					playback.replay.end_index = static_cast<u32>(value);
				}
				configure_control_actions();
#endif
				const auto control_path = (control_dir / "replay-control.jsonl").u8string();
				playback.replay.bookmark_reply = control_dir / "replay-bookmark.json";
				if (!playback.replay.control_file.open(std::string(control_path.begin(), control_path.end()), fs::write_new + fs::isfile))
					pbd_session_log.error("Replay control diagnostics unavailable; replay continues.");
				pbd_session_log.warning("Replay: controls on (end at boundary %u, %u scripted action(s)).", playback.replay.end_index, static_cast<u32>(playback.replay.test.actions.size()));
			}
		}
	}
	};
} // namespace pbd::session_runtime
