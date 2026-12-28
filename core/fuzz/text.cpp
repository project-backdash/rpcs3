// The texts that another player, a friend, a chat author or the lobby service can influence. The first byte picks the reader.
#include "require.h"
#include "text_readers.h"
#include "Emu/PBD/core/customs/pbd_custom_wire.h"
#include "Emu/PBD/core/display/pbd_game_overlay.h"
#include "Emu/PBD/core/match/pbd_corner_chat.h"
#include "Emu/PBD/core/match/pbd_match_bind.h"
#include "Emu/PBD/core/match/pbd_paired_game_start.h"
#include "Emu/PBD/core/match/pbd_player_plates.h"
#include "Emu/PBD/core/match/pbd_rematch_json.h"
#include "Emu/PBD/core/match/pbd_set_commands.h"
#include "Emu/PBD/core/match/pbd_spectator_ui.h"
#include "Emu/PBD/core/peer/pbd_peer_recovery.h"
#include "Emu/PBD/core/util/pbd_base64.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"
#include "rpcs3/tests/pbd/set_channel_fixture.h"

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
			for (unsigned fighter = 0; fighter < more_than_every_fighter; ++fighter)
				(void)pbd::custom_wire::choices(*table, fighter);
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
	if (!size)
		return 0;
	const std::string text(reinterpret_cast<const char*>(data + 1), size - 1);
	const auto root = pbd::json::json_parser(text).parse();
	switch (static_cast<reader>(data[0] % static_cast<unsigned>(reader::count)))
	{
	case reader::json:
		if (root.value)
		{
			const auto written = pbd::json::serialize(*root.value);
			const auto again = pbd::json::json_parser(written).parse();
			require(again.value && pbd::json::serialize(*again.value) == written);
		}
		break;
	case reader::watch_screen:
		if (root.value)
			read_watch_screen(*root.value);
		break;
	case reader::chat:
		if (root.value)
			read_chat(*root.value);
		break;
	case reader::rematch:
		if (root.value)
		{
			(void)pbd::rematch::read_load(&*root.value);
			(void)pbd::rematch::read_state(&*root.value);
		}
		break;
	case reader::costumes: read_costumes(text); break;
	case reader::drawn_costume:
		if (root.value)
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
	case reader::count: break;
	}
	return 0;
}
