#include "stdafx.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "pbd_replay_restore.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/PBD/core/replay/pbd_replay_game_file.h"

#include <algorithm>

namespace pbd::replay_restore
{
	namespace
	{
		using pbd::replay_game_file::field;
		using pbd::replay_game_file::hex;
		using pbd::replay_game_file::integer;
		using pbd::replay_game_file::kind;

		// Whether the thread's local storage has room for the C library's generator and the twister is where the game keeps it.
		bool generators_in_place(const ppu_thread& owner)
		{
			const u64 tls = owner.gpr[13];
			return tls >= supported_game::random_tls::seed_before_r13 && tls <= 0xffff6000u &&
			       required_word(game_address::mt_index_toc_slot) == game_address::mt_index &&
			       required_word(game_address::mt_state_toc_slot) == game_address::mt_state;
		}
	} // namespace

	generators::generators(ppu_thread& owner)
	{
		const u32 tls = static_cast<u32>(owner.gpr[13]);
		std::array<be_t<u32>, game_address::mt_words> again{};
		if (!generators_in_place(owner) ||
			!pbd::guest_memory::access(tls - supported_game::random_tls::seed_before_r13, libc.data(), 4, false) ||
			!pbd::guest_memory::access(tls + supported_game::random_tls::flag_after_r13, libc.data() + 4, supported_game::random_tls::state_bytes, false))
			throw std::runtime_error("round_libc_context");
		flow = {required_word(game_address::flow_random[0]), required_word(game_address::flow_random[1])};
		mt_index = required_word(game_address::mt_index);
		if (mt_index > game_address::mt_words || !pbd::guest_memory::access(game_address::mt_state, mt.data(), sizeof(mt), false) ||
			!pbd::guest_memory::access(game_address::mt_state, again.data(), sizeof(again), false) || mt != again ||
			mt_index != required_word(game_address::mt_index) ||
			!pbd::guest_memory::access(game_address::network_seed, network.data(), sizeof(network), false) ||
			!pbd::guest_memory::access(game_address::generated_styles, styles.data(), sizeof(styles), false) ||
			!pbd::guest_memory::access(game_address::character_unlocks, eligibility.data(), sizeof(eligibility), false))
			throw std::runtime_error("round_generator_context");
	}

	generators::generators(const pbd::json::json_value& value)
	{
		libc = hex<140>(field(value, "sharedLibc140Hex"));
		const auto& lcg = field(value, "flowLcg");
		const auto& twister = field(value, "mt");
		const auto& words = field(twister, "words");
		if (lcg.kind != kind::array || lcg.items.size() != 2 || words.kind != kind::array || words.items.size() != game_address::mt_words)
			throw std::invalid_argument("generator_extent");
		for (usz i = 0; i < 2; ++i)
			flow[i] = integer(lcg.items[i]);
		for (usz i = 0; i < game_address::mt_words; ++i)
			mt[i] = integer(words.items[i]);
		mt_index = integer(twister, "index", game_address::mt_words);
		const auto& net = field(value, "network");
		network = {integer(net, "matchSeedLcg"), integer(net, "state"), integer(net, "count")};
		const auto& moku = field(value, "mokujin");
		styles = hex<18>(field(moku, "stylesHex"));
		eligibility = hex<8>(field(moku, "eligibilityHex"));
	}

	bool generators::apply(ppu_thread& owner, bool preserve_ambient) const
	{
		const u32 tls = static_cast<u32>(owner.gpr[13]);
		if (!generators_in_place(owner))
			return false;
		// Only each generator's fixed extent is written, never a wider image of guest memory. The style table is never
		// written: the stock producer generates it from the context before it runs.
		std::array<u8, 4> seed{};
		std::array<u8, supported_game::random_tls::state_bytes> tail{};
		std::copy_n(libc.begin(), 4, seed.begin());
		std::copy_n(libc.begin() + 4, tail.size(), tail.begin());
		const bool simulation_stored = store(tls - supported_game::random_tls::seed_before_r13, seed) &&
		                               store(tls + supported_game::random_tls::flag_after_r13, tail) &&
		                               store_word(game_address::flow_random[0], flow[0]) && store_word(game_address::flow_random[1], flow[1]);
		const bool twister_stored = simulation_stored &&
		                            (preserve_ambient || (store(game_address::mt_state, mt) && store_word(game_address::mt_index, mt_index)));
		return twister_stored && store(game_address::network_seed, network) && store(game_address::character_unlocks, eligibility);
	}

	bool generators::style_readback() const
	{
		std::array<u8, 18> observed{};
		return pbd::guest_memory::access(game_address::generated_styles, observed.data(), sizeof(observed), false) && observed == styles;
	}
} // namespace pbd::replay_restore
