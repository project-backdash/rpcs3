#include "stdafx.h"
#include "pbd_hidden_selection.h"
#include "Emu/PBD/core/match/pbd_character_rule.h"
#include "Emu/PBD/emulator/match/pbd_character_rule_native.h"
#include "Emu/PBD/core/game/pbd_executable_profile.h"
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
#include <initializer_list>
#include <utility>

namespace pbd::hidden_selection
{
	namespace
	{
		constexpr auto pinned_loader_sha1 = []
		{
			constexpr auto hash = executables::retail.ppu_hash;
			static_assert(hash.starts_with("PPU-"));
			std::array<std::uint8_t, 20> digest{};
			if (!json::hex_detail::parse_lower_hex(hash.substr(4), digest))
				code_digest::malformed_digest_text();
			return digest;
		}();
		bool bytes(u32 address, void* out, std::size_t size)
		{
			return pbd::guest_memory::access(address, out, size, false);
		}
		using pbd::bytes::be16;
		using pbd::bytes::be32;
		std::string table_hash(std::span<const std::uint8_t> value)
		{
			return pbd::json::lower_hex(pbd::code_digest::of(value));
		}
	} // namespace

	bool retail_reader::pinned()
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
	std::optional<tables> retail_reader::read_tables(std::string* refusal)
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
	std::optional<observation> retail_reader::operator()(u32 role) const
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

	bool pinned_binary()
	{
		return retail_reader::pinned();
	}
	std::optional<tables> read_native_tables(std::string* refusal)
	{
		return retail_reader::read_tables(refusal);
	}
	std::optional<observation> read_native_observation(u32 role)
	{
		return retail_reader{}(role);
	}
} // namespace pbd::hidden_selection
