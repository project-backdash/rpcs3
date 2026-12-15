#include "Emu/PBD/core/display/pbd_game_overlay.h"
#include "Emu/PBD/emulator/session/pbd_diagnostic_output.h"
#include <format>
#include <cstdlib>
#include <winsock2.h>
#include <windows.h>

// The boundary normally supplies the filename formatter, error log and live panel.
namespace fmt
{
	std::string format(std::string pattern, u64 generation, u64 serial)
	{
		for (auto pos = pattern.find("%u"); pos != std::string::npos; pos = pattern.find("%u"))
			pattern.replace(pos, 2, "{}");
		return std::vformat(pattern, std::make_format_args(generation, serial));
	}
} // namespace fmt
struct
{
	void error(std::string_view, std::string_view) {}
} pbd_session_log;

static std::string_view fault;
static BOOL write_choice(HANDLE file, LPCVOID source, DWORD count, LPDWORD written, LPOVERLAPPED overlapped)
{
	if (fault != "interrupt" && fault != "short")
		return WriteFile(file, source, count, written, overlapped);
	if (!WriteFile(file, source, count / 2, written, overlapped))
		std::exit(3);
	if (fault == "interrupt")
		std::_Exit(23);
	return TRUE; // A successful system call can still return a short count.
}

static BOOL close_choice(HANDLE file)
{
	const BOOL closed = CloseHandle(file);
	return fault == "close" ? FALSE : closed;
}

struct controls
{
	struct
	{
		struct
		{
			std::filesystem::path dir;
			pbd::game_overlay::snapshot panel;
			u64 event_serial = 0;
		} game_overlay;
	} data;
#define WriteFile write_choice
#define CloseHandle close_choice
#include "menu_emit.inc"
#undef CloseHandle
#undef WriteFile
};

int wmain(int argc, wchar_t** argv)
{
	if (argc != 3)
		return 2;
	controls menu;
	const std::filesystem::path directory(argv[1]);
	menu.data.game_overlay.dir = directory;
	menu.data.game_overlay.panel.generation = 1795220527990074;
	menu.data.game_overlay.panel.selected = 1;
	const auto allowance = pbd::diagnostics::run_budget(directory);
	const auto group = pbd::diagnostics::category("other.log");
	const auto ceiling = allowance->ceiling(group);
	if (!allowance->grow("prior.log", group, ceiling) || allowance->grow("another.log", group, 1))
		return 4;
	const std::wstring_view mode(argv[2]);
	if (mode == L"interrupt")
		fault = "interrupt";
	else if (mode == L"short")
		fault = "short";
	else if (mode == L"close")
		fault = "close";
	return menu.emit("confirm") ? 0 : 1;
}
