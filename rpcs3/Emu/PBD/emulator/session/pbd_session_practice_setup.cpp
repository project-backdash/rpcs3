// Local Practice setup, saved settings and menu channels.
#include "stdafx.h"
#include "Emu/PBD/core/session/pbd_diagnostic_harness.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/util/pbd_env_parse.h"
#include "Emu/PBD/core/session/pbd_emulator_identity.h"
#include "Emu/PBD/emulator/replay/pbd_replay_standby.h"
#include "Emu/PBD/core/replay/pbd_replay_capture.h"
#include "Emu/PBD/emulator/match/pbd_spectator_standby.h"
#include <cstdio>
#include <cwchar>

#if defined(_WIN32) || defined(__linux__)
void pbd::rollback_session::configure_practice_rewind(const pbd::env::native_char* practice)
{
	require(pbd::env::native_string_view(practice) == pbd::env::from_utf8("1").native(), "practice_rewind_invalid");
	require(m_engine->session.enabled && m_engine->round_lifecycle && !m_match->peer.enabled && !m_playback->replay.session_replay && !m_playback->replay.controls,
		"practice_rewind_requires_local_session");
	require(!m_engine->checkpoint.capture_directory.empty(), "practice_rewind_needs_probe_dir");
	m_practice->rewind = true;
	if (const auto mapping = m_engine->configuration.find_native("PBD_PRACTICE_BUTTON_MAP"); mapping && *mapping)
	{
		const pbd::env::native_string wide(mapping);
		const std::string narrow(wide.begin(), wide.end());
		require(pbd::practice::controls::parse_mapping(narrow, m_practice->button_map), "practice_button_map_invalid");
	}
	if (const auto glyphs = m_engine->configuration.find_native("PBD_PRACTICE_GLYPHS"); glyphs && *glyphs)
	{
		const pbd::env::native_string_view value(glyphs);
		require(value == pbd::env::from_utf8("playstation").native() || value == pbd::env::from_utf8("xbox").native() || value == pbd::env::from_utf8("keyboard").native(), "practice_glyphs_invalid");
		m_practice->glyphs = value == pbd::env::from_utf8("xbox").native()     ? pbd::game_overlay::glyph_family::xbox :
		                     value == pbd::env::from_utf8("keyboard").native() ? pbd::game_overlay::glyph_family::keyboard :
		                                                                         pbd::game_overlay::glyph_family::playstation;
	}
	m_practice->menu.hint_pending = m_engine->configuration.find("PBD_PRACTICE_HINT") && std::string_view(m_engine->configuration.find("PBD_PRACTICE_HINT")) == "1";
	configure_practice_memory();

	m_playback->replay.takeover_fast = true;
	m_engine->correction.replay_skip_draws = true;
	m_engine->correction.withhold_exact = true;
	m_playback->replay.fast.saved_vblank = g_cfg.video.vblank_rate.get();
	const char* gate = "disabled";
#ifdef PBD_DIAGNOSTIC_BUILD
	if (const auto test = pbd::diagnostic_harness::find_native(m_engine->configuration, "PBD_PRACTICE_REWIND_TEST"); test && *test)
	{
		unsigned remember = 0, restart = 0;
#ifdef _WIN32
		const int parsed = std::swscanf(test, L"%u:%u", &remember, &restart);
#else
		const int parsed = std::sscanf(test, "%u:%u", &remember, &restart);
#endif
		require(parsed == 2 && remember >= 1 && restart > remember,
			"practice_rewind_test_invalid");
		m_practice->test.remember = remember;
		m_practice->test.restart = restart;
	}
	gate = m_practice->test.remember == umax ? "disabled" : "scripted gate";
#endif
	const auto control_path = (m_engine->checkpoint.capture_directory / "practice-rewind.jsonl").u8string();
	if (!m_playback->replay.control_file.open(std::string(control_path.begin(), control_path.end()), fs::write_new + fs::isfile))
		pbd_session_log.error("Practice rewind diagnostics unavailable; Practice continues.");
	// The input capture is written whatever the quiet setting, and Practice runs the same when it cannot be opened.
	if (m_practice->inputs.open(m_engine->checkpoint.capture_directory / "practice-inputs.jsonl"))
		m_practice->inputs.append("{\"type\":\"legend\",\"schema\":1,"
								  "\"frame\":\"game frames that really ran, counted from the start of Practice (pauses and menus excluded)\","
								  "\"port\":\"1 is the player (P1), 2 the dummy (P2)\","
								  "\"word\":\"pad word the game read: up 0x1000, right 0x2000, down 0x4000, left 0x8000; 1 0x0080, 2 0x0010, 3 0x0040, 4 0x0020\","
								  "\"dirs\":\"move notation for the fighter's facing: f is toward the opponent, n is neutral\","
								  "\"rows\":\"input: a port's word from that frame on; move: the fighter record's +0xC0 / +0xC4 move-table entries after that frame (rest: the dummy's learned resting stance; facing: whether it faces P1, with its yaw's and its 16-bit facing's angles from P1 in degrees); restart, rewind: a new stretch starts\"}\n");
	pbd_session_log.warning("Practice exact-situation diagnostics (%s).", gate);
}

