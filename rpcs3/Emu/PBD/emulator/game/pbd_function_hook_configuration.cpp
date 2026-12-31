#include "stdafx.h"
#include "Emu/PBD/emulator/game/pbd_move_observer.h"
#include "Emu/PBD/emulator/session/pbd_loader_observation.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/emulator/diagnostics/pbd_function_hook_experiments.h"
#include "Emu/PBD/core/session/pbd_session_policy.h"
#include "Emu/PBD/core/util/pbd_env_parse.h"
#include "Emu/PBD/core/practice/pbd_throw_break.h"
#include "Emu/PBD/emulator/customs/pbd_custom_editor.h"
#include "Emu/PBD/core/customs/pbd_custom_wire.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/core/match/pbd_character_rule.h"
#include "Emu/PBD/emulator/match/pbd_hidden_selection.h"
#include "Emu/PBD/emulator/practice/pbd_practice_paint.h"
#include "Emu/PBD/core/display/pbd_display_shape.h"
#include "Emu/PBD/core/replay/pbd_replay_viewer_model.h"
#include "Emu/PBD/emulator/game/pbd_supported_executable.h"
#include "Emu/PBD/core/game/pbd_function_hook_config.h"
#include "Emu/PBD/core/practice/pbd_practice_presentation.h"
#include "Emu/PBD/core/replay/pbd_replay_viewer_menu.h"
#include "Emu/PBD/emulator/display/pbd_frame_presentation.h"
#include "Emu/PBD/emulator/game/pbd_game_lifecycle.h"
#include "Emu/PBD/emulator/replay/pbd_direct_match.h"
#include "Emu/PBD/emulator/match/pbd_rank_screens.h"
#include "Emu/PBD/emulator/practice/pbd_practice_native.h"
#include "Emu/PBD/emulator/replay/pbd_live_replay.h"

#include <algorithm>
#include <iterator>

namespace pbd::fn_hook::detail
{
	std::vector<std::string> configuration_errors;
	std::string env_text(const char* name)
	{
		std::string text;
#ifdef _WIN32
		if (const auto value = pbd::configuration::current().find_wide(name); value && *value)
		{
			const std::wstring_view wide(value);
			for (const wchar_t c : wide)
			{
				if (c > 127)
				{
					configuration_errors.emplace_back(std::string(name) + ": expected ASCII configuration text");
					return {};
				}
				text.push_back(static_cast<char>(c));
			}
		}
#else
		if (const auto value = pbd::configuration::current().find(name); value && *value)
			text = value;
#endif
		return text;
	}

	std::vector<std::pair<std::string, std::vector<u32>>> supplied_addresses;

	void sort_unique(std::vector<u32>& addresses)
	{
		std::sort(addresses.begin(), addresses.end());
		addresses.erase(std::unique(addresses.begin(), addresses.end()), addresses.end());
	}

	std::vector<u32> parse_raw(const char* name)
	{
		auto parsed = parse_hook_addresses(name, env_text(name));
		configuration_errors.insert(configuration_errors.end(), parsed.errors.begin(), parsed.errors.end());
		supplied_addresses.emplace_back(name, parsed.values);
		return parsed.values;
	}

	std::vector<u32> parse_list(const char* name)
	{
		auto out = parse_raw(name);
		sort_unique(out);
		return out;
	}

	u64 parse_number(const char* name, u64 fallback)
	{
		const std::string text = env_text(name);
		if (text.empty())
			return fallback;
		// Hexadecimal takes a lowercase 0x prefix; anything else is decimal.
		u64 value = 0;
		if (!pbd::env::parse_unsigned(std::string_view(text), value, UINT64_MAX, text.starts_with("0x") ? 0u : 10u))
		{
			configuration_errors.emplace_back(std::string(name) + ": invalid unsigned number");
			return fallback;
		}
		return value;
	}

	// Player builds always hand each frame to the renderer at its flip tail.
	bool early_flush_live_requested()
	{
#ifdef PBD_DIAGNOSTIC_BUILD
		return parse_number("PBD_EARLY_FLUSH_LIVE", 1) == 1;
#else
		return true;
#endif
	}

