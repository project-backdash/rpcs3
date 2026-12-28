#include "stdafx.h"
#include "pbd_hidden_selection.h"
#include "Emu/PBD/emulator/match/pbd_character_rule_native.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/Cell/PPUAnalyser.h"
#include "Emu/Cell/lv2/sys_sync.h"
#include "Emu/IdManager.h"
#include "Emu/System.h"
#include "Emu/Memory/vm.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/session/pbd_supported_title.h"
#include "Emu/PBD/core/util/pbd_bytes.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include <algorithm>
#include <utility>

#include <initializer_list>
#include <utility>

namespace pbd::hidden_selection
{
	namespace
	{
		constexpr std::array<std::uint8_t, 20> pinned_loader_sha1{
			0x3b, 0x68, 0xa1, 0xec, 0xc7, 0x53, 0x1d, 0x1a, 0xe1, 0x70, 0xfb, 0x00, 0xe2, 0xdb, 0x03, 0xd1, 0x7b, 0xff, 0xcd, 0x44};
		bool bytes(u32 address, void* out, std::size_t size)
		{
			return vm::try_access(address, out, size, false);
		}
		using pbd::bytes::be16;
		using pbd::bytes::be32;
		std::string table_hash(std::span<const std::uint8_t> value)
		{
			return pbd::json::lower_hex(pbd::code_digest::of(value));
		}
	} // namespace

	bool cursor_available(const tables& value, u32 cursor)
	{
		return pbd::character_rule::cursor_available(value.ban_jinpachi ? pbd::character_rule::rule::ban_jinpachi :
																		  pbd::character_rule::rule::stock,
			value, cursor);
	}

	std::optional<u32> directional_neighbor(const tables& value, u32 source, std::size_t direction)
	{
		if (!value.verified || !supported_availability(value.availability) || source >= value.grid.size() || direction >= directions.size())
			return {};
		auto cursor = source;
		// Like the stock select, follow the same directional neighbor until the fighter there is available.
		for (std::size_t skipped = 0; skipped < value.grid.size(); ++skipped)
		{
			cursor = value.grid[cursor].neighbor[direction];
			if (cursor >= value.grid.size())
				return {};
			if (cursor_available(value, cursor))
				return cursor;
		}
		return {};
	}

	std::optional<plan> resolve(const tables& value, u32 wanted)
	{
		if (!value.verified || wanted >= value.characters.size() || !supported_availability(value.availability))
			return {};
		const auto base = value.characters[wanted].character;
		if (value.ban_jinpachi && base == pbd::character_rule::jinpachi)
			return {};
		if (base >= value.costumes.size() || !(value.availability & (std::uint64_t{1} << base)))
			return {};
		const auto& rows = value.costumes[base].rows;
		if (rows.empty() || rows.size() > 5)
			return {};
		const auto count = rows.size();
		const auto offset = count <= 2 ? 0u : count == 3 && base == 7 ? 5u :
		                                  count == 3                  ? 10u :
		                                  count == 4                  ? 15u :
		                                                                20u;
		u16 button = 0;
		for (std::size_t i = 0; i < confirms.size(); ++i)
			if (value.buttons[offset + i] < count && rows[value.buttons[offset + i]] == wanted)
			{
				button = confirms[i];
				break;
			}
		if (!button)
			return {};
		std::optional<u32> cursor;
		for (u32 i = 0; i < value.grid.size(); ++i)
		{
			for (const auto next : value.grid[i].neighbor)
				if (next >= value.grid.size())
					return {};
			if (value.grid[i].character == base)
			{
				if (cursor)
					return {};
				cursor = i;
			}
		}
		if (!cursor || *cursor == pbd::character_rule::random_cursor)
			return {};
		return plan{*cursor, base, wanted, button};
	}

