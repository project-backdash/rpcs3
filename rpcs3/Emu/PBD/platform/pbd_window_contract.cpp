#include "Emu/PBD/platform/pbd_window_contract.h"

#include "Emu/PBD/core/util/pbd_env_parse.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

namespace pbd::game_host
{
	std::optional<window_contract> parse_window_contract(std::string_view text, std::uint32_t own_pid)
	{
		const auto parsed = json::json_parser(text).parse();
		if (!parsed.value || !json::is(parsed.value->find("schema"), "pbd-game-host-1"))
			return std::nullopt;
		const auto word = [&](std::string_view name, std::string_view otherwise)
		{
			const auto* field = parsed.value->find(name);
			if (!field)
				return otherwise;
			return field->kind == json::json_kind::string ? std::string_view(field->text) : std::string_view{};
		};
		const auto flag = [&](std::string_view name)
		{
			bool value = false;
			return json::boolean(parsed.value->find(name), value) && value;
		};

		window_contract out;
		if (!json::number32(parsed.value->find("pid"), 1, UINT32_MAX, out.launcher_pid) || out.launcher_pid == own_pid ||
			!json::number32(parsed.value->find("token"), 1, INT32_MAX, out.token))
			return std::nullopt;
		const auto display = word("displayMode", "windowed");
		if (display == "fullscreen")
			out.display = display_mode::fullscreen;
		else if (display == "borderless")
			out.display = display_mode::borderless;
		else if (display != "windowed")
			return std::nullopt;
		const auto presentation = word("presentation", "hosted");
		if (presentation != "hosted" && presentation != "standalone")
			return std::nullopt;
		out.hosted = presentation == "hosted";
		env::parse_unsigned(word("hwnd", ""), out.launcher_window, UINT64_MAX, 10);
		out.surface = word("surface", "child");
		out.external_overlay = flag("externalOverlay");
		out.painted_return = flag("paintedReturn");
		out.screen_check = word("screenCheck", "");
		out.control_socket = word("controlSocket", "");
		return out;
	}
} // namespace pbd::game_host
