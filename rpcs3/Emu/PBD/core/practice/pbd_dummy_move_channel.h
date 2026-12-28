#pragma once

#include "Emu/PBD/core/practice/pbd_dummy_move.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace pbd::practice::dummy_move
{
	struct picker_row
	{
		u32 id = 0;
		std::string name, command;
		bool selectable = false;
		u32 variants = 0;
	};
	struct picker_catalog
	{
		std::string generation;
		u32 character = 0, row = 0;
		std::vector<picker_row> moves;
	};
	struct configure_request
	{
		std::string id, generation;
		u32 character = 0;
		settings reactions;
	};
	json::result<configure_request> parse_configure(std::string_view text);
	// Whether the fighter on screen can do every chosen move.
	bool available(const settings& configured, const picker_catalog& catalog);
	struct channel
	{
		settings reactions;
		std::filesystem::path root;
		std::string generation, seen, ack, error;
		bool apply(const configure_request& request, const picker_catalog& catalog);
		bool poll(const picker_catalog& catalog);
		std::string status(const picker_catalog& catalog, u32 player_row = 0xffffffffu) const;
	};
} // namespace pbd::practice::dummy_move
