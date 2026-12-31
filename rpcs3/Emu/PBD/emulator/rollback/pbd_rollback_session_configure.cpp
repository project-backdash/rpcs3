// configure()'s steps for the lobby and watch channels, the undo capture's buffers, the checkpoint and replay switches,
// and the checks of the start state.
#include "stdafx.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/game/pbd_move_observer.h"
#include "Emu/PBD/core/stats/pbd_move_capture.h"
#include "Emu/PBD/core/session/pbd_diagnostic_harness.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/util/pbd_env_parse.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "Emu/PBD/core/session/pbd_emulator_identity.h"
#include "Emu/PBD/core/session/pbd_supported_title.h"
#include "Emu/PBD/core/rollback/pbd_undo_restore.h"
#include "Emu/PBD/emulator/replay/pbd_replay_standby.h"
#include "Emu/PBD/core/replay/pbd_replay_capture.h"
#include "Emu/PBD/emulator/match/pbd_spectator_standby.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Utilities/mutex.h"
#include "Emu/Cell/Modules/cellGcmSys.h"
#include "Emu/RSX/RSXThread.h"
#include "Emu/PBD/emulator/match/pbd_character_rule_native.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"
#include "Emu/PBD/emulator/session/pbd_launcher_files.h"
#include "Emu/PBD/emulator/session/pbd_setup_checks.h"
#include "Emu/PBD/emulator/input/pbd_input_ring.h"

using namespace pbd::session_runtime;

namespace
{
	bool scene_matches(const initial_state_expectations& state) noexcept
	{
		std::array<be_t<u32>, 2> selectors{};
		const auto& start = state.scenes.front();
		return pbd::guest_memory::read_array(pbd::supported_game::scene_address, selectors) &&
		       selectors[0] == start.first && selectors[1] == start.second;
	}
} // namespace

void pbd::rollback_session::configure_watch_channels()
{
	if (pbd::replay_standby::requested())
	{
		const auto root = pbd::spectator::requested_directory();
		require(root && root->is_absolute() && pbd::spectator_standby::requested() && !m_engine->session.seed_set,
			"replay_standby_conflict");
	}
	if (const auto root = pbd::spectator::requested_directory())
		configure_spectator(*root);
	if (const auto root = pbd::set_channel::requested_directory())
		session_runtime::configure_lobby_channel(*m_engine, *m_match, *m_playback, *m_practice, *root);
	else if (m_engine->configuration.find_native("PBD_PLAYER_PLATES"))
	{
		pbd::try_optional([&]
			{
				const auto path = m_engine->configuration.path("PBD_PLAYER_PLATES");
				if (path.empty())
					return;
				if (path.is_absolute())
					if (const auto text = pbd::json::read_text(path); text.value)
						m_match->lobby.friend_plates = pbd::player_plates::parse(*text.value);
				if (!m_match->lobby.friend_plates)
					pbd_session_log.warning("Friend player plates read as left out (invalid).");
				else if (!m_match->lobby.friend_plates->ignored.empty())
					pbd_session_log.warning("Friend player plates: %s read as left out (invalid).", fmt::merge(m_match->lobby.friend_plates->ignored, ", "));
			});
	}
	// Only the replay reader records a whole session; a lobby set starts its own recording when its channel is bound.
	const char* reader_name = m_engine->configuration.find("PBD_MOVE_TRACE_SESSION");
	if (pbd::move_observer::armed() && reader_name)
		pbd::try_optional([&]
			{
				const bool watch = pbd::spectator::requested_directory().has_value();
				if (pbd::move_capture::records_from_start(reader_name, watch, pbd::set_channel::set_screens_requested()))
					pbd::move_observer::begin_session(reader_name);
			});
}

namespace
{
	std::string switch_text(const pbd::configuration::environment& config, const char* name)
	{
		const auto* value = config.find(name);
		return value ? value : "";
	}

	pbd::set_channel::manifest read_lobby_manifest(const pbd::configuration::environment& config, const std::filesystem::path& root)
	{
		const pbd::set_channel::running_build build{switch_text(config, "PBD_SET_BUILD"), switch_text(config, "PBD_SET_COMPAT")};
		auto manifest = pbd::launcher_files::read_published([&]
			{
				return pbd::set_channel::read_manifest(root, build);
			});
		if (!manifest.value)
			pbd_session_log.error("Lobby manifest: the file was refused (%s).", manifest.error);
		require(manifest.value.has_value(), "lobby_manifest_invalid");
		// An invalid display-only field (a PLAYER DATA record) reads as left out; it is named so a launcher's mistake is found.
		if (!manifest.value->ignored.empty())
			pbd_session_log.warning("Lobby manifest: %s read as left out (invalid).", fmt::merge(manifest.value->ignored, ", "));
		return std::move(*manifest.value);
	}

