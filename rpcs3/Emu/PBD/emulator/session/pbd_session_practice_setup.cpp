// Local Practice setup, saved settings and menu channels.
#include "stdafx.h"
#include "Emu/PBD/core/display/pbd_settings_run.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/util/pbd_env_parse.h"
#include "Emu/PBD/core/match/pbd_notice_art.h"
#include "Emu/PBD/core/session/pbd_emulator_identity.h"
#include "Emu/PBD/emulator/replay/pbd_replay_standby.h"
#include "Emu/PBD/core/replay/pbd_replay_capture.h"
#include "Emu/PBD/emulator/match/pbd_spectator_standby.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"
#include "Emu/PBD/emulator/session/pbd_setup_checks.h"
#include "Emu/system_config.h"

using namespace pbd::session_runtime;

#if defined(_WIN32) || defined(__linux__)
void pbd::rollback_session::configure_practice_fight(const pbd::env::native_char* practice)
{
	require(switch_is(practice, "1"), "practice_invalid");
	require(m_engine->session.enabled && m_engine->round_lifecycle && !m_match->peer.enabled && !m_playback->replay.session_replay &&
			!m_playback->replay.controls,
		"practice_requires_local_session");
	require(!m_engine->checkpoint.capture_directory.empty(), "practice_needs_record_directory");
	m_practice->enabled = true;
	if (const auto mapping = m_engine->configuration.find_native("PBD_PRACTICE_BUTTON_MAP"); mapping && *mapping)
	{
		const pbd::env::native_string wide(mapping);
		const std::string narrow(wide.begin(), wide.end());
		require(pbd::practice::controls::parse_mapping(narrow, m_practice->button_map), "practice_button_map_invalid");
	}
	if (const auto glyphs = m_engine->configuration.find_native("PBD_PRACTICE_GLYPHS"); glyphs && *glyphs)
	{
		const bool xbox = switch_is(glyphs, "xbox"), keyboard = switch_is(glyphs, "keyboard");
		require(xbox || keyboard || switch_is(glyphs, "playstation"), "practice_glyphs_invalid");
		m_practice->glyphs = xbox ? pbd::game_overlay::glyph_family::xbox : keyboard ? pbd::game_overlay::glyph_family::keyboard :
		                                                                               pbd::game_overlay::glyph_family::playstation;
	}
	m_practice->menu.hint_pending = switch_is(m_engine->configuration.find_native("PBD_PRACTICE_HINT"), "1");
	configure_practice_memory();

	m_playback->replay.takeover_fast = true;
	m_engine->correction.frames = replayed_frames::withheld;
	if (!m_playback->replay.control_file.open(pbd::env::to_utf8(m_engine->checkpoint.capture_directory / "practice-rewind.jsonl"),
			fs::write_new + fs::isfile))
		pbd_session_log.error("The record of Practice's restarts cannot be written; Practice continues.");
	// The input capture is written whatever the quiet setting, and Practice runs the same when it cannot be opened.
	if (m_practice->inputs.open(m_engine->checkpoint.capture_directory / "practice-inputs.jsonl"))
		m_practice->inputs.append(
			"{\"type\":\"legend\",\"schema\":1,"
			"\"frame\":\"game frames that really ran, counted from the start of Practice (pauses and menus excluded)\","
			"\"port\":\"1 is the player (P1), 2 the dummy (P2)\","
			"\"word\":\"pad word the game read: up 0x1000, right 0x2000, down 0x4000, left 0x8000; 1 0x0080, 2 0x0010, 3 0x0040, 4 0x0020\","
			"\"dirs\":\"move notation for the fighter's facing: f is toward the opponent, n is neutral\","
			"\"rows\":\"input: a port's word from that frame on; move: the fighter record's +0xC0 / +0xC4 move-table entries "
			"after that frame (rest: the dummy's learned resting stance; facing: whether it faces P1, with its yaw's and its "
			"16-bit facing's angles from P1 in degrees); restart, rewind: a new stretch starts\"}\n");
}

