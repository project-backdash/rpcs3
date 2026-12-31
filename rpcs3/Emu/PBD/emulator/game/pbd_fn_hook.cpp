#include "stdafx.h"
#include "Emu/System.h"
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
#include "Emu/PBD/core/display/pbd_held_presentation.h"
#include "Emu/PBD/platform/pbd_setup_exit.h"
#include "Emu/PBD/core/game/pbd_function_hook_config.h"
#include "Emu/PBD/emulator/session/pbd_boot_request.h"
#include "Emu/system_config.h"

#include <bit>
#include <cstdio>
#include <cstdlib>

namespace pbd::fn_hook
{
	namespace random_core = pbd::supported_game::random_core;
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
			require("PBD_MATCH_SEED", session_sites.reseed);
		if (!path("PBD_BOOT_WITNESS").empty() || !env_text("PBD_BOOT_TARGET").empty())
			for (u32 address : {pbd::supported_game::boundary_pc, boot::title_screen_entry, boot::mode_request_routine, boot::preference_routine,
					 boot::select_screen_point, boot::select_wait_returns[0], boot::select_wait_returns[1], pbd::replay_memory::match_initialize,
					 boot::match_initialize_points[0], boot::match_initialize_points[1], random_core::c_library, random_core::c_library_exit,
					 random_core::passed_state, random_core::passed_state_exit, random_core::twister, random_core::twister_exit,
					 session_sites.stage_check_end, session_sites.stage_check_start})
				require("PBD_BOOT_WITNESS", address);
		if (random.stage_sync)
		{
			require("PBD_SESSION_STAGE_SYNC", session_sites.stage_check_start);
			require("PBD_SESSION_STAGE_SYNC", session_sites.stage_check_end);
			if (stage_sync_seed_missing(random.match_seed_set, env_text, path))
				errors.emplace_back("PBD_SESSION_STAGE_SYNC requires nonzero PBD_MATCH_SEED");
		}
		// The exit gate needs these four probes to hold a ready loading screen; without them it would record holds that
		// make the other player wait out the timeout, so the launch is refused.
		if (env_text("PBD_SESSION_EXIT_GATE") == "1")
		{
			std::string missing;
			const auto gate = session_sites.slot_steps();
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

	void end_hidden_game(std::string_view reason, std::string_view text) noexcept
	{
		if (!pbd::held_presentation::standing_by(pbd::held_presentation::output()))
			return;
		pbd_fn_log.error("Hidden game ended (%s): %s", reason, text);
		reject_boot_launch(reason, 81, "hidden game ended", text.substr(0, text.find_first_of("\r\n")));
	}

	[[noreturn]] void reject_boot_launch(std::string_view reason, int code, const char* description, std::string_view detail) noexcept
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
					auto record = pbd::json::object_writer{}.integer("schema", 1).string("reason", reason).integer("exit_code", code);
					if (!detail.empty())
						record.string("detail", detail);
					const auto text = record.line();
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
		// With a renderer loaded, an ordinary exit can hang in DLL teardown.
		pbd::platform::exit_failed_setup(code);
	}

	bool requested() noexcept
	{
		return supported_title::running() && cfg().configured().requested();
	}

	bool observe_at(const executables::profile* image, u32 address) noexcept
	{
		return executables::native_driver(image) && cfg().configured().sites().observes(address);
	}

	bool skippable_at(const executables::profile* image, u32 address) noexcept
	{
		return executables::native_driver(image) && cfg().configured().sites().has_skip_path(address);
	}

	const std::string& variant() noexcept
	{
		static const std::string empty;
		return supported_title::running() ? cfg().configured().tag : empty;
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
		// Each display site's code is checked once per image: 0 unchecked, 1 matches, 2 differs (the site then changes nothing, so
		// the camera reads the flag as stored and the picture stays the game's).
		template <std::size_t N>
		bool display_code_matches(display_shape::code_check& state, const code_digest::site<N>& code, u32 address) noexcept
		{
			return state.matches(static_cast<u64>(Emu.GetEmulationIdentifier()), [&]
				{
					const bool valid = pbd::guest_code::matches(code);
					if (!valid)
						pbd_fn_log.error("Display shape: the code at 0x%x is not the supported game's; the site changes nothing.", address);
					return valid;
				});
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
			static shape::code_check camera_state, places_state, hud_state, view_state, projection_state;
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
		const auto* image = supported_title::loaded();
		if (!executables::native_driver(image))
			return hook_action::continue_guest;
		if (display_shape_event(ppu, address))
			return hook_action::continue_guest;
		// Read the actual syscall return and the byte the decoder poll loaded, never a second sample of the job.
		if (ppu.id == image->sites.main_ppu_id)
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
