#pragma once

#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/display/pbd_display_shape.h"

// The probe part of a game object's name, shared by the namer (PPUThread.cpp) and the translator.
// Why an object names only its own probes: docs/design/ppu-object-names.md.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct lv2_obj;
template <typename Type>
struct ppu_module;
namespace llvm
{
	class Module;
}

// Cached objects import these exact names. The translator, host and object validator must agree.
namespace pbd::ppu_import
{
	// Every cached object name starts with this. Changing it discards every player's compiled cache.
	inline constexpr auto cache_key_prefix = "v9-dr2026-abi7-";
	inline constexpr auto update_latch = "__dr2026_update_latch";
	inline constexpr auto function_probe = "__dr2026_fn_probe";
	inline constexpr auto read_timebase = "__dr2026_get_tb";
}

namespace pbd::ppu_object_name
{
	using address = std::uint32_t;

	// JIT copy16 emits an unrolled fast path for these guest copy loops (PPUTranslator.cpp). `end` closes the seven words
	// the translator checks for probes before it unrolls a loop, and is where execution continues after the unrolled loop.
	struct copy_loop
	{
		address head;
		address end;
	};
	inline constexpr copy_loop copy16_loops[] = {{0x355c80, 0x355c9c}, {0x355b4c, 0x355b68}};

	// Where execution continues after the unrolled copy loop starting at `head`; 0 when no loop starts there.
	constexpr address copy16_end(address head) noexcept
	{
		for (const auto& loop : copy16_loops)
			if (loop.head == head)
				return loop.end;
		return 0;
	}

	// The run's switches that shape every game object's code.
	struct switches
	{
		bool input = false;  // the input probes
		bool copy16 = false; // JIT copy16
	};

	// The function probes a run emits: each list sorted, the two disjoint.
	struct hook_lists
	{
		std::span<const address> observed_sites;
		std::span<const address> skippable;

		bool observes(address site) const noexcept
		{
			return std::binary_search(observed_sites.begin(), observed_sites.end(), site);
		}

		bool has_skip_path(address site) const noexcept
		{
			return std::binary_search(skippable.begin(), skippable.end(), site);
		}

		bool has_probe_at(address site) const noexcept
		{
			return observes(site) || has_skip_path(site);
		}
	};

	// The function probes and copy loops one object's code depends on.
	struct object_hooks
	{
		std::vector<address> observed_sites;
		std::vector<address> skippable;
		bool copy16 = false;

		hook_lists sites() const noexcept
		{
			return {observed_sites, skippable};
		}

		bool lists(address site) const noexcept
		{
			return sites().has_probe_at(site);
		}
	};

	// What the translator found while it built an object (PPUTranslator.cpp): a probe it tested for and found at `site`, or a
	// copy loop it unrolled there. ppu_initialize2 writes the object only when its name lists every one.
	enum class hit_kind : std::uint8_t
	{
		observe,   // pbd::fn_hook::observe_at, named by the object's probe tag
		skippable, // pbd::fn_hook::skippable_at, likewise
		input,     // pbd::rollback_session::slot_for, named by the run's input tag
		copy_loop, // an unrolled copy loop head, named by "cp16a-"
	};

	struct hook_hit
	{
		address site;
		hit_kind kind;
	};

	// "fn<hash>-" for a probe set, empty for none. The two leading words name the emitted probe shape: a tri-state answer
	// and a fatal branch before the instruction.
	inline std::string hook_tag(std::span<const address> observed_sites, std::span<const address> skippable)
	{
		if (observed_sites.empty() && skippable.empty())
			return {};
		std::uint64_t h = 0xcbf29ce484222325ull;
		const auto mix = [&h](address value)
		{
			for (int i = 0; i < 4; i++)
			{
				h ^= (value >> (8 * i)) & 0xff;
				h *= 0x100000001b3ull;
			}
		};
		mix(0x50524203u);
		mix(0x50524200u);
		// Only this probe reloads its return value after the callback. Other game and firmware objects keep their names.
		if (hook_lists{observed_sites, skippable}.has_probe_at(pbd::supported_game::gpu_load_probe))
			mix(0x47505501u);
		// The display-shape probes reload the register they replace (pbd_display_shape.h).
		for (const address site : {pbd::display_shape::camera_first_flag, pbd::display_shape::camera_second_flag, pbd::display_shape::hud_x_scale_site})
			if (hook_lists{observed_sites, skippable}.has_probe_at(site))
				mix(0x44535201u);
		for (address site : observed_sites)
			mix(site);
		mix(0x534b5000u);
		for (address site : skippable)
			mix(site);
		char text[16];
		std::snprintf(text, sizeof(text), "fn%08x-", static_cast<std::uint32_t>(h ^ (h >> 32)));
		return text;
	}