	std::optional<u16> move_toward(const tables& value, u32 source, u32 wanted)
	{
		if (!value.verified || !supported_availability(value.availability) || source >= value.grid.size() || !cursor_available(value, wanted))
			return {};
		if (source == wanted)
			return u16{0};
		std::array<int, 36> first{};
		first.fill(-1);
		first[source] = 4;
		std::array<u32, 36> queue{};
		std::size_t head = 0, tail = 1;
		queue[0] = source;
		while (head < tail)
		{
			const auto cursor = queue[head++];
			for (int direction = 0; direction < 4; ++direction)
			{
				const auto next = directional_neighbor(value, cursor, static_cast<std::size_t>(direction));
				if (!next)
					return {};
				if (first[*next] >= 0)
					continue;
				first[*next] = cursor == source ? direction : first[cursor];
				queue[tail++] = *next;
				if (*next == wanted)
					return directions[static_cast<std::size_t>(first[*next])];
			}
		}
		return {};
	}

	u16 driver::choose_character(const observation& now, bool press, const tables* live)
	{
		if (now.cursor >= mapping.grid.size())
			return reject("selection_cursor_unverified");
		if (now.cursor != local.cursor)
		{
			const auto direction = move_toward(mapping, now.cursor, local.cursor);
			if (!direction)
				return reject("selection_cursor_unreachable");
			return press ? *direction : 0;
		}
		// Resolve the live metadata again at confirmation; cached row arithmetic cannot bless a costume.
		const auto current = live ? resolve(*live, local.row) : std::optional<plan>{};
		if (!current || current->cursor != local.cursor || current->confirm != local.confirm || now.base_character != local.character)
			return reject("selection_costume_unverified");
		return press ? local.confirm : 0;
	}

	u16 driver::choose_stage(const observation& now, bool press)
	{
		if (now.stage_owner != wanted.local_role || now.stage_mode > 2 || now.new_stages.size() > 21 || now.old_stages.size() > 21)
			return reject("selection_stage_unverified");
		const auto find = [&](const std::vector<u32>& list)
		{
			return std::find(list.begin(), list.end(), wanted.stage);
		};
		const auto fresh = find(now.new_stages), old = find(now.old_stages);
		if (fresh == now.new_stages.end() && old == now.old_stages.end())
			return reject("selection_stage_unavailable");
		const auto mode = fresh != now.new_stages.end() ? 0u : 2u;
		if (now.stage_mode != mode)
			return press ? pad_bits::up : 0;
		const auto& list = mode ? now.old_stages : now.new_stages;
		if (now.stage_cursor >= list.size())
			return reject("selection_stage_cursor_unverified");
		if (list[now.stage_cursor] == wanted.stage)
			return press ? pad_bits::cross : 0;
		return press ? pad_bits::right : 0;
	}

	u16 driver::choose(u32 source, const observation& now, u16 physical, const tables* live)
	{
		if (complete_)
			return physical;
		if (source < origin || source - origin > wanted.limit)
			return reject("selection_timeout");
		if (!now.verified || now.mode != supported_game::versus_mode || now.grid_mode != game_address::fighter_grid ||
			now.subscene != supported_game::scene::nothing_pending)
			return reject("selection_state_unverified");
		if (now.scene == supported_game::scene::round_play)
		{
			if (!now.applied_verified || (wanted.repick != 0u && now.applied_left != wanted.left_row) ||
				(wanted.repick != 1u && now.applied_right != wanted.right_row) ||
				now.applied_stage != wanted.stage || now.applied_rounds != wanted.rounds)
				return reject("selection_applied_mismatch");
			complete_ = true;
			return 0; // Release starts with a neutral sample; held confirmation cannot become a combat input.
		}
		// Scenes the VS continuation passes without selector input stay neutral under the same checks and timeout;
		// completion still needs the agreed battle readback.
		if (now.scene <= supported_game::scene::resource_load ||
			(now.scene >= supported_game::scene::select_exit && now.scene <= supported_game::scene::last_before_battle) ||
			now.scene == supported_game::scene::round_load)
			return 0;
		if (now.scene != supported_game::scene::character_select || now.pad_role != wanted.local_role)
			return reject("selection_state_unsupported");
		const bool press = (source - origin) % pbd::select_timer::cadence_samples < pbd::select_timer::press_samples;
		// A repick chooser's own word reaches its select except in the stage state; its L1 never does, as that
		// would load this PC's save into its side.
		if (wanted.repick == wanted.local_role && now.state != pbd::select_timer::state_stage)
			return static_cast<u16>(physical & ~pbd::select_timer::save_load);
		if (now.state == pbd::select_timer::state_character)
			return choose_character(now, press, live);
		if (now.state == pbd::select_timer::state_handicap)
		{
			if (now.handicap != pbd::select_timer::even_handicap || now.committed_row != local.row)
				return reject("selection_handicap_unsupported");
			return press ? pad_bits::cross : 0;
		}
		if (now.state == pbd::select_timer::state_stage)
			return choose_stage(now, press);
		return pbd::select_timer::waiting_state(now.state) ? 0 : reject("selection_state_unsupported");
	}

