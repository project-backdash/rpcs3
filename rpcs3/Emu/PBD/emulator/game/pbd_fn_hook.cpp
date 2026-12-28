#include "stdafx.h"
#include "Emu/PBD/emulator/game/pbd_move_observer.h"
#include "Emu/PBD/emulator/session/pbd_loader_observation.h"
#include "Emu/PBD/emulator/session/pbd_diagnostic_output.h"
#include "Emu/PBD/emulator/game/pbd_function_hook_event.h"
#include "Emu/PBD/core/session/pbd_setup_capture.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/display/pbd_display_shape.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"
#include "Emu/PBD/core/session/pbd_supported_title.h"
#include "Emu/PBD/core/game/pbd_function_hook_config.h"
#include "Emu/PBD/core/session/pbd_session_policy.h"
#include "Emu/PBD/emulator/session/pbd_boot_request.h"
#include "Emu/system_config.h"

#include <bit>
#include <cstdio>
#include <cstdlib>

namespace pbd::fn_hook
{
	namespace random_core = pbd::supported_game::random_core;
	namespace policy = pbd::session_policy;
	namespace boot = pbd::boot_request;

	using namespace detail;

	bool validate_configuration(const std::vector<std::pair<u32, u32>>& code_ranges)
	{
		const auto c = cfg().configured();
		auto errors = configuration_errors;
		const auto initial_errors = configuration_errors.size();
		const auto require = [&](const char* feature, u32 address)
		{
			if (!c.sites().has_probe_at(address))
				errors.push_back(fmt::format("%s requires emitted probe 0x%x", feature, address));
		};
		check_code_addresses(c, code_ranges, errors);
		const auto& random = random_runtime();
		const auto path = [](std::string_view name)
		{
			return pbd::configuration::current().path(name);
		};
		if (random.match_seed_set || !stage_sync_seed_missing(false, env_text, path))
			require("PBD_MATCH_SEED", policy::reseed_hook);
		if (!path("PBD_BOOT_WITNESS").empty() || !env_text("PBD_BOOT_TARGET").empty())
			for (u32 address : {pbd::supported_game::boundary_pc, boot::title_screen_entry, boot::mode_request_routine, boot::preference_routine,
					 boot::select_screen_point, boot::select_wait_returns[0], boot::select_wait_returns[1], pbd::replay_memory::match_initialize,
					 boot::match_initialize_points[0], boot::match_initialize_points[1], random_core::c_library, random_core::c_library_exit,
					 random_core::passed_state, random_core::passed_state_exit, random_core::twister, random_core::twister_exit,
					 policy::stage_check_end, policy::stage_check_start})
				require("PBD_BOOT_WITNESS", address);
		if (random.stage_sync)
		{
			require("PBD_SESSION_STAGE_SYNC", policy::stage_check_start);
			require("PBD_SESSION_STAGE_SYNC", policy::stage_check_end);
			if (stage_sync_seed_missing(random.match_seed_set, env_text, path))
				errors.emplace_back("PBD_SESSION_STAGE_SYNC requires nonzero PBD_MATCH_SEED");
		}
		// The exit gate needs these four probes to hold a ready loading screen; without them it would record holds that
		// make the other player wait out the timeout, so the launch is refused.
		if (env_text("PBD_SESSION_EXIT_GATE") == "1")
		{
			std::string missing;
			const auto& gate = policy::gate_hooks;
			for (u32 address : gate)
				if (!c.sites().has_probe_at(address))
					missing += fmt::format("%s0x%x", missing.empty() ? "" : ", ", address);
			if (!missing.empty())
				errors.push_back(fmt::format("PBD_SESSION_EXIT_GATE=1 needs the loading-screen gate probes 0x%x, 0x%x, 0x%x and "
											 "0x%x in PBD_FN_PROBES; missing: %s. Add them, or set PBD_SESSION_EXIT_GATE=0.",
					gate[0], gate[1], gate[2], gate[3], missing));
		}
		if (c.early_flush_live)
			require("Early flush", game_code::flip_tail);
		for (const auto& [experiment, address] : hook_experiments::required_probes())
			require(experiment, address);
		errors.insert(errors.end(), configuration_errors.begin() + initial_errors, configuration_errors.end());
		for (const auto& error : errors)
			pbd_fn_log.error("Probe configuration rejected: %s", error);
		if (!errors.empty())
			return false;
		// Probes exist only in compiled code, so only a compiled game with a boundary probe can save a setup checkpoint.
		pbd::setup_capture::served().store(c.sites().has_probe_at(pbd::supported_game::boundary_pc) && g_cfg.core.ppu_decoder == ppu_decoder_type::llvm,
			std::memory_order_release);
		if (c.requested())
			pbd_fn_log.notice("Probe configuration accepted: %u probes, %u skippable; executable ranges checked", c.observed_sites.size(), c.skippable.size());
		return true;
	}