	namespace detail
	{
		using range = std::pair<std::uint64_t, std::uint64_t>;

		inline void collect(std::span<const address> sorted, const range& where, std::vector<address>& out)
		{
			for (auto it = std::lower_bound(sorted.begin(), sorted.end(), where.first); it != sorted.end() && *it < where.second; ++it)
				out.push_back(*it);
		}

		inline void tidy(std::vector<address>& list)
		{
			std::sort(list.begin(), list.end());
			list.erase(std::unique(list.begin(), list.end()), list.end());
		}
	} // namespace detail

	// Every probe the translator can test while it builds `functions` (each with addr and size; an empty or excluded one is not
	// built): the instructions of each function and the probe window of a copy loop it unrolls.
	template <typename Functions>
	object_hooks hooks_of(const Functions& functions, std::span<const address> excluded, const hook_lists& lists, const switches& run)
	{
		object_hooks out;
		std::vector<detail::range> ranges;
		for (const auto& function : functions)
		{
			if (!function.size || std::find(excluded.begin(), excluded.end(), function.addr) != excluded.end())
				continue;
			const detail::range body{function.addr, std::uint64_t{function.addr} + function.size};
			ranges.push_back(body);
			for (const auto& loop : copy16_loops)
			{
				if (run.copy16 && loop.head >= body.first && loop.head < body.second)
				{
					out.copy16 = true;
					ranges.emplace_back(loop.head, loop.end);
				}
			}
		}
		for (const auto& where : ranges)
		{
			detail::collect(lists.observed_sites, where, out.observed_sites);
			detail::collect(lists.skippable, where, out.skippable);
		}
		detail::tidy(out.observed_sites);
		detail::tidy(out.skippable);
		return out;
	}

	// The tag every game object of a run carries before its own probe tags.
	inline std::string run_tags(const switches& run)
	{
		return run.input ? "input1-" : "";
	}

	// An object's own tags: the probes it reaches, and "cp16a-" when it holds an unrolled copy loop.
	inline std::string object_tags(const object_hooks& hooks)
	{
		return hook_tag(hooks.observed_sites, hooks.skippable) + (hooks.copy16 ? "cp16a-" : "");
	}

	// The first hit an object's name does not list, so two objects with different code never share a name.
	inline std::optional<hook_hit> first_unnamed(std::span<const hook_hit> hits, const object_hooks& hooks, bool input)
	{
		for (const hook_hit& hit : hits)
		{
			bool named = false;
			switch (hit.kind)
			{
			case hit_kind::observe: named = hooks.sites().observes(hit.site); break;
			case hit_kind::skippable: named = hooks.sites().has_skip_path(hit.site); break;
			case hit_kind::input: named = input; break;
			case hit_kind::copy_loop: named = hooks.copy16 && copy16_end(hit.site) != 0; break;
			}
			if (!named)
				return hit;
		}
		return std::nullopt;
	}

	// Bump with any change to how the executable is split into functions and objects, so a launcher comparing
	// identities prepares again.
	inline constexpr unsigned split_revision = 1;

	// Everything a game object's name takes from the build and run besides code, settings and CPU; equal identities
	// name every object alike.
	inline std::string identity(std::string_view prefix, const switches& run, const hook_lists& lists)
	{
		const std::string split = "split" + std::to_string(split_revision) + "-";
		const std::string hooks = hook_tag(lists.observed_sites, lists.skippable) + (run.copy16 ? "cp16a-" : "");
		return std::string(prefix) + split + run_tags(run) + hooks;
	}

	// The start of every object name: the name and ABI revisions and the ppu_thread layout the generated code bakes in.
	std::string build_prefix();
	// What follows the prefix: the run's switch tag and the object's own probe tags. None for a relocatable module (a
	// firmware library), which no PBD code reaches.
	std::string part_tags(const ppu_module<lv2_obj>& part);
	// The first hit of the translator that built `part` its name does not list (first_unnamed); such an object is not written.
	std::optional<hook_hit> unnamed_hit(const ppu_module<lv2_obj>& part, std::span<const hook_hit> hits);
	// False when `module` calls a function probe at a site the name of `part` does not list: such an object is not written.
	bool calls_only_named_hooks(const llvm::Module& module, const ppu_module<lv2_obj>& part);
	// The identity of a run with this process's environment, printed by --pbd-ppu-codegen.
	std::string run_identity();
} // namespace pbd::ppu_object_name
