#include "stdafx.h"
#include "pbd_replay_restore.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/PBD/core/replay/pbd_replay_game_file.h"

#include <algorithm>
#include "Emu/PBD/core/game/pbd_game_addresses.h"

namespace pbd::replay_restore
{
	namespace
	{
		using pbd::replay_game_file::field;
		using pbd::replay_game_file::hex;
		using pbd::replay_game_file::integer;
		using pbd::replay_game_file::kind;
	} // namespace

	bool round_styles_bound(u32 ordinal) noexcept
	{
		try
		{
			for (u32 side = 0; side < 2; ++side)
			{
				const u32 actor = side ? game_address::actor(1) : game_address::actor(0);
				be_t<u16> character{}, style{};
				if (!vm::try_access(actor + pbd::replay_memory::actor_fighter, &character, sizeof(character), false) ||
					!vm::try_access(actor + pbd::replay_memory::actor_style, &style, sizeof(style), false))
					return false;
				if (u16{character} != 0x12)
					continue;
				// The style-copying fighter's style is generated per round, so its resources are bound between rounds
				// before the kind 6 initializer.
				u8 expected = 0;
				if ((ordinal <= 8 && !vm::try_access(game_address::generated_styles + 9 * side + ordinal, &expected, 1, false)) ||
					u16{style} != expected)
					return false;
			}
			return true;
		}
		catch (...)
		{
			return false;
		}
	}

	generators::generators(ppu_thread& owner)
	{
		const u32 tls = static_cast<u32>(owner.gpr[13]);
		std::array<be_t<u32>, 624> again{};
		if (owner.gpr[13] > 0xffffffffu || tls < 0x7000 || tls > 0xffff6000u ||
			word(pbd::supported_game::toc - 0x7028) != game_address::mt_index || word(pbd::supported_game::toc - 0x702c) != game_address::mt_state ||
			!vm::try_access(tls - 0x7000, libc.data(), 4, false) ||
			!vm::try_access(tls + 0x9094, libc.data() + 4, 136, false))
			throw std::runtime_error("round_libc_context");
		flow = {word(game_address::flow_random[0]), word(game_address::flow_random[1])};
		mt_index = word(game_address::mt_index);
		if (mt_index > 624 || !vm::try_access(game_address::mt_state, mt.data(), sizeof(mt), false) ||
			!vm::try_access(game_address::mt_state, again.data(), sizeof(again), false) || mt != again ||
			mt_index != word(game_address::mt_index) ||
			!vm::try_access(game_address::network_seed, network.data(), sizeof(network), false) ||
			!vm::try_access(game_address::generated_styles, styles.data(), sizeof(styles), false) ||
			!vm::try_access(game_address::character_unlocks, eligibility.data(), sizeof(eligibility), false))
			throw std::runtime_error("round_generator_context");
	}

	generators::generators(const pbd::json::json_value& value)
	{
		libc = hex<140>(field(value, "sharedLibc140Hex"));
		const auto& lcg = field(value, "flowLcg");
		const auto& twister = field(value, "mt");
		const auto& words = field(twister, "words");
		if (lcg.kind != kind::array || lcg.items.size() != 2 || words.kind != kind::array || words.items.size() != 624)
			throw std::invalid_argument("generator_extent");
		for (usz i = 0; i < 2; ++i)
			flow[i] = integer(lcg.items[i]);
		for (usz i = 0; i < 624; ++i)
			mt[i] = integer(words.items[i]);
		mt_index = integer(twister, "index", 624);
		const auto& net = field(value, "network");
		network = {integer(net, "matchSeedLcg"), integer(net, "state"), integer(net, "count")};
		const auto& moku = field(value, "mokujin");
		styles = hex<18>(field(moku, "stylesHex"));
		eligibility = hex<8>(field(moku, "eligibilityHex"));
	}

	bool generators::apply(ppu_thread& owner, bool preserve_ambient) const
	{
		const u32 tls = static_cast<u32>(owner.gpr[13]);
		if (owner.gpr[13] > 0xffffffffu || tls < 0x7000 || tls > 0xffff6000u ||
			word(pbd::supported_game::toc - 0x7028) != game_address::mt_index || word(pbd::supported_game::toc - 0x702c) != game_address::mt_state)
			return false;
		// Only each generator's fixed extent is written, never a wider image of guest memory. The style table is never
		// written: the stock producer generates it from the context before it runs.
		std::array<u8, 4> seed{};
		std::array<u8, 136> tail{};
		std::copy_n(libc.begin(), 4, seed.begin());
		std::copy_n(libc.begin() + 4, 136, tail.begin());
		return store(tls - 0x7000, seed) && store(tls + 0x9094, tail) &&
		       store_word(game_address::flow_random[0], flow[0]) && store_word(game_address::flow_random[1], flow[1]) &&
		       (preserve_ambient || (store(game_address::mt_state, mt) && store_word(game_address::mt_index, mt_index))) && store(game_address::network_seed, network) &&
		       store(game_address::character_unlocks, eligibility);
	}

	bool generators::style_readback() const
	{
		std::array<u8, 18> observed{};
		return vm::try_access(game_address::generated_styles, observed.data(), sizeof(observed), false) && observed == styles;
	}
} // namespace pbd::replay_restore
