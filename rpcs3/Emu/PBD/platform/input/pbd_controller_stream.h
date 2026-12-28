#pragma once

#include "Emu/PBD/core/input/pbd_controller_display.h"

#include <functional>
#include <vector>

namespace pbd::controllers
{
	struct pad_report
	{
		std::string id, key, name;
		int index = 0;
		std::string family, button_type, clip_name;
		std::array<std::string, count> prompts{};
		raw_state raw;
		state value;
	};

	// Reports belong to the devices. Each poll drops the references before removing disconnected devices.
	using pad_list = std::vector<std::reference_wrapper<const pad_report>>;

	enum class prompt_target
	{
		owner,
		seat
	};

	// The device that the prompts name for the player `target`, from the pad with this id.
	display pad_display(const pad_list& pads, const std::string& id, bool present, prompt_target target);

	// The line of JSON that the launcher reads for these pads.
	std::string controller_snapshot(const pad_list& pads, const std::string& owner, std::uint64_t sequence);
} // namespace pbd::controllers