	void config::configure_observed_sites()
	{
		observed_sites = parse_list("PBD_FN_PROBES");
		// The profile balance words are checked at the initialized select on setup and every restored start, offline too.
		// Costume cards and first-use pictures share this boundary.
		if (pbd::session_mode::offline_play() || pbd::custom_wire::enabled() ||
			pbd::supported_executable::running())
			observed_sites.push_back(pbd::supported_game::boundary_pc);
		if (launch.selected == pbd::session_policy::mode::invalid)
			configuration_errors.emplace_back("PBD_SESSION_POLICY: unknown policy");
		if (launch.direct() || env_text("PBD_BATTLE_CLOCK") == "2")
			observed_sites.push_back(pbd::supported_game::gpu_load_probe);
		if (launch.direct() || !env_text("PBD_PEER_ROLE").empty())
			observed_sites.insert(observed_sites.end(), {pbd::loader_observation::reader_result, pbd::loader_observation::decoder_result});
		if (launch.direct())
		{
			observed_sites.push_back(session_sites.reseed);
			if (launch.stage_sync)
				std::ranges::copy(session_sites.stage_checks(), std::back_inserter(observed_sites));
			if (launch.exit_gate)
				std::ranges::copy(session_sites.slot_steps(), std::back_inserter(observed_sites));
		}
		namespace mem = pbd::replay_memory;
		if (pbd::live_replay::requested())
			observed_sites.insert(observed_sites.end(), {mem::match_initialize, mem::style_producer});
		// A watcher that joins after the first game starts from that game's capsule; its hidden preparation must emit
		// the same probes, because objects are named after them.
		const auto* prepare_for = pbd::configuration::current().find("PBD_PREPARE_FOR");
		const auto* capsule = pbd::configuration::current().find("PBD_SPECTATOR_NATIVE_2");
		const bool mid_set_watch_preparation =
			prepare_for && std::string_view(prepare_for) == "watch" && capsule && std::string_view(capsule) == "1";
		if (pbd::direct_match::requested() || mid_set_watch_preparation)
			observed_sites.insert(observed_sites.end(), {mem::match_initialize, mem::style_producer, mem::resource_handoff});
#ifdef PBD_DIAGNOSTIC_BUILD
		test.steer_stage = static_cast<u32>(parse_number("PBD_TEST_STEER_STAGE", 0));
		if (test.steer_stage)
			observed_sites.push_back(pbd::hidden_selection::select_input);
		test.voice_delay_us = std::min<u64>(parse_number("PBD_TEST_VOICE_CLAIM_DELAY_US", 0), 1000000);
#endif
		configure_voice_trace();
		voice_runtime().lock = parse_number("PBD_VOICE_CLAIM_LOCK", 0) == 1;
		// The voice-allocation probes, in every run, keep allocation health observable when the optional claim lock is off.
		// Like every list here, they reach the translator and the loader only for the supported title.
		observed_sites.insert(observed_sites.end(), game_code::voice_probes.begin(), game_code::voice_probes.end());
		// The camera setup's flag loads, in every run, so no stored layout flag reaches the camera; a 4:3 run adds the HUD
		// scale and the projection copy (pbd_display_shape.h).
		observed_sites.insert(observed_sites.end(), pbd::display_shape::camera_sites.begin(), pbd::display_shape::camera_sites.end());
		if (!pbd::display_shape::parse(env_text("PBD_DISPLAY_SHAPE").c_str()))
			configuration_errors.emplace_back("PBD_DISPLAY_SHAPE: expected 16:9 or 4:3");
		else if (pbd::display_shape::requested() == pbd::display_shape::shape::standard)
		{
			observed_sites.insert(observed_sites.end(), pbd::display_shape::standard_sites.begin(), pbd::display_shape::standard_sites.end());
			if (!pbd::display_shape::parse_view(env_text("PBD_DISPLAY_VIEW").c_str()))
				configuration_errors.emplace_back("PBD_DISPLAY_VIEW: expected arcade, or unset for a PS3's picture");
		}
		pbd::rank_screens::configure();
		if (pbd::rank_screens::enabled())
			observed_sites.insert(observed_sites.end(), {pbd::rank_screens::after_battle_setup, pbd::rank_screens::after_match_bookkeeping});
		sort_unique(observed_sites);
	}

