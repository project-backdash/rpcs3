// The records of a boot (pbd_boot_request_state.h). Only diagnostic builds compile this file.
#include "stdafx.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/session/pbd_boot_request_state.h"
#include "Emu/PBD/core/game/pbd_code_digest.h"

#include <algorithm>

namespace pbd::boot_request::detail
{
	namespace game = pbd::supported_game;

	namespace
	{
		std::string digest(u32 address, u32 bytes)
		{
			std::vector<u8> data(bytes);
			if (!pbd::guest_memory::access(address, data.data(), bytes, false))
				return "unreadable";
			return pbd::json::lower_hex(pbd::code_digest::of(data));
		}

		// The code a row is written for when the game reaches it.
		constexpr std::array recorded_sites{mode_request_routine, preference_routine, pbd::replay_memory::match_initialize,
			match_initialize_points[0], match_initialize_points[1], select_screen_point, game::session_sites.stage_check_end,
			game::session_sites.stage_check_start, pbd::replay_memory::style_producer, scene_handler_points[0],
			scene_handler_points[1], battle_code_point, game::session_sites.reseed};

		// The game's three random generators, by the first and the last instruction of each.
		struct generator_code
		{
			u32 core, entry, exit;
		};
		constexpr std::array<generator_code, 3> generators{{
			{1, game::random_core::c_library, game::random_core::c_library_exit},
			{2, game::random_core::passed_state, game::random_core::passed_state_exit},
			{3, game::random_core::twister, game::random_core::twister_exit},
		}};

		// Which state a draw is made from: the thread's own for the C library, the one it was passed, or the only one.
		u32 generator_key(const ppu_thread& ppu, u32 core)
		{
			switch (core)
			{
			case 1: return static_cast<u32>(ppu.gpr[13]);
			case 2: return static_cast<u32>(ppu.gpr[3]);
			default: return core;
			}
		}
	} // namespace

	void direct_boot::open_records(const std::string& wanted)
	{
		record_draws = pbd::configuration::current().utf8_path("PBD_BOOT_WITNESS_DRAWS") != "0";
		const auto path = pbd::configuration::current().utf8_path("PBD_BOOT_WITNESS");
		if (path.empty())
			return;
		enabled = true;
		output.open(path, fs::rewrite);
		if (!output)
		{
			capped = true;
			return;
		}
		write(pbd::json::object_writer{}
				.string("type", "identity")
				.string("schema", "pbd-native-boot-witness-v1")
				.string("target", wanted)
				.boolean("control", target == boot_target::none)
				.integer("max_bytes", static_cast<u32>(pbd::diagnostics::configured_limits()[4] / 4))
				.line());
	}

	void direct_boot::write(const std::string& row)
	{
		if (!output || failure || capped)
			return;
		// The boot goes on without its records.
		if (row.size() > 65536 || output.write(row.data(), row.size()) != row.size())
		{
			capped = true;
			output.close();
		}
	}