	[[noreturn]] void reject_configuration_launch() noexcept
	{
		reject_boot_launch("probe_configuration_rejected", 78, "probe configuration rejected");
	}

	[[noreturn]] void reject_boot_launch(std::string_view reason, int code, const char* description) noexcept
	{
		// Returning a generic ELF failure opens a fatal window on savestate boot. The process records the reason and exits.
		try
		{
			const auto directory = pbd::configuration::current().path("PBD_ORDINARY_OUTPUT");
			if (!directory.empty())
			{
				const auto path = pbd::env::to_utf8(directory / "boot-refusal.json");
				if (pbd::diagnostic_output out(path, fs::rewrite); out)
				{
					const auto text = pbd::json::object_writer{}.integer("schema", 1).string("reason", reason).integer("exit_code", code).line();
					out.write(text.data(), text.size());
					out.sync();
				}
			}
		}
		catch (...)
		{
			pbd_fn_log.error("Could not write boot-refusal.json");
		}
		std::fprintf(stderr, "PBD: %s (exit %d); see native log\n", description, code);
		std::fflush(stderr);
		logs::listener::sync_all();
		std::_Exit(code);
	}

	bool requested() noexcept
	{
		return cfg().configured().requested();
	}

#ifdef PBD_DIAGNOSTIC_BUILD
	u16 steer_stage_sample(u32 role, u32 tick, u16 raw) noexcept
	{
		auto& c = cfg().test;
		if (!c.steer_stage || role > 1)
			return raw;
		// Test input starts neutral while the options handshake prepublishes its bootstrap ticks.
		if (tick == 0)
			return 0;
		if (role != 1 || !vm::check_addr(pbd::supported_game::scene_address, vm::page_readable, 4) ||
			vm::read32(pbd::supported_game::scene_address) != pbd::supported_game::scene::character_select)
			return raw;
		const u32 player = c.select_players + 0x78 * role;
		if (!c.select_work || !c.select_players || !vm::check_addr(player, vm::page_readable, 0x78) ||
			!vm::check_addr(c.select_work, vm::page_readable, 0x1b0) || vm::read8(player + 0x20) != 13)
			return raw;
		// State 13 dispatches to the stage choice input handler. Mode 1 is roulette,
		// mode 0 the new stages, mode 2 the old stages. Only published local button words change.
		const u32 work = c.select_work, mode = vm::read32(work + 0x104), cursor = vm::read32(work + 0xfc);
		const u32 count = vm::read32(work + 0x110);
		if (!count || count > 21 || mode > 2)
			return 0;
		u32 wanted = ~0u;
		for (u32 i = 0; i < count; i++)
			if (vm::read32(work + 0x118 + 4 * i) == c.steer_stage)
				wanted = i;
		// Final stage 0x23 normalizes to 0x25 in VS when the final boss is absent.
		if (wanted == ~0u && c.steer_stage == 0x25)
			for (u32 i = 0; i < count; i++)
				if (vm::read32(work + 0x118 + 4 * i) == 0x23u)
					wanted = i;
		if (cursor != c.steer_last_cursor || mode != c.steer_last_mode)
		{
			pbd_fn_log.warning(
				"Stage steering tick %u: target 0x%x work 0x%x mode %u cursor %u wanted %u count %u", tick, c.steer_stage, work, mode, cursor, wanted, count);
			c.steer_last_cursor = cursor;
			c.steer_last_mode = mode;
		}
		if (wanted == ~0u || tick % 24 >= 6)
			return 0; // fail closed; six-tick press, eighteen-tick release
		if (mode != 0)
			return pad_bits::up; // From roulette -> new list; repeats from old -> roulette -> new
		if (cursor >= count)
			return 0;
		if (cursor == wanted)
			return pad_bits::cross;
		return pad_bits::right; // Wraps through the stock list
	}
#endif

	namespace
	{
		// Probe sites arm only for the supported title. For any other title the translator emits none and no compiled
		// object's name lists one, whatever the configured lists hold; the loader checks those lists for that title alone.
		bool armed_for_loaded_title() noexcept
		{
			return pbd::supported_title::running();
		}
	} // namespace

