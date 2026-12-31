#pragma once

#include "Emu/PBD/core/input/pbd_controller_display.h"

#include "Emu/PBD/core/util/pbd_env_parse.h"
#include <functional>
#include <optional>
#include <vector>

namespace pbd::controllers
{
	constexpr std::uint32_t stream_launcher_pid(std::string_view text)
	{
		std::uint32_t pid = 0;
		return env::parse_u32_decimal(text, pid) ? pid : 0;
	}

	// The launcher can ask for the same report several times between background polls.
	class stream_sample
	{
		std::optional<std::string> line;

	public:
		bool due(std::uint64_t elapsed_us, bool standalone, bool focused, bool was_focused)
		{
			if (focused == was_focused && elapsed_us < (focused || !standalone ? 2000u : 16000u))
				return false;
			line.reset();
			return true;
		}

		const std::string& snapshot(auto build)
		{
			if (!line)
				line = build();
			return *line;
		}
	};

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
