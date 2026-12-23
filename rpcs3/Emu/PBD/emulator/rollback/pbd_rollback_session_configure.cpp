// configure()'s steps for the checkpoint, probe, replay, Practice and correction switches, and the checks of the
// start state.
#include "stdafx.h"
#include "Emu/PBD/emulator/game/pbd_move_observer.h"
#include "Emu/PBD/core/stats/pbd_move_capture.h"
#include "Emu/PBD/core/session/pbd_diagnostic_harness.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/util/pbd_env_parse.h"
#include "Emu/PBD/core/session/pbd_emulator_identity.h"
#include "Emu/PBD/emulator/replay/pbd_replay_standby.h"
#include "Emu/PBD/core/replay/pbd_replay_capture.h"
#include "Emu/PBD/emulator/match/pbd_spectator_standby.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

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
	else if (const auto path = m_engine->configuration.path("PBD_PLAYER_PLATES"); !path.empty())
	{
		std::error_code error;
		const auto size = std::filesystem::file_size(path, error);
		if (path.is_absolute() && !error && size <= pbd::set_channel::max_file_bytes)
		{
			const auto text = pbd::json::detail::read_text(path);
			if (text.value)
				m_match->lobby.friend_plates = pbd::player_plates::parse(*text.value);
		}
		if (!m_match->lobby.friend_plates)
			pbd_session_log.warning("Friend player plates read as left out (invalid).");
		else if (!m_match->lobby.friend_plates->ignored.empty())
			pbd_session_log.warning("Friend player plates: %s read as left out (invalid).", fmt::merge(m_match->lobby.friend_plates->ignored, ", "));
	}
	// Only the replay reader records a whole session; a lobby set starts its own recording when its channel is bound.
	const char* reader_name = m_engine->configuration.find("PBD_MOVE_TRACE_SESSION");
	const bool watch = pbd::spectator::requested_directory().has_value();
	if (pbd::move_observer::armed() && pbd::move_capture::records_from_start(reader_name ? reader_name : "", watch, pbd::set_channel::set_screens_requested()))
		pbd::move_observer::begin_session(reader_name);
}