	std::optional<pbd::set_channel::set_refusal> lobby_refusal(const rollback_engine& engine, const peer_match& match,
		const replay_playback& playback, const practice_state& practice, const pbd::set_channel::manifest& manifest, bool late_bound)
	{
		pbd::set_channel::set_start game;
		game.session_ready = engine.session.enabled && match.peer.enabled && engine.session.seed_set && engine.session.seed &&
		                     engine.game_overlay.enabled && engine.round_lifecycle && !practice.enabled && !playback.replay.session_replay;
		game.peer_role = match.peer.role;
		game.emulator_matches = lobby_executable_matches(switch_text(engine.configuration, "PBD_SET_EMULATOR_SHA256"));
		if (!late_bound)
			game.preselect = switch_text(engine.configuration, "PBD_LOBBY_PRESELECT") == "1";
		return pbd::set_channel::refuse_start(manifest, game);
	}

	std::unique_ptr<pbd::lobby_set::driver> make_lobby_driver(u64 generation, replay_playback& playback, pbd::set_channel::channel& channel)
	{
		return std::make_unique<pbd::lobby_set::driver>(channel, [](const std::vector<std::uint8_t>& bytes)
			{
				return hash_hex(bytes.data(), bytes.size());
			},
			[&playback, generation]
			{
				return playback.match_replay.live.game_start_record(generation);
			},
			pbd::emulator_identity::executable_sha256(), [generation](u32 first, u32 end)
			{
				auto timing = pbd::fight_timing::samples.take(generation, first, end);
				const auto gaps = pbd::fight_timing::samples.last_gaps();
				if (timing)
					pbd_session_log.notice("Fight timing: %u of %u frames on time.", timing->on_time_frames, timing->fight_frames);
				else
					pbd_session_log.warning("Fight timing unavailable: %u deliveries without proof, %u not on screen, %u out of order, incomplete capture %s.",
						gaps.unproved, gaps.hidden, gaps.out_of_order, gaps.incomplete ? "yes" : "no");
				return timing;
			},
			[](const char* why)
			{
				pbd_session_log.warning("The lobby gets this game without its recorded start: %s", why);
			},
			[](const char* why)
			{
				pbd_session_log.warning("This game's spectator stream ends here, and the match goes on: %s.", why);
			});
	}

	void follow_network_path(peer_match& match, const std::filesystem::path& root)
	{
		match.peer.link.path_reader = pbd::launcher_files::start_workers([&]
			{
				return std::make_unique<pbd::numbered_files::background_reader>(
					[files = pbd::numbered_files::series(root, "network-path")](u64 serial)
					{
						return files.read(serial, 4096);
					});
			});
		const auto& identity = match.lobby.channel->identity();
		const auto now = session_us();
		match.peer.link.recovery.configure({identity.session_id, identity.set_id, match.peer.session, match.peer.link.auth.epoch()},
			match.peer.link.target.load(), now, static_cast<u16>(match.peer.link.local_port), match.peer.link.relay_local_port);
	}
} // namespace

void pbd::session_runtime::configure_lobby_channel(
	rollback_engine& engine, peer_match& match, replay_playback& playback, const practice_state& practice, const std::filesystem::path& root, bool late_bound)
{
	const auto manifest = read_lobby_manifest(engine.configuration, root);
	const auto refusal = lobby_refusal(engine, match, playback, practice, manifest, late_bound);
	// The channel opens for a refused set too, to tell the launcher why.
	match.lobby.channel = pbd::launcher_files::start_workers([&]
		{
			return std::make_unique<pbd::set_channel::channel>(root, manifest, true);
		});
	match.lobby.set = make_lobby_driver(engine.generation, playback, *match.lobby.channel);
	if (refusal)
	{
		match.lobby.set->refuse(refusal->code, refusal->message);
		require(false, refusal->stop);
	}
	if (pbd::move_observer::armed())
		pbd::move_observer::begin_session(manifest.session_id);
	pbd::character_rule::configure(engine.generation, !manifest.allow_jinpachi);
	match.lobby.preselect = !pbd::set_channel::in_game(manifest);
	if (!match.lobby.preselect)
		match.lobby.select_timer.emplace();
	else
	{
		if (!late_bound)
			require(pbd::held_presentation::output().bound(pbd::held_presentation::purpose::match), "cold_match_presentation_bind_failed");
		// Cover the stock select before the first peer handshake, including a warm game's activation wait.
		pbd::game_overlay::publish(pbd::game_overlay::selection_card(engine.game_overlay.panel));
	}
	if (engine.session.failstop && match.peer.live.enabled && match.peer.link.auth.can_learn())
		follow_network_path(match, root);
	// A held game can configure the peer before the lobby gives shared delay changes a menu.
	publish_delay_board(match);
}

