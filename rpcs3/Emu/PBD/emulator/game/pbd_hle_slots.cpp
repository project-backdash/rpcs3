#include "stdafx.h"
#include "pbd_hle_slots.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_fnv1a.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/util/pbd_file_host.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <unordered_map>

namespace pbd::hle_slots
{
	namespace
	{
		struct slot
		{
			std::string key;
			u32* index; // null for a built-in function
		};

		// Slot i describes function i of ppu_function_manager, whose built-in functions are there before anything registers.
		std::vector<slot>& described(usz functions)
		{
			static std::vector<slot> slots;
			while (slots.size() < functions)
				slots.push_back({fmt::format("builtin:%u", slots.size()), nullptr});
			return slots;
		}

		constexpr const char* pinned_keys[] = {
#include "Emu/PBD/core/game/pbd_hle_pinned_order.inc"
		};

		struct fixed_order
		{
			std::vector<u32> from; // for each new slot, the slot its function registered in
			usz matched = 0;
		};

		fixed_order order_of(const std::vector<slot>& slots)
		{
			std::unordered_map<std::string_view, u32> by_key;
			for (u32 i = 0; i < slots.size(); i++)
				by_key.emplace(slots[i].key, i);

			fixed_order order;
			std::vector<bool> placed(slots.size());
			for (const char* key : pinned_keys)
			{
				const auto found = by_key.find(key);
				if (found == by_key.end() || placed[found->second])
				{
					// This build does not register the key: the "unregistered" function takes the slot, so later slots keep
					// their numbers.
					order.from.push_back(0);
					continue;
				}
				placed[found->second] = true;
				order.from.push_back(found->second);
				order.matched++;
			}
			// Functions that the table does not know follow in the order in which they registered.
			for (u32 i = 1; i < slots.size(); i++)
				if (!placed[i])
					order.from.push_back(i);
			return order;
		}

		template <typename T>
		void rearrange(std::vector<T>& values, const std::vector<u32>& from)
		{
			std::vector<T> arranged;
			arranged.reserve(from.size());
			for (const u32 old : from)
				arranged.push_back(values[old]);
			values.swap(arranged);
		}

		// Over all keys in slot order, each closed by a line feed.
		u64 digest_of(const std::vector<slot>& slots)
		{
			pbd::fnv1a64 digest;
			for (const auto& s : slots)
			{
				for (const char ch : s.key)
					digest.add_byte(static_cast<u8>(ch));
				digest.add_byte('\n');
			}
			return digest.value();
		}

	} // namespace

	// A checkpoint names the digest of the table it was made with; on any other table its slot addresses would call the
	// wrong functions.
	void refuse_other_table(u64 digest)
	{
		const char* expect = pbd::configuration::current().find("PBD_HLE_ORDER_EXPECT");
		if (!expect || !*expect)
			return;
		if (std::strtoull(expect, nullptr, 16) == digest)
		{
			ppu_log.notice("PBD checkpoint compatible: HLE slot digest matches");
			return;
		}
		bool published = false;
		pbd::try_optional([&]
			{
				ppu_log.fatal("PBD checkpoint incompatible: HLE slot digest %016x, checkpoint expects %s", digest, expect);
				const auto dir = pbd::configuration::current().path("PBD_ORDINARY_OUTPUT");
				if (dir.empty())
				{
					published = true; // No record requested.
					return;
				}
				const auto text = pbd::json::object_writer{}
				                      .integer("schema", 1)
				                      .string("reason", "checkpoint_incompatible")
				                      .integer("exit_code", 79)
				                      .string("build_digest", fmt::format("%016x", digest))
				                      .string("expected", expect)
				                      .line();
				published = pbd::file_host::publish_replacing(dir / "boot-refusal.json", dir / "boot-refusal.json.tmp", text,
					pbd::file_host::kept_through::process_end);
			});
		if (!published)
			std::fputs("PBD: could not publish boot-refusal.json\n", stderr);
		std::fputs("PBD: checkpoint incompatible with this build (exit 79); see native log\n", stderr);
		std::fflush(stderr);
		pbd::try_optional([] { logs::listener::sync_all(); });
		std::_Exit(79);
	}

	void describe(usz at, const char* key, u32* index)
	{
		// The few direct register_function<> calls give no key; their order among themselves names them.
		static u32 unkeyed = 0;
		described(at).push_back({key ? std::string(key) : fmt::format("unkeyed:%u", unkeyed++), index});
	}

	std::vector<u32> pin(std::vector<ppu_intrp_func_t>& functions, std::vector<ppu_intrp_func_t>& trampolines)
	{
		auto& slots = described(functions.size());
		const auto order = order_of(slots);
		std::vector<u32> new_slot(slots.size());
		usz moved = 0;
		for (u32 i = 0; i < order.from.size(); i++)
		{
			// Slot 0 is the "unregistered" function, which also stands in for the keys this build lacks; it does not move.
			if (const u32 old = order.from[i])
				new_slot[old] = i;
			moved += order.from[i] != i;
		}

		rearrange(functions, order.from);
		rearrange(trampolines, order.from);
		rearrange(slots, order.from);
		for (u32 i = 0; i < slots.size(); i++)
			if (slots[i].index)
				*slots[i].index = i;

		ppu_log.notice(
			"PBD HLE slot pinning: %u functions, %u pinned keys, %u matched, %u moved", new_slot.size(), std::size(pinned_keys), order.matched, moved);
		const u64 digest = digest_of(slots);
		ppu_log.notice("PBD HLE slot digest: %016x", digest);
		refuse_other_table(digest);
		return new_slot;
	}
} // namespace pbd::hle_slots
