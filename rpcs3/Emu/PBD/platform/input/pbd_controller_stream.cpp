#include "stdafx.h"
#include "Emu/PBD/platform/input/pbd_controller_stream.h"
#include "Input/pbd_controller_backend.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>

namespace pbd::controllers
{
	namespace
	{
		QJsonObject pad_json(const pad_report& report)
		{
			QJsonArray logical, sticks;
			for (unsigned i = 0; i < count; ++i)
				logical.append((report.value.buttons & bit(i)) != 0);
			for (const float v : report.value.sticks)
				sticks.append(v);
			QJsonObject pad{{"id", QString::fromStdString(report.id)}, {"key", QString::fromStdString(report.key)},
				{"name", QString::fromStdString(report.name)}, {"index", report.index},
				{"family", QString::fromStdString(report.family)}, {"logical", logical}, {"axes", sticks}};
			// Scripted pads have no physical buttons or bindings.
			if (report.index == -1)
				return pad;
			QJsonArray buttons, axes, hats, labels;
			for (const bool b : report.raw.buttons)
				buttons.append(b);
			for (const float a : report.raw.axes)
				axes.append(a);
			for (const unsigned h : report.raw.hats)
				hats.append(static_cast<int>(h));
			for (const auto& prompt : report.prompts)
				labels.append(QString::fromStdString(prompt));
			pad.insert("raw", QJsonArray{buttons, axes, hats});
			pad.insert("promptBindings", labels);
			if (!report.button_type.empty())
				pad.insert("buttonType", QString::fromStdString(report.button_type));
			if (!report.clip_name.empty())
				pad.insert("clipButton", QString::fromStdString(report.clip_name));
			return pad;
		}
	} // namespace

	display pad_display(const pad_list& pads, const std::string& id, bool present, prompt_target target)
	{
		auto shown = device_display(id, present);
		for (const pad_report& pad : pads)
		{
			if (pad.id != id)
				continue;
			shown.family = pad.family;
			shown.button_type = pad.button_type;
			if (target == prompt_target::owner)
				shown.clip_button = pad.clip_name;
			shown.bindings = pad.prompts;
		}
		return shown;
	}

	std::string controller_snapshot(const pad_list& pads, const std::string& owner, std::uint64_t sequence)
	{
		QJsonArray devices;
		for (const pad_report& pad : pads)
			devices.append(pad_json(pad));
		const QJsonObject sample{{"version", 1}, {"pads", devices}, {"owner", QString::fromStdString(owner)},
			{"sequence", static_cast<qint64>(sequence)}};
		return QJsonDocument(sample).toJson(QJsonDocument::Compact).toStdString();
	}
} // namespace pbd::controllers

#if defined(HAVE_SDL3) && (defined(_WIN32) || defined(__linux__))
#include "Emu/PBD/platform/pbd_process_watch.h"
#include <QString>
#include <SDL3/SDL.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
#ifdef _WIN32
#include <shellapi.h>
#endif

namespace
{
	// The settings file as UTF-8. On Windows it is read from the UTF-16 command line: argv holds it in the system code
	// page, which loses the letters of a non-English user folder.
	std::string settings_path(const char* argument)
	{
#ifdef _WIN32
		int count = 0;
		wchar_t** words = CommandLineToArgvW(GetCommandLineW(), &count);
		if (!words)
			return argument;
		const std::string path = count == 4 ? QString::fromWCharArray(words[2]).toStdString() : std::string(argument);
		LocalFree(words);
		return path;
#else
		return argument;
#endif
	}

	// The pads are read less often while another window has the focus. On Linux the focus is not known here, so they are
	// always read at the full rate; the launcher applies its own focus rules to the stream.
	bool focused([[maybe_unused]] unsigned launcher)
	{
#ifdef _WIN32
		DWORD foreground = 0;
		GetWindowThreadProcessId(GetForegroundWindow(), &foreground);
		return foreground == launcher;
#else
		return true;
#endif
	}

	// Lets SDL work. True when it was told to quit, as it is by a termination signal on Linux.
	bool pump_until_quit()
	{
		SDL_Event event{};
		bool quit = false;
		while (SDL_PollEvent(&event))
			quit |= event.type == SDL_EVENT_QUIT;
		return quit;
	}
} // namespace

// <program> --pbd-controller-stream <settings file> <launcher's process id>: prints a line of JSON for each change of the
// pads (pbd_controller_stream.h) until the launcher ends or nobody reads it. Exit 2: wrong use; 3: no controllers here.
int pbd::controllers::run_controller_stream(int argc, char** argv)
{
	if (argc != 4)
		return 2;
	char* end = nullptr;
	const unsigned launcher = static_cast<unsigned>(std::strtoul(argv[3], &end, 10));
	if (!launcher || !end || *end)
		return 2;
	process_watch parent;
	if (!parent.open(launcher))
		return 2;
	backend input(settings_path(argv[2]), true);
	if (!input.available())
		return 3;
	std::string previous;
	while (!parent.ended() && !pump_until_quit())
	{
		input.poll(focused(launcher), true);
		const auto sample = input.snapshot();
		if (sample != previous)
		{
			if (std::printf("%s\n", sample.c_str()) < 0 || std::fflush(stdout) != 0)
				break;
			previous = sample;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(4));
	}
	return 0;
}
#else
int pbd::controllers::run_controller_stream(int, char**)
{
	return 3;
}
#endif