void pbd::session_runtime::check_start_observations(rollback_engine& engine, const std::string& players_hash)
{
	auto& start = engine.start;
	{
		// Log observed and declared start values before they are checked, so a rejected checkpoint remains diagnosable.
		u32 observed_counter = 0, updates = 0, inputs_used = 0;
		std::array<be_t<u32>, 2> observed_scene{};
		const bool c = read_word(counter_address, observed_counter);
		const bool s = pbd::guest_memory::read_array(pbd::supported_game::scene_address, observed_scene);
		const bool w = read_word(battle_counter_addresses[battle_counter::updates], updates) &&
		               read_word(battle_counter_addresses[battle_counter::inputs_used], inputs_used);
		pbd_session_log.notice(
			"Fixture start state: input counter %s, battle consumer %s, scene %s/%s, player sha256 %s (declared: %u, %u, %u/%u, %s, source %s)",
			c ? fmt::format("%u", observed_counter) : "unreadable", w ? fmt::format("%u", inputs_used) : "unreadable",
			s ? fmt::format("%u", u32{observed_scene[0]}) : "?", s ? fmt::format("%u", u32{observed_scene[1]}) : "?", players_hash,
			start.input_counter, start.battle_counter, start.scenes.front().first, start.scenes.front().second, start.player_sha256, start.source);
		if (engine.session.enabled)
		{
			// Each install supplies its own character-select counters and player bytes; a session must start outside battle.
			require(s && w, "session_start_state_unreadable");
			require(!pbd::supported_game::battle_scene(u32{observed_scene[0]}), "session_start_in_battle");
			// The session declares no fixed consumer count. The first readable sample can establish it.
			engine.carried.consumer_unread = !c;
			start.input_counter = observed_counter;
			start.battle_counter = inputs_used;
			start.player_sha256 = players_hash;
			start.scenes = {{u32{observed_scene[0]}, u32{observed_scene[1]}}};
			start.source = "session";
		}
	}
	diagnostic_hooks::configure_frame_counter(engine);
	require(players_hash == start.player_sha256, "initial_player_hash_mismatch");
	if (!engine.session.enabled)
	{
		u32 initial = 0;
		require(read_word(counter_address, initial) && initial == start.input_counter, "initial_consumer_mismatch");
	}
}

void pbd::session_runtime::check_start_state(rollback_engine& engine)
{
	std::array<u8, 0x238> code{};
	require(pbd::guest_memory::access(boundary_pc, code.data(), code.size(), false), "input_code_read_failed");
	require(hash_hex(code.data(), code.size()) == "f61a7d328b86c9a858589baf16145389aa1b9ba962e579097b15ad42a840604c", "input_code_hash_mismatch");
	std::array<u8, replay_memory::actor_records_bytes> players{};
	require(pbd::guest_memory::access(replay_memory::actors, players.data(), players.size(), false), "initial_player_read_failed");
	check_start_observations(engine, hash_hex(players.data(), players.size()));
	std::array<be_t<u32>, 4> masks{};
	require(pbd::guest_memory::access(masks_address, masks.data(), sizeof(masks), false) &&
				masks[0] == 0u && masks[1] == 0u && masks[2] == 0u && masks[3] == 0u,
		"initial_masks_mismatch");
	require(scene_matches(engine.start), "initial_scene_mismatch");
	require(pbd::executables::mapping_pointer_matches(pbd::supported_title::loaded(), mapping_base, read_word), "initial_mapping_pointer_mismatch");
	require(mapping_matches(0) && mapping_matches(1), "initial_mapping_table_mismatch");
}

