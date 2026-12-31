#include "Emu/PBD/core/match/pbd_player_plates.h"

#include "Emu/PBD/core/match/pbd_player_name.h"
#include "Emu/PBD/core/match/pbd_set_records.h"
#include "Emu/PBD/core/util/pbd_fnv1a.h"

namespace pbd::player_plates
{
	std::optional<document> parse(std::string_view text)
	try
	{
		using namespace set_channel;
		auto parsed = json_parser(text, max_json_nodes, max_file_bytes, max_file_bytes).parse();
		if (!parsed.value || !is(parsed.value->find("schema"), "pbd-player-plates-1"))
			return {};
		document out;
		for (std::size_t side = 0; side < 2; ++side)
		{
			const auto key = side == 0 ? "left" : "right";
			const auto* value = parsed.value->find(key);
			if (!value)
				continue;
			if (value->kind != json_kind::object)
			{
				out.ignored.push_back(key);
				continue;
			}
			auto& player = out.players[side];
			if (const auto* name = value->find("name"))
			{
				if (pbd::player_name::allowed(name))
					player.name = name->text;
				else
					out.ignored.push_back(std::string(key) + ".name");
			}
			if (const auto* ranks = value->find("ranks"))
			{
				player.ranks = read_rank_table(ranks);
				if (!player.ranks)
					out.ignored.push_back(std::string(key) + ".ranks");
			}
		}
		return out;
	}
	catch (...)
	{
		return {};
	}

	plan selected(const document& profiles, const std::array<std::uint32_t, 2>& rows)
	{
		return {{profiles.players[0].name, profiles.players[1].name},
			{set_channel::shown_rank(profiles.players[0], rows[0]), set_channel::shown_rank(profiles.players[1], rows[1])}};
	}

	std::array<std::string, 2> replay_names(const plan& value)
	{
		return {std::string(value.names[0].empty() ? "Player 1" : value.names[0]), std::string(value.names[1].empty() ? "Player 2" : value.names[1])};
	}

	std::uint32_t word(const plan& value)
	{
		fnv1a32 digest;
		for (std::size_t side = 0; side < 2; ++side)
		{
			digest.add_byte(static_cast<std::uint8_t>(value.names[side].size()));
			for (const auto byte : value.names[side])
				digest.add_byte(static_cast<std::uint8_t>(byte));
			digest.add_byte(game_profile::rank_byte(value.ranks[side]));
		}
		return digest.value();
	}

	plan agreed(const plan& value, bool same)
	{
		return same ? value : plan{};
	}
} // namespace pbd::player_plates