void pbd::rollback_session::configure_practice_dummy(const pbd::env::native_char* dummy)
{
	require(pbd::env::native_string_view(dummy) == pbd::env::from_utf8("1").native(), "practice_dummy_invalid");
	require(m_practice->rewind && m_engine->session.enabled && m_engine->round_lifecycle && !m_match->peer.enabled && !m_playback->replay.session_replay && !m_playback->replay.controls,
		"practice_dummy_requires_local_practice");
	m_practice->dummy.enabled = true;
	for (u32 i = 0; i < m_practice->dummy.slots.size(); ++i)
	{
		auto& slot = m_practice->dummy.slots[i];
		slot.frames.reserve(1800);
		slot.name = fmt::format("Slot %u", i + 1);
	}
	m_practice->dummy.pending.words.reserve(1800);
	const char* dummy_input = "live controls";
#ifdef PBD_DIAGNOSTIC_BUILD
	if (const auto test = pbd::diagnostic_harness::find_native(m_engine->configuration, "PBD_PRACTICE_DUMMY_TEST"); test && *test)
	{
		unsigned start = 0, stop = 0, word = 0, end = 0;
#ifdef _WIN32
		const int parsed = std::swscanf(test, L"%u:%u:%u:%u", &start, &stop, &word, &end);
#else
		const int parsed = std::sscanf(test, "%u:%u:%u:%u", &start, &stop, &word, &end);
#endif
		require(parsed == 4 && start >= 1 &&
					stop > start && end > stop && word <= 0xffff,
			"practice_dummy_test_invalid");
		m_practice->dummy.test.start = start;
		m_practice->dummy.test.stop = stop;
		m_practice->dummy.test.word = static_cast<u16>(word);
		m_practice->dummy.test.end = end;
	}
	dummy_input = m_practice->dummy.test.start == umax ? "live controls" : "scripted gate";
#endif
	const auto dummy_path = (m_engine->checkpoint.capture_directory / "practice-dummy.jsonl").u8string();
	if (!m_practice->dummy.file.open(std::string(dummy_path.begin(), dummy_path.end()), fs::write_new + fs::isfile))
		pbd_session_log.error("Practice dummy diagnostics unavailable; Practice continues.");
	pbd_session_log.warning("Practice dummy: eight host-side slots on (%s); SELECT+CIRCLE records, START or SELECT+CIRCLE stops.",
		dummy_input);
}