void pbd::rollback_session::write_undo_policy()
{
	m_engine->correction.file.write_line(pbd::correction_journal::kind::undo_policy, [&]
		{
			// Record RSX IO mappings and their overlap with checkpoint pages to diagnose which pages undo may capture.
			std::string mapped;
			u32 static_mapped = 0;
			const bool render_ready = rsx::get_current_renderer() != nullptr;
			u32 gcm_io = 0, gcm_io_size = 0, gcm_command = 0, gcm_context = 0, rsx_get = 0, rsx_put = 0, rsx_get_ea = 0, rsx_label = 0, rsx_dma = 0;
			if (const auto render = rsx::get_current_renderer(); render && render->ctrl)
			{
				rsx_get = render->ctrl->get.load();
				rsx_put = render->ctrl->put.load();
				rsx_get_ea = render->iomap_table.get_addr(rsx_get);
				render->for_each_context([&](rsx::context* ctx)
					{
						if (ctx->fifo.ctrl == render->ctrl)
							rsx_label = ctx->fw.label_addr;
					});
				rsx_dma = render->dma_address;
			}
			if (const auto gcm = g_fxo->try_get<gcm_config>())
			{
				gcm_io = gcm->current_config.ioAddress;
				gcm_io_size = gcm->current_config.ioSize;
				gcm_command = gcm->gcm_info.command_size;
				gcm_context = gcm->gcm_info.context_addr;
			}
			if (const auto render = rsx::get_current_renderer())
			{
				for (u32 mb = 0; mb < 4096; mb++)
					if (render->iomap_table.io[mb].load() != umax)
						mapped += fmt::format("%s[%u,%u]", mapped.empty() ? "" : ",", mb << 20, render->iomap_table.io[mb].load());
				for (u32 page : m_engine->checkpoint.pages.addresses())
					static_mapped += render->iomap_table.io[page >> 20].load() != umax;
			}
			return pbd::json::object_writer{}
		        .string("type", "undo_policy")
		        .boolean("admit_rsx_io", m_engine->writes.rules.admit_rsx_io)
		        .integer("deny_spans", m_engine->writes.rules.deny.size())
		        .integer("static_pages", m_engine->checkpoint.pages.addresses().size())
		        .boolean("render_ready", render_ready)
		        .integer("static_pages_rsx_io_mapped", static_mapped)
		        .integer("gcm_io_address", gcm_io)
		        .integer("gcm_io_size", gcm_io_size)
		        .integer("gcm_command_size", gcm_command)
		        .integer("gcm_context_addr", gcm_context)
		        .integer("rsx_get", rsx_get)
		        .integer("rsx_put", rsx_put)
		        .integer("rsx_get_ea", rsx_get_ea)
		        .integer("rsx_label_addr", rsx_label)
		        .integer("rsx_dma_address", rsx_dma)
		        .value("rsx_io_mapped_mb", '[' + mapped + ']')
		        .line();
		});
}

void pbd::rollback_session::prepare_undo_capture(long host_page_bytes)
{
	if (m_engine->correction.enabled || m_playback->replay.takeover_fast)
	{
		if (!pbd::undo_restore::supports_page_protection(host_page_bytes))
		{
			pbd_session_log.error("Undo capture requires 4096-byte host pages. The host reported %d bytes.", host_page_bytes);
			throw session_error{"undo_host_page_size"};
		}
		const u32 max_pages = m_playback->replay.takeover_fast ? 4096 : 512;
		m_engine->writes.prepare(m_engine->checkpoint.ring, m_engine->checkpoint.pages.addresses(), max_pages);
		// A correction rewinds at most one ring of journals, so its page lists fill inside the restore without allocating.
		const usz window_pages = m_engine->checkpoint.ring.size() * usz{max_pages};
		m_engine->correction.undo.reserve(window_pages);
		// Reservation stores and dcbz write through the sudo alias and cannot fault, so their span reports stay on.
		g_pbd_tick_undo_enabled.store(true, std::memory_order_release);
		write_undo_policy();
	}
}

#if defined(_WIN32) || defined(__linux__)
void pbd::rollback_session::configure_checkpoint_checks()
{
	diagnostic_hooks::configure_checkpoints(*m_engine);
	// Only the direct policy sizes a ring in a player build; it owns that size.
	const auto ring = diagnostic_switch(m_engine->configuration, "PBD_TICK_RING");
	if ((ring && *ring) || m_engine->launch.direct())
	{
		require(!m_engine->checkpoint.pages.empty(), "tick_ring_requires_probe_pages");
		const auto value = pbd::session_policy::recipe_number(m_engine->launch.direct(), ring, pbd::session_policy::ring_size, 1, 16);
		require(value.has_value(), "tick_ring_size_invalid");
		m_engine->checkpoint.ring.resize(*value);
		for (auto& entry : m_engine->checkpoint.ring)
			entry.pages.resize(m_engine->checkpoint.pages.bytes()); // Preallocated before play.
	}
}

