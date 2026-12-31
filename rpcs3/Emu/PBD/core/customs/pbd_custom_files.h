#pragma once
#include "Emu/PBD/core/customs/pbd_custom_wire.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"

#include <filesystem>
#include <memory>

namespace pbd::custom_files
{
	using namespace custom_wire;
	// A reader sees either the previous whole result or the new whole result, including on Windows.
	bool commit_result(const std::filesystem::path& file, std::string_view text);
	struct label
	{
		u32 row = 0, slot = 0;
		std::string name;
		std::shared_ptr<const std::filesystem::path> picture_path;
	};
	struct practice
	{
		std::vector<u8> table;
		std::vector<label> labels;
	};
	std::vector<u8> picture(const std::filesystem::path& path);
	practice read_practice(const std::filesystem::path& path);
	// A fighter as the launcher files it and as the costume cards show it, by the game's own number.
	struct fighter
	{
		std::string_view id, name;
	};
	inline constexpr std::array<fighter, supported_game::character_count> fighters{{{"paul_phoenix", "Paul Phoenix"}, {"marshall_law", "Marshall Law"}, {"lei_wulong", "Lei Wulong"},
		{"king", "King"}, {"yoshimitsu", "Yoshimitsu"}, {"nina_williams", "Nina Williams"},
		{"hwoarang", "Hwoarang"}, {"ling_xiaoyu", "Ling Xiaoyu"}, {"christie_monteiro", "Christie Monteiro"},
		{"jin_kazama", "Jin Kazama"}, {"julia_chang", "Julia Chang"}, {"kuma", "Kuma"},
		{"bryan_fury", "Bryan Fury"}, {"heihachi_mishima", "Heihachi Mishima"}, {"kazuya_mishima", "Kazuya Mishima"},
		{"lee_chaolan", "Lee Chaolan"}, {"steve_fox", "Steve Fox"}, {"craig_marduk", "Craig Marduk"},
		{"mokujin", "Mokujin"}, {"jack_5", "JACK-5"}, {"roger_jr", "Roger Jr."},
		{"anna_williams", "Anna Williams"}, {"wang_jinrei", "Wang Jinrei"}, {"ganryu", "Ganryu"},
		{"asuka_kazama", "Asuka Kazama"}, {"bruce_irvin", "Bruce Irvin"}, {"baek_doo_san", "Baek Doo San"},
		{"devil_jin", "Devil Jin"}, {"raven", "Raven"}, {"feng_wei", "Feng Wei"},
		{"armor_king", "Armor King"}, {"lili", "Lili"}, {"sergei_dragunov", "Sergei Dragunov"},
		{"eddy_gordo", "Eddy Gordo"}, {"jinpachi_mishima", "Jinpachi Mishima"}}};
	// Panda is a costume of Kuma in the game and a fighter of its own in the launcher and on the cards.
	inline constexpr fighter panda{"panda", "Panda"};
	// Empty for a row the catalogue does not have.
	inline fighter fighter_of(u32 row)
	{
		const auto* entry = custom_look::catalogue_row(row);
		if (!entry || entry->fighter >= fighters.size())
			return {};
		return row == panda_row ? panda : fighters[entry->fighter];
	}
	std::vector<drawn> read_picture_looks(const std::filesystem::path& path);
	// Online tables establish the worn look; only this PC's matching slot may supply its local picture.
	template <typename Cards>
	void read_card_pictures(const std::filesystem::path& index, Cards& cards)
	{
		const bool indexed = index.is_absolute() && index.filename() == "picture-looks.json";
		const auto looks = indexed ? read_picture_looks(index) : std::vector<drawn>{};
		const auto root = index.parent_path() / "photos";
		for (auto& card : cards)
		{
			card.picture.reset();
			std::vector<u8> bytes;
			if (indexed)
			{
				if (!custom_look::catalogue_row(card.look.row))
					continue;
				const u32 slot = card.slot ? *card.slot + 1 : 0;
				if (slot && std::find(looks.begin(), looks.end(), drawn{slot, pack(card.look)}) == looks.end())
					continue;
				const auto number = slot ? slot : card.look.row;
				const auto name = slot ? std::string(fighter_of(card.look.row).id) : std::string("costume");
				bytes = picture(root / (name + "-" + (number < 10 ? "0" : "") + std::to_string(number) + ".jpg"));
			}
			else if (card.picture_path)
				bytes = picture(*card.picture_path);
			if (!bytes.empty())
				card.picture = std::make_shared<const std::vector<u8>>(std::move(bytes));
		}
	}
	struct customize
	{
		std::string id, character;
		u32 slot = 0;
		look start;
		bool owns(u32 row) const;
	};
	std::optional<customize> parse_customize(std::string_view text);
	std::string result(const customize& request, std::string state, u32 slot = 0,
		const std::optional<look>& value = {});
} // namespace pbd::custom_files
