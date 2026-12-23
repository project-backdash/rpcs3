#include "stdafx.h"
#include "Emu/PBD/emulator/game/pbd_move_observer.h"
#include "Emu/PBD/emulator/session/pbd_loader_observation.h"
#include "Emu/PBD/emulator/session/pbd_diagnostic_output.h"
#include "Emu/PBD/emulator/game/pbd_function_hook_event.h"
#include "Emu/PBD/core/session/pbd_setup_capture.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/display/pbd_display_shape.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"

#include <bit>

namespace pbd::fn_hook
{
	namespace random_core = pbd::supported_game::random_core;

	using namespace detail;

	bool keyed_draws_enabled() noexcept
	{
		return random_runtime().keyed_draws;
	}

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
		const auto random = random_runtime().requirements();
		const auto path = [](std::string_view name)
		{
			return pbd::configuration::current().path(name);
		};
		if (random.match_seed_set || !stage_sync_seed_missing(false, env_text, path))
			require("PBD_MATCH_SEED", 0x15a88);
		if (!path("PBD_BOOT_WITNESS").empty() || !env_text("PBD_BOOT_TARGET").empty())
			for (u32 address : {0x12d74u, 0x56258u, 0x56f20u, 0x1e9e8u, 0xafc64u, 0x5b0f0u, 0x5b0f8u, 0x159f0u, 0x15a9cu, 0x15ac4u,
					 random_core::c_library, random_core::c_library_exit, random_core::passed_state, random_core::passed_state_exit, random_core::twister, random_core::twister_exit, 0xcb96cu, 0x52298u})
				require("PBD_BOOT_WITNESS", address);
		if (random.stage_sync)
		{
			require("PBD_SESSION_STAGE_SYNC", 0x52298);
			require("PBD_SESSION_STAGE_SYNC", 0xcb96c);
			if (stage_sync_seed_missing(random.match_seed_set, env_text, path))
				errors.emplace_back("PBD_SESSION_STAGE_SYNC requires nonzero PBD_MATCH_SEED");
		}
		// The exit gate needs these four probes to hold a ready loading screen; without them it would record holds that
		// make the other player wait out the timeout, so the launch is refused.
		if (env_text("PBD_SESSION_EXIT_GATE") == "1")
		{
			std::string missing;
			for (u32 address : {0x52288u, 0x52290u, 0x117c70u, 0x117c78u})
				if (!c.sites().has_probe_at(address))
					missing += fmt::format("%s0x%x", missing.empty() ? "" : ", ", address);
			if (!missing.empty())
				errors.push_back(fmt::format("PBD_SESSION_EXIT_GATE=1 needs the loading-screen gate probes 0x52288, 0x52290, 0x117c70 and "
											 "0x117c78 in PBD_FN_PROBES; missing: %s. Add them, or set PBD_SESSION_EXIT_GATE=0.",
					missing));
		}
		if (random.draw_diagnostics || random.keyed_draws)
			for (u32 address : {random_core::c_library, random_core::passed_state, random_core::twister, 0x121de4u, 0xe85c8u, 0xe8674u,
					 0x66b14u, 0x66b38u, 0x66bbcu, 0x66c40u, 0x66cd4u, 0x162204u})
				require("Draw census/keyed draws", address);
		if (c.blocking_loads)
		{
			require("Blocking loads", 0x9a884);
			require("Blocking loads", 0x1ebe1c);
		}
		if (c.early_flush_live || flush_replayed_frames())
			require("Early flush", 0x34b9d8);
		for (const auto& [entry, leave] : random.fence)
		{
			require("RNG fence", entry);
			require("RNG fence exit", leave);
		}
		for (const auto& [entry, slot] : c.tasks.sites())
			require("Task dispatch", entry);
		for (u32 address : random.rng_audit)
			require("RNG audit", address);
		if (random.rng_repair)
			require("RNG restore exit", random.rng_exit);
#ifdef PBD_DIAGNOSTIC_BUILD
		if (voice_runtime().fatal_timeout && g_cfg.core.ppu_decoder != ppu_decoder_type::llvm)
			errors.emplace_back("PBD_VOICE_FATAL_TIMEOUT supports only the LLVM PPU decoder");
#endif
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
				const auto path = (directory / "boot-refusal.json").u8string();
				if (pbd::diagnostic_output out(std::string(path.begin(), path.end()), fs::rewrite); out)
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