void pbd::rollback_session::configure_initial_state()
{
	auto& start = m_engine->start;
	const auto number = [&](const char* name, u32& into)
	{
		if (const auto text = m_engine->configuration.find_native(name); text && *text)
		{
			require(pbd::env::parse_u32(text, into), "fixture_counter_invalid");
			start.source = "environment";
		}
	};
	number("PBD_FIXTURE_INPUT_COUNTER", start.input_counter);
	number("PBD_FIXTURE_BATTLE_COUNTER", start.battle_counter);
	if (const auto text = m_engine->configuration.find_native("PBD_FIXTURE_PLAYER_SHA256"); text && *text)
	{
		const pbd::env::native_string_view wide(text);
		start.player_sha256.assign(wide.begin(), wide.end());
		require(pbd::json::is_sha256(start.player_sha256), "fixture_player_hash_invalid");
		start.source = "environment";
	}
	if (const auto text = m_engine->configuration.find_native("PBD_FIXTURE_SCENES"); text && *text)
	{
		auto scenes = pbd::env::parse_initial_scenes(text);
		require(scenes.has_value(), "fixture_scenes_invalid");
		start.scenes = std::move(*scenes);
		start.source = "environment";
	}
}

void pbd::rollback_session::configure_replay_modes()
{
	const auto& config = m_engine->configuration;
	// The direct policy's replay draw skips leave a re-executed frame incomplete, so it never presents one.
	const bool withheld =
		pbd::session_policy::replay_presentation_of(m_engine->launch, pbd::supported_game::session_sites).withhold_exact || switch_is(diagnostic_switch(config, "PBD_REPLAY_WITHHOLD_EXACT"), "1");
	if (m_engine->launch.direct() || switch_is(diagnostic_switch(config, "PBD_REPLAY_SKIP_DRAWS"), "1"))
		m_engine->correction.frames = withheld ? replayed_frames::withheld : replayed_frames::skipped;
	// OFF by default: withhold a live frame the renderer finishes while a restore's marker is pending (see pbd_replay_pacing.h).
	if (switch_is(config.find_native("PBD_REPLAY_WITHHOLD_AT_RISK"), "1"))
		m_engine->pacing.withhold_at_risk.store(1, std::memory_order_relaxed);
	m_engine->round_transitions = switch_is(diagnostic_switch(config, "PBD_ROUND_TRANSITIONS"), "1");
	if (m_engine->launch.direct() || switch_is(config.find_native("PBD_ROUND_LIFECYCLE"), "1"))
		m_engine->round_lifecycle = true;
}

void pbd::session_runtime::configure_match_replay(rollback_engine& engine, replay_playback& playback)
{
	if (switch_is(engine.configuration.find_native("PBD_MATCH_REPLAY_RECORD"), "1"))
	{
		playback.match_replay.requested = true;
		// A held match is configured before it has a seed. Recheck these preconditions after its bind.
		playback.match_replay.setup_error = nullptr;
		engine.rows.keep_match_observations(engine.rows.samples.size());
		// The recording's inputs are built here. A failure refuses the recording alone, at its first boundary.
		if (!pbd::try_optional([&]
				{
					const auto text = [&engine](const char* key)
					{
						const auto value = engine.configuration.find_native(key);
						const pbd::env::native_string wide(value ? value : pbd::env::from_utf8("").native());
						return std::string(wide.begin(), wide.end());
					};
					playback.match_replay.recipe_sha256 = text("PBD_MATCH_REPLAY_RECIPE_SHA256");
					playback.match_replay.state_sha256 = text("PBD_MATCH_REPLAY_STATE_SHA256");
					if (const auto path = engine.configuration.find_native("PBD_MATCH_REPLAY_CLEAN_STATE"); path && *path)
						playback.match_replay.clean_state = std::filesystem::path(path);
					if (engine.launch.stage_sync || switch_is(engine.configuration.find_native("PBD_SESSION_STAGE_SYNC"), "1"))
						playback.match_replay.stage_sync = true;
					if (!engine.session.enabled || !engine.round_lifecycle || playback.replay.session_replay || !engine.session.seed_set || !engine.session.seed)
						playback.match_replay.setup_error = "clean_session_required";
					else if (!pbd::json::is_sha256(playback.match_replay.recipe_sha256) || !pbd::json::is_sha256(playback.match_replay.state_sha256) ||
							 !playback.match_replay.clean_state.is_absolute())
						playback.match_replay.setup_error = "checkpoint_provenance_required";
				}))
			playback.match_replay.setup_error = "replay_memory_unavailable";
	}
}

#endif
