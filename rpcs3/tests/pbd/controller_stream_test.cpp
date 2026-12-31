#include "pbd_test.h"

#include "Emu/PBD/platform/input/pbd_controller_stream.h"

#include <array>
#include <string>

using namespace pbd::controllers;
using pbd::test::check;
using pbd::test::check_bytes;

PBD_TEST(PbdControllerStream, LauncherPidMustFitWithoutTruncation)
{
	check(stream_launcher_pid("42") == 42);
	for (const auto text : {"-1", "+1", " 1", "4294967297", "42abc", "0", ""})
		check(!stream_launcher_pid(text));
}

PBD_TEST(PbdControllerStream, TheStreamKeepsIdenticalPadsInDeviceOrder)
{
	std::array<std::string, count> prompts{};
	prompts[cross] = "circle";
	raw_state raw{{true, false}, {0.5f, -1.f}, {3}};
	state value{bit(cross) | bit(right), {-0.5f, 0.f, 0.f, 1.f}};
	const pad_report first{"b", "type", "Pad", 3, "playstation", "ps4", "Share", prompts, raw, value};
	const pad_report second{"a", "type", "Pad", 8, "xbox", "", "", {}, {}, {}};
	const pad_list pads{first, second};
	const auto snapshot = controller_snapshot(pads, "a", 4294967297ull);
	check_bytes(snapshot,
		R"({"owner":"a","pads":[{"axes":[-0.5,0,0,1],"buttonType":"ps4","clipButton":"Share","family":"playstation",)"
		R"("id":"b","index":3,"key":"type","logical":[true,false,false,false,false,false,false,false,false,)"
		R"(false,false,false,false,false,false,false,false,true],"name":"Pad",)"
		R"("promptBindings":["circle","","","","","","","","","","","","","","","","",""],)"
		R"("raw":[[true,false],[0.5,-1],[3]]},{"axes":[0,0,0,0],"family":"xbox","id":"a","index":8,"key":"type",)"
		R"("logical":[false,false,false,false,false,false,false,false,false,)"
		R"(false,false,false,false,false,false,false,false,false],"name":"Pad",)"
		R"("promptBindings":["","","","","","","","","","","","","","","","","",""],"raw":[[],[],[]]}],)"
		R"("sequence":4294967297,"version":1})");
	check_bytes(controller_snapshot({}, "keyboard", 0),
		R"({"owner":"keyboard","pads":[],"sequence":0,"version":1})");
	const pad_report scripted{"test:a", "test:a", "Test pad a", -1, "playstation", "", "", {}, {}, {bit(cross)}};
	check_bytes(controller_snapshot({scripted}, "test:a", 9),
		R"({"owner":"test:a","pads":[{"axes":[0,0,0,0],"family":"playstation","id":"test:a","index":-1,)"
		R"("key":"test:a","logical":[true,false,false,false,false,false,false,false,false,)"
		R"(false,false,false,false,false,false,false,false,false],"name":"Test pad a"}],"sequence":9,"version":1})");
}

PBD_TEST(PbdControllerStream, PlayerPromptsFollowTheDeviceAndOnlyTheOwnerShowsTheClipButton)
{
	std::array<std::string, count> prompts{};
	prompts[cross] = "circle";
	const pad_report first{"a", "type", "Pad", 1, "playstation", "ps4", "Share", prompts, {}, {}};
	const pad_report second{"b", "type", "Pad", 2, "xbox", "", "", {}, {}, {}};
	pad_list pads{first, second};
	const auto owner = pad_display(pads, "a", true, prompt_target::owner);
	const auto seat = pad_display(pads, "a", true, prompt_target::seat);
	check(owner.active && owner.device == "a" && owner.family == "playstation" && owner.button_type == "ps4");
	check(owner.bindings == prompts && owner.clip_button == "Share");
	check(seat.active && seat.device == owner.device && seat.button_type == owner.button_type);
	check(seat.bindings == prompts && seat.clip_button.empty());

	pads.erase(pads.begin());
	const auto absent = pad_display(pads, "a", false, prompt_target::owner);
	const auto remaining = pad_display(pads, "b", true, prompt_target::seat);
	check(!absent.active && absent.button_type.empty() && absent.bindings[cross].empty() && absent.clip_button.empty());
	check(remaining.active && remaining.family == "xbox" && remaining.bindings[cross].empty());
	const auto keyboard = pad_display(pads, "keyboard", true, prompt_target::owner);
	check(keyboard.active && keyboard.family == "keyboard" && keyboard.clip_button.empty());
}

PBD_TEST(PbdControllerStream, SkippedPollsReuseTheLineUntilFocusOrTheNextSample)
{
	stream_sample stream;
	unsigned builds = 0;
	const auto build = [&]
	{
		return std::to_string(++builds);
	};
	check(stream.due(16'000, true, false, false));
	for (unsigned elapsed : {0, 4000, 8000, 12000})
	{
		check(!stream.due(elapsed, true, false, false));
		check(stream.snapshot(build) == "1");
	}
	check(stream.due(16'000, true, false, false) && stream.snapshot(build) == "2");
	check(stream.due(1, true, true, false) && stream.snapshot(build) == "3");
	check(stream.due(2000, false, false, false));
}
