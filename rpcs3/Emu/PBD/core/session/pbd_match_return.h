#pragma once
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

#include "Emu/PBD/core/util/pbd_json_reader.h"

#include <map>
#include <string>
#include <string_view>

// The launcher's match-return.json: what a held game takes on when it goes back to waiting for its next match.
namespace pbd::match_return
{
	struct request
	{
		std::string checkpoint, config, channel;
		std::map<std::string, std::string> environment;
	};
	json::result<request> parse(std::string_view text, std::string_view generation,
		std::string_view checkpoint_sha, std::string_view checkpoint_path);

	// The first switch the process keeps from its first start (configuration::fixed_names) that the return gives another
	// value; empty when the held game can take every one of them.
	std::string_view fixed_switch_changed(const request& wanted, const configuration::environment& running);
} // namespace pbd::match_return