void pbd::rollback_session::configure_practice()
{
	if (const auto practice = m_engine->configuration.find_native("PBD_PRACTICE_REWIND"); practice && *practice)
	{
		configure_practice_rewind(practice);
	}
	if (const auto dummy = m_engine->configuration.find_native("PBD_PRACTICE_DUMMY"); dummy && *dummy)
	{
		configure_practice_dummy(dummy);
	}
	if (const auto channel = m_engine->configuration.find_native("PBD_MENU_CHANNEL"); channel && *channel)
	{
		m_engine->game_overlay.dir = std::filesystem::path(pbd::env::native_string(channel));
		std::error_code channel_error;
		const bool channel_directory = std::filesystem::is_directory(m_engine->game_overlay.dir, channel_error);
		require(m_engine->session.enabled && g_cfg.misc.use_native_interface && m_engine->game_overlay.dir.is_absolute() && !channel_error && channel_directory,
			"game_overlay_requires_session_directory");
		m_engine->game_overlay.enabled = true;
		m_engine->game_overlay.command = m_engine->game_overlay.dir / "menu.pbd";
		m_engine->game_overlay.search.file = m_engine->game_overlay.dir / "search.pbd";
		pbd::game_overlay::publish({});
		pbd::search_badge::publish({});
		pbd_session_log.notice("Project Backdash in-game menu channel on (bounded local files; no guest-memory access).");
		// The notice pictures in the PBD_NOTICE_ART folder, read once for the overlays.
		if (const auto art = pbd::notice_art::load())
		{
			if (art->recipe)
				pbd_session_log.notice("Notice pictures: %u of %u read.", art->found, pbd::notice_art::picture_count);
			else
				pbd_session_log.warning("Notice pictures unavailable (%s): the notices draw their lettering alone.",
					pbd::notice_art::directory().empty() ? "PBD_NOTICE_ART names no folder" : "the folder is missing or from another recipe");
		}
	}
	require(!m_practice->rewind_quiet || m_practice->rewind,
		"practice_rewind_quiet_requires_practice");
}

// Practice memory when the launcher names a store, local Practice only; an unusable store leaves Practice without it.
void pbd::rollback_session::configure_practice_memory()
{
	m_practice->store.reset();
	const auto* root = m_engine->configuration.find_native("PBD_PRACTICE_STORE");
	if (root && *root && pbd::settings_menu::available() && !m_engine->configuration.find("PBD_PEER_ROLE") &&
		!m_engine->configuration.find("PBD_SET_CHANNEL") && std::filesystem::path(root).is_absolute())
	{
		auto memory = std::make_unique<practice_store::memory>();
		memory->root = std::filesystem::path(root);
		auto loaded = practice_store::load_profile(memory->root);
		if (loaded.state == practice_store::load_state::set_aside)
			pbd_session_log.warning("Practice memory: profile.json could not be read (%s); it was set aside.", loaded.error);
		memory->saved = std::move(loaded.value);
		auto library = practice_store::load_library(memory->root);
		for (const auto& refused : library.set_aside)
			pbd_session_log.warning("Practice memory: a recordings file could not be read (%s); it was set aside.", refused);
		memory->library = std::move(library.dummies);
		memory->sets.read(memory->root.parent_path());
		for (const auto& refused : memory->sets.set_aside)
			pbd_session_log.warning("Practice memory: a recording set could not be read (%s); it was set aside.", refused);
		m_practice->training_mode = memory->saved.mode;
		m_practice->view.command_history = memory->saved.view.command_history;
		m_practice->view.attack_info = memory->saved.view.attack_info;
		m_practice->view.frame_data = memory->saved.view.frame_data;
		m_practice->view.control_hints = memory->saved.view.control_hints;
		m_practice->view.movement_streaks = memory->saved.view.movement_streaks;
		m_practice->view.training_overlay = memory->saved.view.training_overlay;
		m_practice->restart.position = practice_store::live_restart(memory->saved.restart);
		m_practice->restart.variant = {.switched = memory->saved.switch_positions, .dummy_back = memory->saved.dummy_back};
		m_practice->input_delay_frames = memory->saved.input_delay;
		m_practice->reactions.guard.choose(memory->saved.guard);
		m_practice->reactions.counter_hit.choose(memory->saved.counter_hit_random);
		const bool saved = loaded.state == practice_store::load_state::loaded;
		pbd_session_log.notice("Practice memory on (%s profile, %u dummies).", saved ? "saved" : "fresh",
			static_cast<u32>(memory->saved.dummies.size()));
		m_practice->store = std::move(memory);
	}
	else if (root && *root)
		pbd_session_log.warning("Practice memory: the store is unavailable here (not local Practice, or not an absolute path).");
	m_practice->view.active = true;
	pbd::practice::publish(m_practice->presentation());
}

#endif
