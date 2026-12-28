#pragma once
#include "Emu/PBD/core/customs/pbd_custom_wire.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"

#include <filesystem>

namespace pbd::custom_files
{
	using namespace custom_wire;
	// A reader sees either the previous whole result or the new whole result, including on Windows.
	bool commit_result(const std::filesystem::path& file, std::string_view text);
	struct label
	{
		u32 row = 0, slot = 0;
		std::string name;
		std::vector<u8> picture;
		bool operator==(const label&) const = default;
	};
	struct practice
	{
		std::vector<u8> table;
		std::vector<label> labels;
	};
	std::vector<u8> picture(const std::filesystem::path& path);
	practice read_practice(const std::filesystem::path& path);
	inline constexpr std::array<std::string_view, supported_game::character_count> character_ids{
		"paul_phoenix", "marshall_law", "lei_wulong", "king", "yoshimitsu", "nina_williams", "hwoarang",
		"ling_xiaoyu", "christie_monteiro", "jin_kazama", "julia_chang", "kuma", "bryan_fury", "heihachi_mishima",
		"kazuya_mishima", "lee_chaolan", "steve_fox", "craig_marduk", "mokujin", "jack_5", "roger_jr",
		"anna_williams", "wang_jinrei", "ganryu", "asuka_kazama", "bruce_irvin", "baek_doo_san", "devil_jin",
		"raven", "feng_wei", "armor_king", "lili", "sergei_dragunov", "eddy_gordo", "jinpachi_mishima"};
	std::vector<drawn> read_picture_looks(const std::filesystem::path& path);
	// Online tables establish the worn look; only this PC's matching slot may supply its local picture.
	template <typename Cards>
	void read_card_pictures(const std::filesystem::path& index, Cards& cards)
	{
		if (!index.is_absolute() || index.filename() != "picture-looks.json")
			return;
		const auto looks = read_picture_looks(index);
		const auto root = index.parent_path() / "photos";
		for (auto& card : cards)
		{
			card.picture.clear();
			const auto* row = custom_look::catalogue_row(card.look.row);
			if (!row)
				continue;
			const u32 slot = card.slot ? *card.slot + 1 : 0;
			if (slot && std::find(looks.begin(), looks.end(), drawn{slot, pack(card.look)}) == looks.end())
				continue;
			const auto number = slot ? slot : card.look.row;
			const auto name = slot ? std::string(character_ids[row->fighter]) : std::string("costume");
			card.picture = picture(root / (name + "-" + (number < 10 ? "0" : "") + std::to_string(number) + ".jpg"));
		}
	}
	struct customize
	{
		std::string id, character;
		u32 slot = 0;
		look start;
	};
	std::optional<customize> parse_customize(std::string_view text);
	std::string result(const customize& request, std::string state, u32 slot = 0,
		const std::optional<look>& value = {});
} // namespace pbd::custom_files