	void check_hle_slot_digest(u64 digest)
	{
		if (const char* expect = pbd::configuration::current().find("PBD_HLE_ORDER_EXPECT"); expect && *expect)
		{
			if (std::strtoull(expect, nullptr, 16) != digest)
			{
				ppu_log.fatal("PBD checkpoint incompatible: HLE slot digest %016x, checkpoint expects %s", digest, expect);
				if (const auto dir = pbd::configuration::current().utf8_path("PBD_ORDINARY_OUTPUT"); !dir.empty())
				{
					const std::string text = pbd::json::object_writer{}
					                             .integer("schema", 1)
					                             .string("reason", "checkpoint_incompatible")
					                             .integer("exit_code", 79)
					                             .string("build_digest", fmt::format("%016x", digest))
					                             .string("expected", expect)
					                             .line();
					if (fs::file out(dir + "/boot-refusal.json", fs::rewrite); out)
					{
						out.write(text.data(), text.size());
						out.sync();
					}
				}
				std::fputs("PBD: checkpoint incompatible with this build (exit 79); see native log\n", stderr);
				std::fflush(stderr);
				logs::listener::sync_all();
				std::_Exit(79);
			}
			ppu_log.notice("PBD checkpoint compatible: HLE slot digest matches");
		}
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
		if (role != 1 || !vm::check_addr(pbd::supported_game::scene_address, vm::page_readable, 4) || vm::read32(pbd::supported_game::scene_address) != 3u)
			return raw;
		const u32 player = c.select_players + 0x78 * role;
		if (!c.select_work || !c.select_players || !vm::check_addr(player, vm::page_readable, 0x78) ||
			!vm::check_addr(c.select_work, vm::page_readable, 0x1b0) || vm::read8(player + 0x20) != 13)
			return raw;
		// State 13 dispatches to 0xb13a4, the stage choice input handler. Mode 1 is roulette,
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
			pbd_fn_log.warning("Stage steering tick %u: target 0x%x work 0x%x mode %u cursor %u wanted %u count %u", tick, c.steer_stage, work, mode, cursor, wanted, count);
			c.steer_last_cursor = cursor;
			c.steer_last_mode = mode;
		}
		if (wanted == ~0u || tick % 24 >= 6)
			return 0; // fail closed; six-tick press, eighteen-tick release
		if (mode != 0)
			return 0x1000; // Up from roulette -> new list; repeats from old -> roulette -> new
		if (cursor >= count)
			return 0;
		if (cursor == wanted)
			return 0x40; // Cross
		return 0x2000;   // Right, wrapping through the stock list
	}
#endif

	namespace
	{
		// Probe sites arm only for the supported title. For any other title the translator emits none and no compiled
		// object's name lists one, whatever the configured lists hold; the loader checks those lists for that title alone.
		bool armed_for_loaded_title() noexcept
		{
			return Emu.GetTitleID() == pbd::supported_game::title_id;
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
		// A fence never spans a tick boundary: one still open here lost its exit probe. Drop it (the guest keeps the advance)
		// and count it, rather than writing a stale state back later.
		if (auto& random = random_runtime(); random.fence_depth)
		{
			random.fence_depth = 0;
			random.fence_faults++;
		}
		current_tick.store(tick, std::memory_order_relaxed);
		current_pass.store(replay ? 1u : 0u, std::memory_order_relaxed);
		if (pbd::move_observer::armed())
			pbd::move_observer::begin_tick(tick);
		if (auto& c = cfg(); c.skip_guard_record)
			c.guard_history.boundary(tick, replay);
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

		// The display-shape sites only substitute a value; they never stop or skip the guest. Returns whether `address`
		// is one of them.
		bool display_shape_event(ppu_thread& ppu, u32 address) noexcept
		{
			namespace shape = pbd::display_shape;
			static std::atomic<u8> camera_state{0}, hud_state{0}, projection_state{0};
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
			if (address == shape::projection_copied)
			{
				if (!display_code_matches(projection_state, shape::projection_code, address))
					return true;
				const u32 context = static_cast<u32>(ppu.gpr[31]);
				const auto x = guest_word(context + shape::projection_x_scale);
				const auto y = guest_word(context + shape::projection_y_scale);
				if (!x || !y || !vm::check_addr(context + shape::projection_y_scale, vm::page_writable, 4))
					return true;
				if (const auto standard = shape::standard_y_scale(std::bit_cast<f32>(*x), std::bit_cast<f32>(*y)))
					vm::write32(context + shape::projection_y_scale, std::bit_cast<u32>(*standard));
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