void pbd::rollback_session::configure_practice_dummy(const pbd::env::native_char* dummy)
{
	require(switch_is(dummy, "1"), "practice_dummy_invalid");
	require(m_practice->enabled && m_engine->session.enabled && m_engine->round_lifecycle && !m_match->peer.enabled &&
			!m_playback->replay.session_replay && !m_playback->replay.controls,
		"practice_dummy_requires_local_practice");
	m_practice->dummy.enabled = true;
	for (u32 i = 0; i < m_practice->dummy.slots.size(); ++i)
	{
		auto& slot = m_practice->dummy.slots[i];
		slot.frames.reserve(pbd::practice::max_take_words);
		slot.name = practice_store::default_slot_name(i);
	}
	m_practice->dummy.pending.words.reserve(pbd::practice::max_take_words);
	if (!m_practice->dummy.file.open(pbd::env::to_utf8(m_engine->checkpoint.capture_directory / "practice-dummy.jsonl"), fs::write_new + fs::isfile))
		pbd_session_log.error("The record of the dummy's recordings cannot be written; Practice continues.");
	pbd_session_log.notice("Practice dummy: eight slots on; SELECT+CIRCLE records, START or SELECT+CIRCLE stops.");
}

void pbd::rollback_session::configure_practice()
{
	if (const auto practice = m_engine->configuration.find_native("PBD_PRACTICE_REWIND"); practice && *practice)
	{
		configure_practice_fight(practice);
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
		require(m_engine->session.enabled && g_cfg.misc.use_native_interface && m_engine->game_overlay.dir.is_absolute() && !channel_error &&
				channel_directory,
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
	require(!m_practice->quiet || m_practice->enabled,
		"practice_quiet_requires_practice");
}

// Practice memory when the launcher names a store, local Practice only; an unusable store leaves Practice without it.
void pbd::rollback_session::configure_practice_memory()
{
	m_practice->store.reset();
	const auto* root = m_engine->configuration.find_native("PBD_PRACTICE_STORE");
	if (root && *root && pbd::settings_menu::available() && !pbd::session_mode::match_standby() && !m_engine->configuration.find("PBD_PEER_ROLE") &&
		!m_engine->configuration.find("PBD_SET_CHANNEL") && std::filesystem::path(root).is_absolute())
	{
		auto memory = std::make_unique<practice_store::memory>();
		const auto stored = memory->load(std::filesystem::path(root));
		for (const auto& refused : stored.refused)
		{
			if (refused.set_aside)
				pbd_session_log.warning("Practice memory: %s could not be read (%s); it was set aside.", refused.name, refused.error);
			else
				pbd_session_log.error("Practice memory: %s could not be read (%s) or set aside; it stays as it is, and nothing is saved to it in this run.",
					refused.name, refused.error);
		}
		m_practice->training_mode = memory->saved.mode;
		m_practice->view.displays = memory->saved.displays;
		m_practice->restart.position = practice_store::live_restart(memory->saved.restart);
		m_practice->restart.variant = {.switched = memory->saved.switch_positions, .dummy_back = memory->saved.dummy_back};
		m_practice->input_delay_frames = memory->saved.input_delay;
		m_practice->reactions.guard.choose(memory->saved.guard);
		m_practice->reactions.counter_hit.choose(memory->saved.counter_hit_random);
		pbd_session_log.notice("Practice memory on (%s profile, %u dummies).", stored.saved_profile ? "saved" : "fresh",
			static_cast<u32>(memory->saved.dummies.size()));
		m_practice->store = std::move(memory);
	}
	else if (root && *root)
		pbd_session_log.warning("Practice memory: the store is unavailable here (not local Practice, or not an absolute path).");
	m_practice->view.active = true;
	pbd::practice::publish(m_practice->presentation());
}

#endif