void pbd::session_runtime::configure_lobby_channel(rollback_engine& engine, peer_match& match, replay_playback& playback, const practice_state& practice, const std::filesystem::path& root, bool late_bound)
{
	const auto environment = [&engine](const char* name)
	{
		const auto* value = engine.configuration.find(name);
		return std::string(value ? value : "");
	};
	pbd::set_channel::capabilities capabilities;
	capabilities.build = environment("PBD_SET_BUILD");
	capabilities.compat = environment("PBD_SET_COMPAT");
	// The manifest may name any character row and stage id the native fields can hold (0..255).
	for (u32 value = 0; value < 256; ++value)
	{
		capabilities.character_rows.push_back(value);
		capabilities.stage_ids.push_back(value);
	}
	auto manifest = pbd::set_channel::read_manifest(root, capabilities);
	require(manifest.value.has_value(), "lobby_manifest_invalid");
	// An invalid display-only field (a PLAYER DATA record) reads as left out; it is named so a launcher's mistake is found.
	if (!manifest.value->ignored.empty())
		pbd_session_log.warning("Lobby manifest: %s read as left out (invalid).", fmt::merge(manifest.value->ignored, ", "));
	match.lobby.channel = std::make_unique<pbd::set_channel::channel>(root, std::move(*manifest.value), true);
	if (pbd::move_observer::armed())
		pbd::move_observer::begin_session(match.lobby.channel->identity().session_id);
	pbd::character_rule::configure(engine.generation, !match.lobby.channel->identity().allow_jinpachi);
	match.lobby.set = std::make_unique<pbd::lobby_set::driver>(*match.lobby.channel, [](const std::vector<std::uint8_t>& bytes)
		{
			return hash_hex(bytes.data(), bytes.size());
		},
		[&playback, &engine]
		{
			return playback.match_replay.live.game_start_record(engine.generation);
		},
		pbd::emulator_identity::executable_sha256(), [epoch = engine.generation](u32 first, u32 end)
		{
			auto timing = pbd::fight_timing::samples.take(epoch, first, end);
			const auto gaps = pbd::fight_timing::samples.last_gaps();
			if (timing)
				pbd_session_log.notice("Fight timing: %u of %u frames on time.", timing->on_time_frames, timing->fight_frames);
			else
				pbd_session_log.warning("Fight timing unavailable: %u deliveries without proof, %u not on screen, %u out of order.",
					gaps.unproved, gaps.hidden, gaps.out_of_order);
			return timing;
		});
	const bool own_left = match.lobby.channel->identity().local_side == pbd::set_channel::side::left;
	if (!engine.session.enabled || !match.peer.enabled || !engine.session.seed_set || !engine.session.seed || !engine.game_overlay.enabled ||
		!engine.round_lifecycle || !engine.session.digests.enabled || practice.rewind || playback.replay.session_replay || match.peer.role != (own_left ? 0u : 1u))
	{
		match.lobby.set->refuse("lobby_session_unverified", "The lobby requires a synchronized peer session, verified game settings and one shared in-game menu.");
		require(false, "lobby_session_unverified");
	}
	if (!lobby_executable_matches(environment("PBD_SET_EMULATOR_SHA256")))
	{
		match.lobby.set->refuse("emulator_build_mismatch", "The running emulator does not match the admitted lobby build.");
		require(false, "lobby_emulator_build_mismatch");
	}
	// The pre-selection needs both halves: the launcher's request and fixed picks to enter. A fixed set without the
	// request, or the request with an in-game set, refuses at start rather than choosing a fighter for a player.
	const bool fixed_picks = !pbd::set_channel::in_game(match.lobby.channel->identity());
	// A warm game has no match yet at launch. Only its accepted manifest may choose the selection mode at the bind.
	match.lobby.preselect = late_bound ? fixed_picks : environment("PBD_LOBBY_PRESELECT") == "1";
	if (fixed_picks != match.lobby.preselect)
	{
		const char* code = fixed_picks ? "lobby_preselect_required" : "lobby_preselect_conflict";
		match.lobby.set->refuse(code, fixed_picks ? "A set with fixed fighters and stage needs the automatic pre-selection." :
													"The automatic pre-selection needs a set with fixed fighters and stage.");
		require(false, code);
	}
	if (!fixed_picks)
		match.lobby.select_timer.emplace();
	else
	{
		if (!late_bound)
			require(pbd::held_presentation::output().bound(pbd::held_presentation::purpose::match), "cold_match_presentation_bind_failed");
		// Cover the stock select before the first peer handshake, including a warm game's activation wait.
		pbd::game_overlay::publish(pbd::game_overlay::selection_card(engine.game_overlay.panel));
	}
	if (engine.session.failstop && match.peer.live.enabled && match.peer.link.auth.can_learn())
	{
		match.peer.link.path_reader = std::make_unique<pbd::set_channel::command_reader>([root](u64 serial)
			{
				auto text = pbd::json::detail::read_text(root / ("network-path-" + std::to_string(serial) + ".json"));
				if (text.value && text.value->size() > 4096)
					return pbd::json::result<std::string>{{}, "file_too_large"};
				return text;
			});
		const auto& identity = match.lobby.channel->identity();
		const auto now = static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(session_clock::now().time_since_epoch()).count());
		match.peer.link.recovery.configure({identity.session_id, identity.set_id, match.peer.session, match.peer.link.auth.epoch()},
			match.peer.link.target.load(), now, static_cast<u16>(match.peer.link.local_port), match.peer.link.relay_local_port);
	}
}