	bool driver::begin(request value, tables native, u32 first_source)
	{
		if (begun || value.local_role > 1 || value.rounds != 3 || value.stage > supported_game::max_stage_id || (value.repick && *value.repick > 1) ||
			!value.limit)
		{
			reject("selection_request_unsupported");
			return false;
		}
		const auto left = resolve(native, value.left_row), right = resolve(native, value.right_row);
		if ((value.repick != 0u && !left) || (value.repick != 1u && !right))
		{
			reject("selection_row_unavailable");
			return false;
		}
		wanted = value;
		mapping = std::move(native);
		origin = first_source;
		begun = true;
		if (value.repick != value.local_role)
			local = value.local_role ? *right : *left;
		return true;
	}

	u16 driver::sample(u32 source, const observation& now, u16 physical, const tables* live)
	{
		if (!begun || error_)
			return 0;
		if (sampled && source == last_source)
			return last_pad;
		if (sampled && source < last_source)
			return reject("selection_source_rewound");
		sampled = true;
		last_source = source;
		last_pad = choose(source, now, physical, live);
		return last_pad;
	}

	bool pinned_binary()
	{
		const auto* main = g_fxo->try_get<main_ppu_module<lv2_obj>>();
		if (!pbd::supported_title::running() || !main || !main->applied_patches.empty() ||
			!std::equal(pinned_loader_sha1.begin(), pinned_loader_sha1.end(), main->sha1))
			return false;
		for (const auto& [slot, address] : std::initializer_list<std::pair<u32, u32>>{
				 {game_address::select_player_toc_slot, game_address::select_record(0)},
				 {game_address::select_grid_toc_slot, game_address::select_grid},
				 {game_address::character_metadata_toc_slot, game_address::character_metadata},
				 {game_address::select_grid_buttons_toc_slot, game_address::select_grid_buttons},
				 {game_address::select_grid_record_toc_slot, game_address::select_grid_record},
				 {game_address::select_mode_toc_slot, pbd::supported_game::game_mode_address},
				 {game_address::character_unlocks_toc_slot, game_address::character_unlocks}})
			if (guest_memory::read<u32>(slot) != address)
				return false;
		// The loader digest binds all LOAD data to the pinned ELF. The live words, by digest, additionally reject a patched
		// handler.
		constexpr code_digest::site<30> guards{{0x5a694, 0x5a69c, 0x5b3e8, 0xaf670, 0xaf67c, 0xaf680, 0xaf684, 0xaf68c,
												0xaf514, 0xaf51c, 0xaf520, 0xaf524, 0xaf528, character_rule::availability_check,
												0x59004, 0x59008, 0x5900c, 0xb00c4, 0xb0380, 0xb03dc, 0xb0990, 0xb099c, 0xb09ac, 0xb09b8,
												stage_choice_handler, 0xb1400, 0xb1424, 0xb1694, 0xb16a0, 0xb1968},
			code_digest::parse("9ea32673ec8e360cfc9587eeb2d49a24cb3cc619143abd0ae46b71428be4aff9")};
		return pbd::guest_code::matches(guards);
	}
	std::optional<tables> read_native_tables(std::string* refusal)
	{
		if (refusal)
			refusal->clear();
		const auto reject = [&](std::string reason) -> std::optional<tables>
		{
			if (refusal)
				*refusal = std::move(reason);
			return {};
		};
		const auto describe = [](const std::optional<u32>& value)
		{
			return value ? std::to_string(*value) : std::string("unreadable");
		};
		std::array<std::uint8_t, 36 * 6> grid{};
		std::array<std::uint8_t, supported_game::character_row_count * 0x24> rows{};
		std::array<std::uint8_t, 25> buttons{};
		std::array<std::uint8_t, 8> availability{};
		const auto at = [](const char* what, u32 address)
		{
			return fmt::format("%s@0x%x", what, address);
		};
		// The words of the grid record that hold the layout's address and the cell count.
		constexpr u32 layout_word = game_address::select_grid_record + 8, count_word = game_address::select_grid_record + 0xc;
		const auto grid_pointer = guest_memory::read<u32>(layout_word);
		const auto grid_count = guest_memory::read<u32>(count_word);
		const auto grid_mode = guest_memory::read<u32>(game_address::select_grid_mode);
		if (grid_pointer != game_address::select_grid_layout)
			return reject(at("grid_pointer", layout_word) + "=" + describe(grid_pointer));
		if (grid_count != 36u)
			return reject(at("grid_count", count_word) + "=" + describe(grid_count));
		if (grid_mode != game_address::fighter_grid)
			return reject(at("grid_mode", game_address::select_grid_mode) + "=" + describe(grid_mode));
		if (!bytes(game_address::select_grid_layout, grid.data(), grid.size()))
			return reject(at("grid_unreadable", game_address::select_grid_layout));
		if (!bytes(game_address::character_rows, rows.data(), rows.size()))
			return reject(at("rows_unreadable", game_address::character_rows));
		if (!bytes(game_address::select_grid_buttons, buttons.data(), buttons.size()))
			return reject(at("buttons_unreadable", game_address::select_grid_buttons));
		if (!bytes(game_address::character_unlocks, availability.data(), availability.size()))
			return reject(at("availability_unreadable", game_address::character_unlocks));
		const auto grid_sha = table_hash(grid), rows_sha = table_hash(rows);
		if (grid_sha != "c6ba0c030b8ae53525a0765c09fb74ac8fcbff8755ee3a7fd785f2e159395a80")
			return reject("grid_sha256=" + grid_sha);
		if (rows_sha != "6f72c11a06d8aa28efd552326d8db9b07fe957100cb39f2825dd222445c1a180")
			return reject("rows_sha256=" + rows_sha);
		const auto buttons_sha = table_hash(buttons);
		if (buttons_sha != "d6552a0986996dd3725e49523544a4149a9c436a773da0bbdef7e4ec1e384ed6")
			return reject("buttons_sha256=" + buttons_sha);
		tables value;
		value.buttons = buttons;
		value.availability = pbd::bytes::be64(availability.data());
		if (!supported_availability(value.availability))
			return reject(at("availability", game_address::character_unlocks) + "=" + std::to_string(value.availability));
		for (std::size_t i = 0; i < value.grid.size(); ++i)
		{
			value.grid[i].character = be16(grid.data() + i * 6);
			std::copy_n(grid.begin() + static_cast<std::ptrdiff_t>(i * 6 + 2), 4, value.grid[i].neighbor.begin());
		}
		for (std::size_t i = 0; i < value.characters.size(); ++i)
			value.characters[i] = {be16(rows.data() + i * 0x24), be16(rows.data() + i * 0x24 + 2)};
		for (u32 character = 0; character < value.costumes.size(); ++character)
		{
			std::array<std::uint8_t, 12> metadata{};
			if (!bytes(game_address::character_metadata + 12 * character, metadata.data(), metadata.size()))
				return reject("costume_metadata_unreadable:character=" + std::to_string(character));
			const auto pointer = be32(metadata.data());
			const auto count = be16(metadata.data() + 6);
			const bool available = (value.availability & (std::uint64_t{1} << character)) != 0;
			if ((!count && available) || count > 5 || pointer < pbd::supported_game::data_block.begin ||
				pointer > pbd::supported_game::data_block.begin + 0xffffff || pointer % 4)
				return reject("costume_metadata_invalid:character=" + std::to_string(character) + ",pointer=" + std::to_string(pointer) +
							  ",count=" + std::to_string(count));
			auto& costumes = value.costumes[character].rows;
			for (u32 i = 0; i < count; ++i)
			{
				const auto row_id = guest_memory::read<u32>(pointer + 4 * i);
				if (!row_id || *row_id >= value.characters.size() || value.characters[*row_id].character != character)
					return reject("costume_row_invalid:character=" + std::to_string(character) + ",variant=" + std::to_string(i) + ",row=" + describe(row_id));
				costumes.push_back(*row_id);
			}
		}
		value.ban_jinpachi = pbd::character_rule::banned(static_cast<u64>(Emu.GetEmulationIdentifier()));
		value.verified = true;
		return value;
	}
	std::optional<observation> read_native_observation(u32 role)
	{
		if (role > 1)
			return {};
		const auto scene = guest_memory::read<u32>(pbd::supported_game::scene_address);
		const auto subscene = guest_memory::read<u32>(pbd::supported_game::subscene_address);
		const auto mode = guest_memory::read<u32>(pbd::supported_game::game_mode_address);
		const auto grid_mode = guest_memory::read<u32>(game_address::select_grid_mode);
		if (!scene || !subscene || !mode || !grid_mode)
			return {};
		observation value;
		value.scene = *scene;
		value.subscene = *subscene;
		value.mode = *mode;
		value.grid_mode = *grid_mode;
		if (value.scene == pbd::supported_game::scene::character_select)
		{
			std::array<std::uint8_t, 0x78> player{};
			if (!bytes(game_address::select_record(role), player.data(), player.size()))
				return {};
			value.state = player[0x20];
			value.pad_role = player[0x23];
			value.cursor = be32(player.data());
			value.base_character = be32(player.data() + 8);
			value.committed_row = be32(player.data() + 0x48);
			value.handicap = be32(player.data() + 0x68);
			if (value.state == 13)
			{
				std::array<std::uint8_t, 0x1c0> work{};
				if (!bytes(game_address::select_grid, work.data(), work.size()))
					return {};
				value.stage_mode = be32(work.data() + 0x104);
				value.stage_cursor = be32(work.data() + 0xfc);
				value.stage_owner = be32(work.data() + 0xf0);
				const auto fresh_count = be32(work.data() + 0x110), old_count = be32(work.data() + 0x114);
				if (fresh_count > 21 || old_count > 21)
					return {};
				for (u32 i = 0; i < fresh_count; ++i)
					value.new_stages.push_back(be32(work.data() + 0x118 + 4 * i));
				for (u32 i = 0; i < old_count; ++i)
					value.old_stages.push_back(be32(work.data() + 0x16c + 4 * i));
				for (const auto stage : value.new_stages)
					if (stage > supported_game::max_stage_id)
						return {};
				for (const auto stage : value.old_stages)
					if (stage > supported_game::max_stage_id)
						return {};
			}
		}
		if (value.scene == pbd::supported_game::scene::round_play)
		{
			const auto left = guest_memory::read<u32>(game_address::selected_rows[0]);
			const auto right = guest_memory::read<u32>(game_address::selected_rows[1]);
			const auto stage = guest_memory::read<u32>(pbd::supported_game::stage_address);
			const auto rounds = guest_memory::read<u32>(game_address::rounds_to_win);
			const auto p1 = guest_memory::read<u32>(game_address::actor_pointers[0]);
			const auto p2 = guest_memory::read<u32>(game_address::actor_pointers[1]);
			const auto time = guest_memory::read<u32>(game_address::round_time_index);
			if (!left || !right || !stage || !rounds || p1 != game_address::actor(0) || p2 != game_address::actor(1) || !time || *time > 4)
				return {};
			value.applied_left = *left;
			value.applied_right = *right;
			value.applied_stage = *stage;
			value.applied_rounds = *rounds;
			value.applied_verified = true;
		}
		value.verified = true;
		return value;
	}
} // namespace pbd::hidden_selection