	bool observe_at(u32 address) noexcept
	{
		if (!armed_for_loaded_title())
			return false;
		return cfg().configured().sites().observes(address);
	}

	bool skippable_at(u32 address) noexcept
	{
		if (!armed_for_loaded_title())
			return false;
		return cfg().configured().sites().has_skip_path(address);
	}

	const std::string& variant() noexcept
	{
		return cfg().configured().tag;
	}

	const std::vector<u32>& emitted_observers() noexcept
	{
		static const std::vector<u32> none;
		return armed_for_loaded_title() ? configured_observers() : none;
	}

	const std::vector<u32>& emitted_skippable() noexcept
	{
		static const std::vector<u32> none;
		return armed_for_loaded_title() ? configured_skippable() : none;
	}

	const std::vector<u32>& configured_observers() noexcept
	{
		return cfg().configured().observed_sites;
	}

	const std::vector<u32>& configured_skippable() noexcept
	{
		return cfg().configured().skippable;
	}

	void note_boundary(u32 tick, bool replay) noexcept
	{
		current_tick.store(tick, std::memory_order_relaxed);
		current_pass.store(replay ? 1u : 0u, std::memory_order_relaxed);
		if (pbd::move_observer::armed())
			pbd::move_observer::begin_tick(tick);
		hook_experiments::begin_boundary(tick, replay);
	}

	namespace
	{
		// Each display site's code is checked once: 0 unchecked, 1 matches, 2 differs (the site then changes nothing, so
		// the camera reads the flag as stored and the picture stays the game's).
		template <std::size_t N>
		bool display_code_matches(std::atomic<u8>& state, const code_digest::site<N>& code, u32 address) noexcept
		{
			u8 value = state.load(std::memory_order_acquire);
			if (!value)
			{
				value = static_cast<u8>(pbd::guest_code::matches(code) ? 1 : 2);
				if (value == 2)
					pbd_fn_log.error("Display shape: the code at 0x%x is not the supported game's; the site changes nothing.", address);
				state.store(value, std::memory_order_release);
			}
			return value == 1;
		}

		std::optional<u32> guest_word(u32 address) noexcept
		{
			if (!address || !vm::check_addr(address, vm::page_readable, 4))
				return std::nullopt;
			return +vm::read32(address);
		}

		template <std::size_t N>
		bool read_floats(u32 address, std::array<f32, N>& values) noexcept
		{
			if (!vm::check_addr(address, vm::page_readable, N * 4))
				return false;
			for (u32 i = 0; i < N; i++)
				values[i] = std::bit_cast<f32>(+vm::read32(address + i * 4));
			return true;
		}

		// Moves the library's copy of a fight's view to the place of the view's own camera. The camera words are the fight's
		// only in its scenes.
		void stand_nearer(const pbd::display_shape::standard_view& view) noexcept
		{
			namespace shape = pbd::display_shape;
			const auto scene = guest_word(pbd::supported_game::scene_address);
			const auto frame = guest_word(pbd::supported_game::frame_counter);
			const auto cut_frames = guest_word(shape::camera_cut_frames);
			const auto shot = guest_word(shape::camera_shot);
			shape::fight_camera camera{};
			std::array<f32, 1> least{};
			std::array<f32, 16> copy{};
			if (!scene || !pbd::supported_game::battle_scene(*scene) || !frame || !cut_frames || !shot || !read_floats(shape::fight_eye, camera.eye) ||
				!read_floats(shape::fight_look, camera.look) || !read_floats(shape::camera_left_fighter, camera.left) ||
				!read_floats(shape::camera_right_fighter, camera.right) || !read_floats(shape::camera_least_distance, least) ||
				!read_floats(shape::view_copy, copy) || !vm::check_addr(shape::view_depth, vm::page_writable, 4))
				return;
			camera.least_distance = least[0];
			camera.cut_frames = *cut_frames;
			camera.shot = *shot;
			camera.frame = *frame;
			static thread_local shape::camera_step step;
			if (const auto depth = shape::nearer_depth({copy[2], copy[6], copy[10], copy[14]}, camera, step.at(view, camera)))
				vm::write32(shape::view_depth, std::bit_cast<u32>(*depth));
		}