	void config::configure_skippable()
	{
		skippable = parse_list("PBD_FN_SKIPPABLE");
		if (pbd::session_mode::customize())
		{
			skippable.insert(skippable.end(), pbd::custom_editor::profile_draws.begin(), pbd::custom_editor::profile_draws.end());
			observed_sites.push_back(pbd::custom_editor::select_rank_update);
			sort_unique(observed_sites);
		}
		const auto replay = pbd::session_policy::replay_presentation_of(launch, session_sites);
		skippable.insert(skippable.end(), replay.skips.begin(), replay.skips.end());
		skippable.insert(skippable.end(), replay.fight_skips.begin(), replay.fight_skips.end());
		sort_unique(skippable);
		// A hidden preparation (PBD_PREPARE_FOR=lobby or watch) opens no channel, yet it must emit exactly the code a lobby set
		// or a watcher emits: the objects are named after the emitted set, and any difference makes the real start compile again.
		const std::string prepare_for = env_text("PBD_PREPARE_FOR");
		const bool lobby_code = !pbd::configuration::current().path("PBD_SET_CHANNEL").empty() || prepare_for == "lobby";
		const bool watch_code = !pbd::configuration::current().path("PBD_SPECTATOR_CHANNEL").empty() || prepare_for == "watch";
		if (lobby_code && (launch.exit_gate || parse_number("PBD_SESSION_EXIT_GATE", 0) == 1))
		{
			// The lobby's natural Rematch loader has a final weak-handle test before the resource load.
			skippable.push_back(game_code::readiness_test);
		}
		if (lobby_code || watch_code)
		{
			skippable.insert(skippable.end(), {pbd::character_rule::availability_check, pbd::character_rule::saved_fighter_reader});
			sort_unique(skippable);
		}
		// The result screen's style test, in every session: the gate, a watched game and a replay each decide at run time.
		if (pbd::session_mode::active())
		{
			skippable.push_back(pbd::game_address::style_ready_test);
			sort_unique(skippable);
		}
		// The throw break rule's probes, in every session. Its switch and L decide at run time, so a hidden preparation and
		// the start it prepares emit the same code.
		if (pbd::session_mode::active())
		{
			observed_sites.insert(observed_sites.end(), pbd::throw_break::input_hook_sites.begin(), pbd::throw_break::input_hook_sites.end());
			sort_unique(observed_sites);
		}
		// The tick rows are read at session callbacks, not probe sites, so asking for them changes no compiled code.
		pbd::move_observer::configure();
		if (pbd::practice::requested() || pbd::replay_viewer::requested())
		{
			const auto& frame_sites = pbd::practice::native::frame_site::all;
			observed_sites.insert(observed_sites.end(), frame_sites.begin(), frame_sites.end());
			sort_unique(observed_sites);
		}
		if (pbd::practice::requested())
		{
			// Only Practice emits this narrow pause paint scope; native resource creation still runs in full.
			namespace paint = pbd::practice::paint;
			observed_sites.insert(observed_sites.end(), {paint::pause_draw, paint::pause_draw_exit});
			skippable.insert(skippable.end(), {paint::menu_text_draw, paint::menu_resource_draw});
			if (pbd::game_lifecycle::requested())
				observed_sites.insert(observed_sites.end(), {pbd::game_lifecycle::reset_phase, pbd::game_lifecycle::wall_phase});
			sort_unique(observed_sites);
			sort_unique(skippable);
		}
		// Lobby sets time their fights and every start hands frames to the renderer at the flip tail, so these probes
		// are emitted there and in hidden preparations alike.
		if (pbd::frame_presentation::queue_tags_enabled() || (prepare_for == "lobby" && env_text("PBD_SESSION") == "1") ||
			early_flush_live_requested())
		{
			observed_sites.insert(observed_sites.end(), {game_code::set_flip, game_code::flip_tail, game_code::present_end});
			sort_unique(observed_sites);
		}
	}

