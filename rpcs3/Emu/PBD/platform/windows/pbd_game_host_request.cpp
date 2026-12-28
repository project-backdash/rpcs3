#include "Emu/PBD/platform/windows/pbd_game_host_request.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/platform/pbd_window_contract.h"
#include "Emu/PBD/platform/windows/pbd_game_host_platform.h"

#include <stdexcept>

namespace pbd::game_host
{
	namespace
	{
		window_mode requested_mode(const window_contract& contract)
		{
			if (!contract.hosted)
				return window_mode::in_launcher;
			if (contract.external_overlay)
				return window_mode::separate;
			return contract.surface == "popup" ? window_mode::over_launcher : window_mode::in_launcher;
		}
	} // namespace

	launcher_request read_launcher_request()
	{
		const char* text = pbd::session_mode::game_host_text();
		if (!text || !*text)
			return {};
		const auto contract = parse_window_contract(text, GetCurrentProcessId());
		if (!contract || !contract->launcher_window)
			throw std::runtime_error(contract_refused);
		launcher_request out;
		out.parent = reinterpret_cast<HWND>(contract->launcher_window);
		out.launcher_pid = contract->launcher_pid;
		out.token = contract->token;
		out.hosted = contract->hosted;
		out.painted_return = contract->painted_return;
		// Windowed mode draws in a window the launcher owns: a child window there can be composed under the launcher's
		// page on PCs whose rendering GPU drives the screen. A Steam launch keeps its own unowned window. A surface this
		// build does not know, from a newer launcher, draws as a child window, as before the field existed.
		if (contract->surface != "child" && contract->surface != "popup")
			game_host_log.warning("The launcher asked for an unknown game surface '%s'; the game draws in the launcher window.",
				contract->surface.substr(0, 32));
		out.mode = requested_mode(*contract);
#ifdef PBD_DIAGNOSTIC_BUILD
		// screenCheck "hidden" makes every on-screen check find the picture missing, so a diagnostic build can test the
		// move into the game window on any PC.
		out.force_hidden = contract->screen_check == "hidden";
#endif
		DWORD actual = 0, parent_session = 0, game_session = 0;
		GetWindowThreadProcessId(out.parent, &actual);
		if (actual != out.launcher_pid || GetAncestor(out.parent, GA_ROOT) != out.parent ||
			!ProcessIdToSessionId(actual, &parent_session) ||
			!ProcessIdToSessionId(GetCurrentProcessId(), &game_session) || parent_session != game_session)
			throw std::runtime_error(
				"The PROJECT BACKDASH launcher window is no longer available. Restart the launcher.");
		return out;
	}
} // namespace pbd::game_host