void pbd::session_runtime::check_start_state(rollback_engine& engine)
{
	std::array<u8, 0x238> code{};
	require(vm::try_access(pcs[0], code.data(), code.size(), false), "input_code_read_failed");
	require(hash_hex(code.data(), code.size()) == "f61a7d328b86c9a858589baf16145389aa1b9ba962e579097b15ad42a840604c", "input_code_hash_mismatch");
	std::array<u8, 0x11a0> players{};
	require(vm::try_access(game_address::actor(0), players.data(), players.size(), false), "initial_player_read_failed");
	const u32 start_index = engine.start_index;
	{
		// Log observed and declared start values before they are checked, so a rejected checkpoint remains diagnosable.
		u32 observed_counter = 0;
		std::array<be_t<u32>, 2> observed_scene{};
		std::array<be_t<u32>, 5> observed_counters{};
		const bool c = read_word(counter_address, observed_counter);
		const bool s = vm::try_access(pbd::supported_game::scene_address, observed_scene.data(), sizeof(observed_scene), false);
		const bool w = vm::try_access(battle_counter_addresses[0], observed_counters.data(), 4, false) &&
		               vm::try_access(battle_counter_addresses[1], observed_counters.data() + 1, 4, false);
		pbd_session_log.notice("Fixture start state: input counter %s, battle consumer %s, scene %s/%s, player sha256 %s (declared: %u, %u, %u/%u, %s, source %s)",
			c ? fmt::format("%u", observed_counter) : "unreadable", w ? fmt::format("%u", u32{observed_counters[1]}) : "unreadable",
			s ? fmt::format("%u", u32{observed_scene[0]}) : "?", s ? fmt::format("%u", u32{observed_scene[1]}) : "?",
			hash_hex(players.data(), players.size()), initial_state().input_counter, initial_state().battle_counter,
			initial_state().scenes.front().first, initial_state().scenes.front().second, initial_state().player_sha256, initial_state().source);
		if (engine.session.enabled)
		{
			// Each install supplies its own character-select counters and player bytes; a session must start outside battle.
			require(c && s && w, "session_start_state_unreadable");
			require(u32{observed_scene[0]} != 17u && u32{observed_scene[0]} != 16u, "session_start_in_battle");
			auto& f = initial_state();
			f.input_counter = observed_counter - start_index;
			f.battle_counter = observed_counters[1];
			f.player_sha256 = hash_hex(players.data(), players.size());
			f.scenes = {{u32{observed_scene[0]}, u32{observed_scene[1]}}};
			f.source = "session";
		}
	}
	diagnostic_hooks::configure_frame_counter(engine);
	if (!start_index)
		require(hash_hex(players.data(), players.size()) == initial_state().player_sha256, "initial_player_hash_mismatch");
#if defined(_WIN32) || defined(__linux__)
	else
	{
		// A loaded capture must hold the exact player bytes its capturing
		// generation hashed at that same input entry.
		const auto expected = diagnostic_switch(engine.configuration, "PBD_NATIVE_CAPTURE_PLAYER_SHA256");
		require(expected && *expected, "captured_player_hash_missing");
		const pbd::env::native_string_view wide(expected);
		require(std::string(wide.begin(), wide.end()) == hash_hex(players.data(), players.size()), "captured_player_hash_mismatch");
		std::array<be_t<u32>, 2> held{};
		require(vm::try_access(game_address::held_masks, held.data(), sizeof(held), false) && held[0] == 0u && held[1] == 0u, "resumed_held_masks_nonzero");
	}
#endif
	u32 initial = 0, pointer = 0;
	require(read_word(counter_address, initial) && initial == initial_state().input_counter + start_index, "initial_consumer_mismatch");
	std::array<be_t<u32>, 4> masks{};
	require(vm::try_access(masks_address, masks.data(), sizeof(masks), false) &&
				masks[0] == 0u && masks[1] == 0u && masks[2] == 0u && masks[3] == 0u,
		"initial_masks_mismatch");
	require(scene_matches(), "initial_scene_mismatch");
	require(read_word(mapping_pointer, pointer) && pointer == mapping_base, "initial_mapping_pointer_mismatch");
	require(mapping_matches(0) && mapping_matches(1), "initial_mapping_table_mismatch");
}

void pbd::rollback_session::write_undo_policy()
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
		for (u32 page : m_engine->checkpoint.checkpoint_pages)
			static_mapped += render->iomap_table.io[page >> 20].load() != umax;
	}
	const auto text = fmt::format(
		"{\"type\":\"undo_policy\",\"admit_rsx_io\":%s,\"admit_library\":false,\"deny_spans\":%u,\"static_pages\":%u,"
		"\"render_ready\":%s,\"static_pages_rsx_io_mapped\":%u,\"gcm_io_address\":%u,\"gcm_io_size\":%u,\"gcm_command_size\":%u,"
		"\"gcm_context_addr\":%u,\"rsx_get\":%u,\"rsx_put\":%u,\"rsx_get_ea\":%u,\"rsx_label_addr\":%u,\"rsx_dma_address\":%u,\"rsx_io_mapped_mb\":[%s]}\n",
		json_bool(m_engine->undo.admit_rsx_io), m_engine->undo.deny.size(),
		m_engine->checkpoint.checkpoint_pages.size(), json_bool(render_ready), static_mapped, gcm_io, gcm_io_size, gcm_command, gcm_context, rsx_get, rsx_put, rsx_get_ea, rsx_label, rsx_dma, mapped);
	m_engine->correction.file.write(pbd::correction_journal::kind::undo_policy, text.data(), text.size());
}

