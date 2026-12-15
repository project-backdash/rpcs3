#pragma once

#include "Emu/PBD/core/game/pbd_game_addresses.h"

// Guest generator observations used only by the live recorder.
namespace
{
	bool word(u32 address, u32& value) noexcept
	{
		be_t<u32> bytes{};
		if (!vm::try_access(address, &bytes, sizeof(bytes), false))
			return false;
		value = bytes;
		return true;
	}
	json bytes(u32 address, usz count, bool& read)
	{
		std::vector<u8> buffer(count);
		if (!vm::try_access(address, buffer.data(), count, false))
		{
			read = false;
			return {};
		}
		return json::string(pbd::json::lower_hex(buffer));
	}
	json number(u32 address, bool& read)
	{
		u32 value = 0;
		if (!word(address, value))
		{
			read = false;
			return {};
		}
		return json::number(value);
	}
	json shared_libc(ppu_thread& owner, bool& read)
	{
		const u32 tls = static_cast<u32>(owner.gpr[13]);
		auto seed = bytes(tls - 0x7000, 4, read), tail = bytes(tls + 0x9094, 136, read);
		if (seed.kind != pbd::set_channel::json_kind::string || tail.kind != pbd::set_channel::json_kind::string)
			return {};
		return json::string(seed.text + tail.text);
	}
	json generators(ppu_thread& owner, bool& read)
	{
		u32 index = 0, table = 0;
		if (!word(pbd::supported_game::toc - 0x7028, index) || !word(pbd::supported_game::toc - 0x702c, table) ||
			index != pbd::game_address::mt_index || table != pbd::game_address::mt_state)
			read = false;
		// A stable owner sample does not assert that another guest producer was parked.
		std::vector<be_t<u32>> mt(624), again(624);
		u32 first = 0, last = 0;
		const bool stable = index && table && word(index, first) &&
		                    vm::try_access(table, mt.data(), 624 * 4, false) &&
		                    vm::try_access(table, again.data(), 624 * 4, false) && word(index, last) && mt == again && first == last;
		if (!stable || first > 624)
			read = false;
		std::vector<json> words;
		for (const auto value : mt)
			words.push_back(json::number(u32{value}));
		return json::object({{"sharedLibc140Hex", shared_libc(owner, read)},
			{"flowLcg", json::array({number(pbd::game_address::flow_random[0], read), number(pbd::game_address::flow_random[1], read)})},
			{"mt", json::object({{"index", json::number(first)}, {"words", json::array(std::move(words))},
					   {"stableSample", json::boolean(stable)}, {"globallyCoherent", json::boolean(false)}})},
			{"network", json::object({{"matchSeedLcg", number(pbd::game_address::network_seed, read)},
							{"state", number(pbd::game_address::network_state, read)}, {"count", number(pbd::game_address::network_count, read)}})},
			{"mokujin", json::object({{"stylesHex", bytes(pbd::game_address::generated_styles, 18, read)},
							{"eligibilityHex", bytes(pbd::game_address::character_unlocks, 8, read)}})},
			{"inventoryExhaustive", json::boolean(false)}});
	}
}