	void config::configure_runtime_skips()
	{
		// A skippable address is also a probe; keep the two lists disjoint so observe_at/skippable_at answer once.
		observed_sites.erase(std::remove_if(observed_sites.begin(), observed_sites.end(), [this](u32 a)
								 {
									 return configured().sites().has_skip_path(a);
								 }),
			observed_sites.end());
		const auto replay = pbd::session_policy::replay_presentation_of(launch, session_sites);
		skip.assign(replay.skips.begin(), replay.skips.end());
		skip.insert(skip.end(), replay.fight_skips.begin(), replay.fight_skips.end());
		fight_skips.assign(replay.fight_skips.begin(), replay.fight_skips.end());
		std::sort(fight_skips.begin(), fight_skips.end());
		gate_player_draw = replay.player_draw_gate;
		gate_stage_camera = replay.stage_camera_gate;
		hook_experiments::add_skips(*this);
		sort_unique(skip);
		// Runtime skips require a conditional return emitted at the same entry.
		for (u32 a : skip)
			if (!configured().sites().has_skip_path(a))
				configuration_errors.push_back(fmt::format("Runtime skip 0x%x is not skippable", a));
	}

	void config::configure_random_state()
	{
		auto& random = random_runtime();
		if (const u64 seed = parse_number("PBD_MATCH_SEED", 0))
		{
			random.match_seed_set = true;
			random.match_seed_base = static_cast<u32>(seed);
		}
		random.stage_sync = launch.stage_sync || parse_number("PBD_SESSION_STAGE_SYNC", 0) == 1;
	}

	void config::name_compiled_code()
	{
		// Only emitted probes affect the object tag; changing what is skipped at run time reuses the same compiled code.
		if (!observed_sites.empty() || !skippable.empty())
			tag = pbd::ppu_object_name::hook_tag(observed_sites, skippable);
	}

	void probe_capture::configure_capacity()
	{
		m_max_events = parse_number("PBD_FN_MAX_EVENTS", 0);
		if (m_max_events)
		{
			try
			{
				m_events.resize(static_cast<usz>(m_max_events));
			}
			catch (...)
			{
				pbd_fn_log.error("Probe event capture disabled: %u records could not be allocated.", m_max_events);
				m_events.clear();
				m_max_events = 0;
			}
		}
	}

	config::config()
	{
		early_flush_live = early_flush_live_requested();
		configure_observed_sites();
		configure_skippable();
		hook_experiments::add_probes(*this);
		// Preserve every existing probe, including diagnostics and replay analysis. Only the two new
		// observations bypass the general dispatcher. Compile the same sites for all local choices.
		namespace mode = pbd::session_mode;
		if (mode::active() || mode::rollback_input() || mode::offline_versus() || mode::match_standby())
		{
			namespace site = pbd::practice::native::frame_site;
			const auto sites = configured().sites();
			hud_commit_only = !sites.has_probe_at(site::commit);
			hud_contact_only = !sites.has_probe_at(site::contact);
			if (hud_commit_only)
				observed_sites.push_back(site::commit);
			if (hud_contact_only)
				observed_sites.push_back(site::contact);
			sort_unique(observed_sites);
		}
		configure_runtime_skips();
		hook_experiments::configure();
		configure_random_state();
		name_compiled_code();
		recorded.probe.configure_capacity();
	}

	config& cfg() noexcept
	{
		// Publish only the process settings, once their lists and the recorder are ready. A report must
		// never be the first caller here: constructing the lists can allocate even with no switches set.
		struct process_config
		{
			config value;
			process_config()
			{
				recorded.settings.store(&value, std::memory_order_release);
			}
			~process_config()
			{
				recorded.settings.store(nullptr, std::memory_order_release);
			}
		};
		static process_config instance;
		return instance.value;
	}
	void check_code_addresses(const configured_hooks& c, const std::vector<std::pair<u32, u32>>& code_ranges, std::vector<std::string>& errors)
	{
		for (const auto& [name, addresses] : supplied_addresses)
		{
			std::string parsed;
			for (u32 address : addresses)
			{
				parsed += fmt::format("%s0x%x", parsed.empty() ? "" : ",", address);
				if (!address_in_code(address, code_ranges))
					errors.push_back(fmt::format("%s: 0x%x outside executable ELF LOAD bytes", name, address));
			}
			if (!addresses.empty())
				pbd_fn_log.notice("Probe configuration %s = %s", name, parsed);
		}
		for (const auto* addresses : {&c.observed_sites, &c.skippable})
			for (u32 address : *addresses)
				if (!address_in_code(address, code_ranges))
					errors.push_back(fmt::format("Emitted probe 0x%x outside executable ELF LOAD bytes", address));
	}

} // namespace pbd::fn_hook::detail
