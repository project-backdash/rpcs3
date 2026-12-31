// The texts that another player, a friend, a chat author or the lobby service can influence. The first byte picks the reader.
#include "require.h"
#include "text_readers.h"
#include "Emu/PBD/core/customs/pbd_custom_files.h"
#include "Emu/PBD/core/customs/pbd_custom_wire.h"
#include "Emu/PBD/core/display/pbd_game_overlay.h"
#include "Emu/PBD/core/match/pbd_corner_chat.h"
#include "Emu/PBD/core/match/pbd_match_bind.h"
#include "Emu/PBD/core/match/pbd_paired_game_start.h"
#include "Emu/PBD/core/match/pbd_player_plates.h"
#include "Emu/PBD/core/match/pbd_rank_stakes.h"
#include "Emu/PBD/core/match/pbd_rematch_json.h"
#include "Emu/PBD/core/match/pbd_search_badge.h"
#include "Emu/PBD/core/match/pbd_set_commands.h"
#include "Emu/PBD/core/match/pbd_spectator_ui.h"
#include "Emu/PBD/core/peer/pbd_peer_recovery.h"
#include "Emu/PBD/core/replay/pbd_replay_notices.h"
#include "Emu/PBD/core/replay/pbd_replay_set.h"
#include "Emu/PBD/core/session/pbd_match_return.h"
#include "Emu/PBD/core/util/pbd_base64.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"
#include "rpcs3/tests/pbd/custom_catalogue_fixture.h"
#include "rpcs3/tests/pbd/set_channel_fixture.h"

#include <array>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

using pbd::fuzz::reader;
using pbd::fuzz::require;

namespace
{
	constexpr unsigned more_than_every_fighter = 40;

	void read_watch_screen(const pbd::json::json_value& root)
	{
		const auto screen = pbd::spectator_ui::parse(root, 0);
		if (!screen.value)
			return;
		require(screen.value->unread <= pbd::spectator_ui::max_unread);
		if (const auto& chat = screen.value->chat)
			require(chat->tabs.size() <= 4 && chat->lines.size() <= 8 && (chat->tab == 0 || chat->tab < chat->tabs.size()));
	}

	void read_chat(const pbd::json::json_value& root)
	{
		bool left_out = false;
		const auto added = pbd::corner_chat::read_additions(&root, left_out);
		if (!added)
			return;
		require(added->size() <= pbd::corner_chat::max_batch);
		pbd::corner_chat::state chat;
		chat.apply(1, true, *added, 5);
		(void)chat.load(6);
	}

	void read_costumes(const std::string& text)
	{
		if (const auto table = pbd::custom_wire::read_table(text))
		{
			require(table->size() <= pbd::custom_wire::maximum_bytes);
			for (unsigned fighter = 0; fighter < more_than_every_fighter; ++fighter)
				for (const auto& look : pbd::custom_wire::choices(*table, fighter))
					require(!look || pbd::custom_look::catalogue_row(look->row)->fighter == fighter);
			for (unsigned slot = 0; slot <= pbd::custom_wire::slot_count + 1; ++slot)
				for (unsigned row = 0; row <= pbd::supported_game::max_character_row + 1; ++row)
					if (const auto worn = pbd::custom_wire::resolve(slot, *table, row))
						require(worn->slot == slot && worn->value[0] == row && pbd::custom_wire::pack(*pbd::custom_wire::unpack(worn->value)) == worn->value);
		}
	}

	// A start that names what its fighters wore, against the looks each player sent.
	void read_capsule_looks(const pbd::json::json_value& capsule)
	{
		static const std::array<std::vector<std::uint8_t>, 2> tables{pbd::test::custom_table(), pbd::test::custom_table(pbd::test::second_fixture_row, 1)};
		const auto worn = pbd::custom_wire::resolve(3, tables[0], pbd::test::first_fixture_row);
		const bool tables_agree = pbd::custom_wire::capsule_matches_tables(capsule, tables);
		(void)pbd::custom_wire::capsule_matches(capsule, {pbd::test::first_fixture_row, pbd::test::second_fixture_row}, {worn, std::nullopt});
		if (const auto* players = capsule.find("players"); tables_agree)
			require(players && players->items.size() == 2);
	}

	void read_rank_values(const pbd::json::json_value& root)
	{
		const auto game = pbd::rank_stakes::read_values(&root);
		if (!game)
			return;
		// The writer gives these to the game's own words, so what is read must be what is written again.
		const auto again = pbd::rank_stakes::values_json(*game);
		const auto same = pbd::rank_stakes::read_values(&again);
		require(same && same->stake == game->stake && same->promote == game->promote);
		(void)pbd::rank_stakes::stake_writes(*game);
		for (const unsigned winner : {0u, 1u, 2u})
			(void)pbd::rank_stakes::promotion_writes(*game, winner, {3, 4});
	}