	void direct_boot::sample(ppu_thread& ppu, const char* phase)
	{
		if (!output)
			return;
		// The time is read first, so it marks when the sample began.
		const u64 ms = elapsed();
		const u32 frame = word(game::frame_counter);
		const u32 movie = movie_child();
		std::array<u32, 6> preferences{};
		for (u32 i = 0; i < preferences.size(); ++i)
			preferences[i] = byte(game_address::save_preferences + i);
		std::array<u32, 18> styles{};
		for (u32 i = 0; i < styles.size(); ++i)
			styles[i] = byte(game_address::generated_styles + i);
		// Each caller as [thread, core, generator, caller, draws, hash].
		std::string callers = "[";
		for (const auto& [key, value] : rolls)
		{
			const auto [thread, core, generator, caller] = key;
			fmt::append(callers, "%s[%u,%u,%u,%u,%u,%u]", callers.size() > 1 ? "," : "", thread, core, generator, caller, value.count, value.hash.value());
		}
		callers += ']';
		const auto per_fighter = [](u32 address)
		{
			return std::array{halfword(game_address::actor(0) + address), halfword(game_address::actor(1) + address)};
		};
		write(pbd::json::object_writer{}
				.string("type", "state")
				.string("phase", phase)
				.integer("ms", ms)
				.integer("frame", frame)
				.integer("pad_frame", word(game_address::pad_frame))
				.integer("scene_timer", word(game_address::scene_timer))
				.integer("manager", word(game_address::scene_manager))
				.integer("pending", word(game_address::scene_request))
				.integer("scene", word(game::scene_address))
				.integer("subscene", word(game::subscene_address))
				.integer("mode", word(game::game_mode_address))
				.integer("current_phase", word(game_address::current_phase))
				.integer("pending_phase", word(game_address::pending_phase))
				.integer("native_round_ordinal", word(game_address::round_ordinal))
				.integer("title_cursor", word(game_address::title_cursor))
				.integer("title_last", byte(game_address::title_last_choice))
				.integer("title_object", title)
				.integer("title_initialized", title ? word(title + 0x80) : ~0u)
				.integer("native_title_state", title ? word(title + 0x58) : ~0u)
				.integer_array("prefs", preferences)
				.integer("rounds_source", byte(game_address::rounds_option))
				.integer("humans", word(game_address::human_mask))
				.integer_array("flow_rules", std::array{word(game_address::rule_flag), word(game_address::game_rules), word(game_address::round_time_index),
												 word(game_address::rounds_to_win), word(game_address::game_rules + 0xc), word(game_address::pause_flag)})
				.integer_array("characters", std::array{word(game_address::selected_rows[0]), word(game_address::selected_rows[1])})
				.integer_array("cursors", std::array{word(game_address::select_record(0)), word(game_address::select_record(1))})
				.integer_array("random_panels", std::array{word(game_address::select_record(0) + game_address::select_random_panel),
													word(game_address::select_record(1) + game_address::select_random_panel)})
				.integer_array("mokujin_style_table", styles)
				.integer_array("native_styles", per_fighter(actor_field::style))
				.integer_array("native_species", per_fighter(actor_field::fighter))
				.integer_array("round_random_words", per_fighter(actor_field::round_random))
				.integer("native_replay_flag", word(game_address::replay_mode_flag))
				.integer_array("availability", std::array{word(game_address::character_unlocks), word(game_address::character_unlocks + 4)})
				.integer("stage", word(game::stage_address))
				.integer_array("health", std::array{word(game_address::actor(0) + actor_field::life), word(game_address::actor(1) + actor_field::life)})
				.integer("battle_timer", word(game_address::round_timer))
				.integer_array("flow_lcg", std::array{word(game_address::flow_random[0]), word(game_address::flow_random[1])})
				.integer("media_generation", media_generation)
				.integer("media_worker", media_worker)
				.integer("media_allocations_live", media_allocations.size())
				.boolean("media_free_observed", media_free_observed)
				.boolean("media_exit_observed", media_exit_observed)
				.integer("movie_child", movie)
				.integer("movie_task_state", movie ? word(movie + title_task::state) : ~0u)
				.integer("movie_stop_requested", movie ? word(movie + title_task::stop_requested) : ~0u)
				.boolean("teardown_requested", teardown_requested)
				.integer("demux_state", word(game_address::movie_demuxer_state))
				.integer("demux_joined", byte(game_address::movie_demuxer_joined))
				.integer("libc_seed", word(static_cast<u32>(ppu.gpr[13]) - game::random_tls::seed_before_r13))
				.string("libc_shuffle_sha256", digest(static_cast<u32>(ppu.gpr[13]) + game::random_tls::flag_after_r13, game::random_tls::state_bytes))
				.integer("mt_index", word(game_address::mt_index))
				.string("mt_table_sha256", digest(game_address::mt_state, game_address::mt_words * 4))
				.integer("draws", draws)
				.integer("unmatched", unmatched)
				.value("rng_callers", callers)
				.line());
	}