		// Puts the HUD elements a view places itself at its places, for the layout code that reads them after this.
		void place_hud(std::span<const pbd::display_shape::hud_group> hud) noexcept
		{
			namespace shape = pbd::display_shape;
			if (hud.empty() || !vm::check_addr(shape::hud_places, vm::page_writable, shape::hud_place_rows * shape::hud_place_bytes))
				return;
			for (const auto& group : hud)
				for (u32 row = group.first; row <= group.last; row += group.step)
					for (u32 i = 0; i < group.place.size(); i++)
					{
						const u32 address = shape::hud_places + row * shape::hud_place_bytes + i * 4, value = std::bit_cast<u32>(group.place[i]);
						if (vm::read32(address) != value)
							vm::write32(address, value);
					}
		}

		// The display-shape sites only substitute a value; they never stop or skip the guest. Returns whether `address`
		// is one of them.
		bool display_shape_event(ppu_thread& ppu, u32 address) noexcept
		{
			namespace shape = pbd::display_shape;
			static std::atomic<u8> camera_state{0}, places_state{0}, hud_state{0}, view_state{0}, projection_state{0};
			const shape::standard_view& view = shape::values_of(shape::requested_view());
			if (address == shape::camera_first_flag || address == shape::camera_second_flag)
			{
				if (!display_code_matches(camera_state, shape::camera_code, address))
					return true;
				// The camera always takes the 16:9 aspect. The stored flag follows this player's shape, for layout code.
				ppu.gpr[0] = 1;
				const u32 display = static_cast<u32>(ppu.gpr[3]);
				const u8 wanted = shape::layout_flag_value(shape::requested());
				if (display && vm::check_addr(display + shape::layout_flag, vm::page_writable, 1) && vm::read8(display + shape::layout_flag) != wanted)
					vm::write8(display + shape::layout_flag, wanted);
				if (shape::requested() == shape::shape::standard && display_code_matches(places_state, shape::hud_places_code, shape::hud_places))
					place_hud(view.hud);
				return true;
			}
			if (address == shape::hud_x_scale_site)
			{
				if (!display_code_matches(hud_state, shape::hud_code, address))
					return true;
				const auto object = guest_word(shape::display_handle);
				const auto serial = guest_word(shape::display_handle + 4);
				const auto object_serial = object ? guest_word(*object + shape::object_serial) : std::nullopt;
				const auto width = object ? guest_word(*object + shape::display_width) : std::nullopt;
				if (serial && object_serial && *serial == *object_serial && width && *width)
					ppu.fpr[10] = shape::hud_x_scale(*width);
				return true;
			}
			if (address == shape::view_loaded)
			{
				if (display_code_matches(view_state, shape::view_code, address) && static_cast<u32>(ppu.gpr[29]) == shape::fight_eye)
					stand_nearer(view);
				return true;
			}
			if (address == shape::projection_copied)
			{
				if (!display_code_matches(projection_state, shape::projection_code, address))
					return true;
				const u32 context = static_cast<u32>(ppu.gpr[31]);
				const auto x = guest_word(context + shape::projection_x_scale);
				const auto y = guest_word(context + shape::projection_y_scale);
				const auto angle = guest_word(shape::camera_angle), widening = guest_word(shape::camera_widening);
				if (!x || !y || !angle || !widening || !vm::check_addr(context + shape::projection_copy, vm::page_writable, 0x40))
					return true;
				const shape::camera_lens lens{std::bit_cast<f32>(*angle), std::bit_cast<f32>(*widening)};
				if (const auto standard = shape::standard_scales(view, lens, std::bit_cast<f32>(*x), std::bit_cast<f32>(*y)))
				{
					vm::write32(context + shape::projection_x_scale, std::bit_cast<u32>(standard->x));
					vm::write32(context + shape::projection_y_scale, std::bit_cast<u32>(standard->y));
				}
				return true;
			}
			return false;
		}
	} // namespace

	hook_action event(ppu_thread& ppu, u32 address) noexcept
	{
		if (display_shape_event(ppu, address))
			return hook_action::continue_guest;
		// Read the actual syscall return and the byte the decoder poll loaded, never a second sample of the job.
		if (ppu.id == pbd::supported_game::main_ppu_id)
		{
			if (address == pbd::loader_observation::reader_result)
				pbd::loader_observation::pending.reader(static_cast<u32>(ppu.gpr[3]));
			else if (address == pbd::loader_observation::decoder_result)
				pbd::loader_observation::pending.decoder(static_cast<u8>(ppu.gpr[3]));
		}
		hook_event call{cfg(), ppu, address};
		return call.run();
	}

} // namespace pbd::fn_hook

extern "C" u32 ppu_pbd_fn_observe(ppu_thread* ppu, u32 address) noexcept
{
	return static_cast<u32>(pbd::fn_hook::event(*ppu, address));
}
