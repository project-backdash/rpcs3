#pragma once

// Reads one recorded game from its file, or says why it cannot be played.

#include "Emu/PBD/core/replay/pbd_replay_game_file.h"

#include <filesystem>
#include <string_view>

namespace pbd::replay_game_file
{
	// The file must stay the same while it is read, and match `expected_sha256` when that names a digest. A system error
	// throws.
	pbd::json::result<game> read_file(const std::filesystem::path& source, std::string_view expected_sha256);
} // namespace pbd::replay_game_file