	void read_set_channel(const std::string& text)
	{
		static const auto fixed = set_fixture::fixed_session(), selected = set_fixture::selected_session();
		(void)pbd::set_channel::parse_manifest(text, set_fixture::supported);
		(void)pbd::set_channel::parse_command(text, fixed, 1, 1);
		(void)pbd::set_channel::parse_command(text, selected, 1, 1);
	}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
	static const pbd::test::custom_catalogue_scope catalogue;
	if (!size)
		return 0;
	const std::string text(reinterpret_cast<const char*>(data + 1), size - 1);
	const auto read_json = [&]
	{
		return pbd::json::json_parser(text).parse();
	};
	switch (static_cast<reader>(data[0] % static_cast<unsigned>(reader::count)))
	{
	case reader::json:
		if (const auto root = read_json(); root.value)
		{
			const auto written = pbd::json::serialize(*root.value);
			const auto again = pbd::json::json_parser(written).parse();
			require(again.value && pbd::json::serialize(*again.value) == written);
		}
		break;
	case reader::watch_screen:
		if (const auto root = read_json(); root.value)
			read_watch_screen(*root.value);
		break;
	case reader::chat:
		if (const auto root = read_json(); root.value)
			read_chat(*root.value);
		break;
	case reader::rematch:
		if (const auto root = read_json(); root.value)
		{
			(void)pbd::rematch::read_load(&*root.value);
			(void)pbd::rematch::read_state(&*root.value);
		}
		break;
	case reader::costumes: read_costumes(text); break;
	case reader::drawn_costume:
		if (const auto root = read_json(); root.value)
			for (unsigned fighter = 0; fighter < more_than_every_fighter; ++fighter)
				(void)pbd::custom_wire::read_drawn(&*root.value, fighter);
		break;
	case reader::player_plates: (void)pbd::player_plates::parse(text); break;
	case reader::base64:
		if (const auto bytes = pbd::base64::decode(text, pbd::base64::alphabet::url))
			require(pbd::base64::encode(*bytes, pbd::base64::alphabet::url) == text);
		break;
	case reader::menu_panel: (void)pbd::game_overlay::parse(text); break;
	case reader::paired_start: (void)pbd::paired_start::parse_start(text); break;
	case reader::match_bind:
		(void)pbd::match_bind::parse(text, {1, std::string(64, 'a'), std::string(64, 'b'), std::string(64, 'c')});
		break;
	case reader::set_channel: read_set_channel(text); break;
	case reader::network_path: (void)pbd::peer_recovery::parse(text, 1); break;
	case reader::search_badge: (void)pbd::search_badge::parse(text); break;
	case reader::replay_set: (void)pbd::replay_set::parse(text); break;
	case reader::match_return: (void)pbd::match_return::parse(text, "1", std::string(64, 'a'), "/checkpoint"); break;
	case reader::customize: (void)pbd::custom_files::parse_customize(text); break;
	case reader::capsule_looks:
		if (const auto root = read_json(); root.value)
			read_capsule_looks(*root.value);
		break;
	case reader::placements:
		if (const auto root = read_json(); const auto placed = pbd::replay_notices::read(root.value ? &*root.value : nullptr))
			for (const auto& side : *placed)
				require(!side || (side->total && side->done <= side->total));
		break;
	case reader::rank_values:
		if (const auto root = read_json(); root.value)
			read_rank_values(*root.value);
		break;
	case reader::rank_table:
		if (const auto root = read_json(); const auto table = pbd::set_channel::read_rank_table(root.value ? &*root.value : nullptr))
			require(table->size() <= pbd::supported_game::max_character_row + 1);
		break;
	case reader::stakes_word:
		// The word of a message that names what each player can win or lose in rank.
		if (text.size() >= 4)
		{
			std::uint32_t word = 0;
			std::memcpy(&word, text.data(), sizeof(word));
			if (const auto stakes = pbd::rank_stakes::read_stakes_word(word))
				for (const unsigned won : {0u, 1u, 2u})
				{
					const auto game = pbd::rank_stakes::plan(*stakes, {won, 2}, 3);
					require(game.promote[0] <= static_cast<int>(pbd::game_profile::top_rank) && game.promote[1] <= static_cast<int>(pbd::game_profile::top_rank));
				}
		}
		break;
	case reader::count: break;
	}
	return 0;
}