	void direct_boot::record_boundary(ppu_thread& ppu)
	{
		const u32 frame = word(game::frame_counter);
		const std::array<u32, 4> now{word(game_address::scene_manager), word(game::scene_address),
			word(game::subscene_address), word(game::game_mode_address)};
		const std::array<u32, 2> phase{word(game_address::current_phase), word(game_address::pending_phase)};
		if (now != previous || phase != previous_phase || (frame != last_frame && frame % 60 == 0))
			sample(ppu, "boundary");
		previous = now;
		last_frame = frame;
		previous_phase = phase;
	}

	void direct_boot::record_owner(ppu_thread& ppu, u32 address)
	{
		if (address == game::boundary_pc && !pbd::guest_call::active())
			record_boundary(ppu);
		if (std::ranges::find(recorded_sites, address) != recorded_sites.end())
		{
			const u64 ms = elapsed();
			const u32 frame = word(game::frame_counter);
			write(pbd::json::object_writer{}
					.string("type", "native_entry")
					.integer("ms", ms)
					.integer("address", address)
					.integer("r3", static_cast<u32>(ppu.gpr[3]))
					.integer("r4", static_cast<u32>(ppu.gpr[4]))
					.integer("lr", static_cast<u32>(ppu.lr))
					.integer("frame", frame)
					.line());
			sample(ppu, "native_entry");
		}
		if ((address == select_wait_returns[0] || address == select_wait_returns[1]) && select_wait_observations++ < 128)
		{
			const u64 ms = elapsed();
			const u32 frame = word(game::frame_counter);
			write(pbd::json::object_writer{}
					.string("type", "native_select_wait")
					.integer("ms", ms)
					.integer("frame", frame)
					.integer("address", address)
					.integer("getter_return", static_cast<u32>(ppu.gpr[3]))
					.integer("mode", word(game::game_mode_address))
					.integer("scene", word(game::scene_address))
					.boolean("request_applied", applied)
					.line());
		}
	}

	void direct_boot::record_draw(ppu_thread& ppu, u32 address)
	{
		if (!output || !record_draws)
			return;
		const auto generator = std::ranges::find_if(generators, [address](const generator_code& code)
			{
				return address == code.entry || address == code.exit;
			});
		if (generator == generators.end())
			return;
		const u32 core = generator->core;
		const auto key = std::pair{ppu.id, core};
		const auto found = pending.find(key);
		if (address == generator->entry)
		{
			if (found != pending.end() || pending.size() >= 256)
				++unmatched;
			else
				pending[key] = {static_cast<u32>(ppu.lr), generator_key(ppu, core), word(game::frame_counter), ppu.gpr[1]};
			return;
		}
		if (found == pending.end())
		{
			++unmatched;
			return;
		}
		const auto call = found->second;
		pending.erase(found);
		const auto roll = std::tuple{ppu.id, core, call.key, call.caller};
		const bool returned = call.sp == ppu.gpr[1] && call.caller == static_cast<u32>(ppu.lr);
		if (!returned || (rolls.size() >= 256 && !rolls.contains(roll)))
		{
			++unmatched;
			return;
		}
		auto& f = rolls[roll];
		const u32 value = static_cast<u32>(ppu.gpr[3]);
		++f.count;
		++draws;
		for (const u32 shift : {24u, 16u, 8u, 0u})
			f.hash.add_byte(static_cast<u8>(value >> shift));
		write(pbd::json::object_writer{}
				.string("type", "draw")
				.integer("thread", ppu.id)
				.integer("core", core)
				.integer("generator", call.key)
				.integer("caller", call.caller)
				.integer("frame", call.frame)
				.integer("value", value)
				.integer("count", f.count)
				.integer("hash", f.hash.value())
				.line());
	}
} // namespace pbd::boot_request::detail
