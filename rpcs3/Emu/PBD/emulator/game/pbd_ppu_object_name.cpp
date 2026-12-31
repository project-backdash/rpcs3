#include "stdafx.h"
#include "pbd_ppu_object_name.h"
#include "Emu/Cell/PPUAnalyser.h"
#include "Emu/Cell/PPUThread.h"
#include "pbd_fn_hook.h"
#include "Emu/PBD/core/display/pbd_display_shape.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/util/pbd_fnv1a.h"
#include "Emu/PBD/emulator/rollback/pbd_session_hooks.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/Cell/lv2/sys_sync.h"

#include <cstdio>

#ifdef LLVM_AVAILABLE
#ifdef _MSC_VER
#pragma warning(push, 0)
#else
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wold-style-cast"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wmissing-noreturn"
#pragma GCC diagnostic ignored "-Wstrict-aliasing"
#endif
#include <llvm/IR/Constants.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Module.h>
#ifdef _MSC_VER
#pragma warning(pop)
#else
#pragma GCC diagnostic pop
#endif
#endif

namespace pbd::ppu_object_name
{
	namespace
	{
		switches run_switches()
		{
			return {pbd::session_mode::rollback_input(), pbd_jit_copy16_enabled()};
		}

		hook_lists run_hook_lists()
		{
			return {pbd::fn_hook::configured_observers(), pbd::fn_hook::configured_skippable()};
		}

		object_hooks part_hooks(const ppu_module<lv2_obj>& part)
		{
			if (part.is_relocatable || !executables::native_driver(part.pbd_profile))
				return {};
			return hooks_of(part.get_funcs(), part.excluded_funcs, run_hook_lists(), run_switches());
		}
	} // namespace

	std::string hook_tag(std::span<const address> observed_sites, std::span<const address> skippable)
	{
		if (observed_sites.empty() && skippable.empty())
			return {};
		pbd::fnv1a64 hash;
		hash.add_little_endian(0x50524203u);
		hash.add_little_endian(0x50524200u);
		// Only this probe reloads its return value after the callback. Other game and firmware objects keep their names.
		if (hook_lists{observed_sites, skippable}.has_probe_at(pbd::supported_game::gpu_load_probe))
			hash.add_little_endian(0x47505501u);
		// The display-shape probes reload the register they replace (pbd_display_shape.h).
		for (const address site : {pbd::display_shape::camera_first_flag, pbd::display_shape::camera_second_flag, pbd::display_shape::hud_x_scale_site})
			if (hook_lists{observed_sites, skippable}.has_probe_at(site))
				hash.add_little_endian(0x44535201u);
		for (address site : observed_sites)
			hash.add_little_endian(site);
		hash.add_little_endian(0x534b5000u);
		for (address site : skippable)
			hash.add_little_endian(site);
		char text[16];
		std::snprintf(text, sizeof(text), "fn%08x-", static_cast<std::uint32_t>(hash.value() ^ (hash.value() >> 32)));
		return text;
	}

	std::string run_tags(const switches& run)
	{
		return run.input ? "input1-" : "";
	}

	std::string object_tags(const object_hooks& hooks)
	{
		return hook_tag(hooks.observed_sites, hooks.skippable) + (hooks.copy16 ? "cp16a-" : "");
	}

	std::optional<hook_hit> first_unnamed(std::span<const hook_hit> hits, const object_hooks& hooks, bool input)
	{
		for (const hook_hit& hit : hits)
		{
			bool named = false;
			switch (hit.kind)
			{
			case hit_kind::observe: named = hooks.sites().observes(hit.site); break;
			case hit_kind::skippable: named = hooks.sites().has_skip_path(hit.site); break;
			case hit_kind::input: named = input; break;
			case hit_kind::copy_loop: named = hooks.copy16 && copy16_loop_at(hit.site); break;
			}
			if (!named)
				return hit;
		}
		return std::nullopt;
	}

	std::string identity(std::string_view prefix, const switches& run, const hook_lists& lists)
	{
		const std::string split = "split" + std::to_string(split_revision) + "-";
		const std::string hooks = hook_tag(lists.observed_sites, lists.skippable) + (run.copy16 ? "cp16a-" : "");
		return std::string(prefix) + split + run_tags(run) + hooks;
	}

	std::string build_prefix()
	{
		// Change the ABI revision whenever emitted code changes without changing an offset, setting or tag, or older
		// cached objects are reused; game-only changes use a part tag instead.
		return pbd::ppu_import::cache_key_prefix + fmt::format("l%x-%x-%x-%x-", sizeof(ppu_thread),
													   ::offset32(&ppu_thread::state), ::offset32(&ppu_thread::gpr), ::offset32(&ppu_thread::hv_ctx));
	}

	std::string part_tags(const ppu_module<lv2_obj>& part)
	{
		if (part.is_relocatable)
			return {};
		if (!executables::native_driver(part.pbd_profile))
			// The old title-only cache could contain a timebase hook even in a part without named probes.
			return part.pbd_unknown_revision ? "no-profile1-" : "";
		const switches run = run_switches();
		return run_tags(run) + object_tags(part_hooks(part));
	}

	std::optional<hook_hit> unnamed_hit(const ppu_module<lv2_obj>& part, std::span<const hook_hit> hits)
	{
		if (hits.empty())
			return std::nullopt;
		// A relocatable part names no probe and no switch, so any hit in one is unnamed.
		return first_unnamed(hits, part_hooks(part), !part.is_relocatable && executables::native_driver(part.pbd_profile) && run_switches().input);
	}

#ifdef LLVM_AVAILABLE
	bool calls_only_named_hooks(const llvm::Module& module, const ppu_module<lv2_obj>& part)
	{
		const auto observe = module.getFunction(pbd::ppu_import::function_probe);
		if (!observe)
			return true;
		const object_hooks named = part_hooks(part);
		for (const llvm::User* user : observe->users())
		{
			const auto call = llvm::dyn_cast<llvm::CallInst>(user);
			if (!call || call->getCalledFunction() != observe)
				return false;
			const auto site = llvm::dyn_cast<llvm::ConstantInt>(call->getArgOperand(1));
			if (!site || !named.lists(static_cast<address>(site->getZExtValue())))
				return false;
		}
		return true;
	}
#endif

	std::string run_identity()
	{
		// Asked without booting, so no title is loaded: name the lists a run of the supported title emits.
		return identity(build_prefix(), run_switches(), {pbd::fn_hook::configured_observers(), pbd::fn_hook::configured_skippable()});
	}
} // namespace pbd::ppu_object_name