void pbd::rollback_session::prepare_undo_capture()
{
	if (m_engine->correction.active || m_playback->replay.takeover_fast)
	{
		m_engine->undo.max_pages = m_playback->replay.takeover_fast ? 4096 : 512;
		for (auto& entry : m_engine->checkpoint.ring)
		{
			entry.undo_pages.reserve(m_engine->undo.max_pages);
			entry.undo_pcs.reserve(m_engine->undo.max_pages);
			entry.undo_lrs.reserve(m_engine->undo.max_pages);
			entry.skip_pages.reserve(m_engine->undo.max_pages);
			entry.skip_pcs.reserve(m_engine->undo.max_pages);
			entry.undo_bytes.reserve(m_engine->undo.max_pages * 4096ull);
		}
		m_engine->fault.never_arm_bits.assign(1u << 14, 0);
		m_engine->fault.foreign_page_bits.assign(1u << 14, 0);
		for (u32 page : m_engine->checkpoint.checkpoint_pages)
			m_engine->fault.never_arm_bits[page >> 18] |= u64{1} << ((page >> 12) & 63);
		m_engine->fault.disarmed.reserve(m_engine->undo.max_pages * 4ull);
		for (auto& entry : m_engine->checkpoint.ring)
			entry.foreign_pages.reserve(m_engine->undo.max_pages);
		// A correction rewinds at most one ring of journals, so its page lists fill inside the restore without allocating.
		const usz window_pages = m_engine->checkpoint.ring.size() * usz{m_engine->undo.max_pages};
		m_engine->correction.undo_pages.reserve(window_pages);
		m_engine->correction.skip_pages.reserve(window_pages);
		m_engine->correction.foreign_pages.reserve(window_pages);
		// Reservation stores and dcbz write through the sudo alias and cannot fault, so their span reports stay on.
		g_pbd_tick_undo_enabled.store(true, std::memory_order_release);
		if (m_engine->correction.file)
		{
			write_undo_policy();
		}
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
		require(m_engine->checkpoint.capture_tick_state, "tick_ring_requires_probe_pages");
		const auto value = pbd::session_policy::recipe_number(m_engine->launch.direct(), ring, pbd::session_policy::ring_size, 1, 16);
		require(value.has_value(), "tick_ring_size_invalid");
		m_engine->checkpoint.ring.resize(*value);
		for (auto& entry : m_engine->checkpoint.ring)
		{
			entry.pages.resize(m_engine->checkpoint.checkpoint_pages.size() * 4096ull); // Preallocated before play.
			entry.clock.reserve(64);
		}
	}
}

void pbd::rollback_session::configure_initial_state()
{
	{
		// Start state declaration. Absent = the default start state (arcade, P1 vs CPU).
		auto& f = initial_state();
		const auto number = [&](const char* name, u32& into)
		{
			if (const auto text = m_engine->configuration.find_native(name); text && *text)
			{
				require(pbd::env::parse_u32(text, into), "fixture_counter_invalid");
				f.source = "environment";
			}
		};
		number("PBD_FIXTURE_INPUT_COUNTER", f.input_counter);
		number("PBD_FIXTURE_BATTLE_COUNTER", f.battle_counter);
		if (const auto text = m_engine->configuration.find_native("PBD_FIXTURE_PLAYER_SHA256"); text && *text)
		{
			const pbd::env::native_string_view wide(text);
			require(wide.size() == 64, "fixture_player_hash_invalid");
			f.player_sha256.assign(wide.begin(), wide.end());
			for (const char ch : f.player_sha256)
				require((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'), "fixture_player_hash_invalid");
			f.source = "environment";
		}
		if (const auto text = m_engine->configuration.find_native("PBD_FIXTURE_SCENES"); text && *text)
		{
			auto scenes = pbd::env::parse_initial_scenes(text);
			require(scenes.has_value(), "fixture_scenes_invalid");
			f.scenes = std::move(*scenes);
			f.source = "environment";
		}
	}
}

void pbd::rollback_session::configure_replay_modes()
{
	const auto& config = m_engine->configuration;
	m_engine->correction.restore_suspend = switch_is(diagnostic_switch(config, "PBD_RESTORE_SUSPEND"), "1");
	if (m_engine->launch.direct() || switch_is(diagnostic_switch(config, "PBD_REPLAY_SKIP_DRAWS"), "1"))
		m_engine->correction.replay_skip_draws = true;
	// The direct policy's replay draw skips leave a re-executed frame incomplete, so it never presents one.
	if (pbd::session_policy::replay_presentation_of(m_engine->launch).withhold_exact || switch_is(diagnostic_switch(config, "PBD_REPLAY_WITHHOLD_EXACT"), "1"))
		m_engine->correction.withhold_exact = true;
	// OFF by default: bounded renderer wait at window start, in milliseconds (1-50).
	if (const auto wait = config.find_native("PBD_RESTORE_RENDER_WAIT_MS"); wait && *wait)
	{
		u32 value = 0;
		require(pbd::env::parse_u32_decimal(wait, value), "restore_render_wait_invalid");
		m_engine->correction.render.wait_ms = std::min<u32>(value, 50u);
	}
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
		engine.history.match_replay_observations.resize(engine.history.samples.size());
		engine.history.match_replay_observed.resize(engine.history.samples.size());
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
		else if (!replay_sha256_text(playback.match_replay.recipe_sha256) || !replay_sha256_text(playback.match_replay.state_sha256) ||
				 !playback.match_replay.clean_state.is_absolute())
			playback.match_replay.setup_error = "checkpoint_provenance_required";
	}
}

#endif
