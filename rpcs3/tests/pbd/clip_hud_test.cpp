#include "pbd_test.h"

#include "Emu/PBD/core/display/pbd_clip_hud.h"

using namespace pbd::clips::hud;
using pbd::test::check;
namespace pad = pbd::controllers;

PBD_TEST(PbdClipHud, TheKeyboardShowsThePlayersOwnKeys)
{
	check(settings{}.save_key == "Alt+F10" && settings{}.record_key == "Alt+F9",
		"before the Clips settings arrive, or with no settings file, the keys are NVIDIA Instant Replay's");
	const settings clips{true, true, 30};
	const keys save_keys{false, false, "Alt+F10"}, record_keys{false, false, "Alt+F9"};
	pad::display keyboard;
	keyboard.active = true;
	keyboard.family = "keyboard";
	const auto shown = legend_for(clips, keyboard);
	check(shown.shown && shown.save == save_keys && shown.record == record_keys, "the keyboard shows the player's own keys");
	check(shown.save_button.text.empty() && shown.record_button.text.empty(), "and no pad button while the keyboard is in use");
	check(stop_keys(shown) == record_keys, "the keyboard's Record keys stop a recording");
}

PBD_TEST(PbdClipHud, APadShowsItsClipButtonBesideTheKeys)
{
	const settings clips{true, true, 30};
	const keys save_keys{false, false, "Alt+F10"}, record_keys{false, false, "Alt+F9"};
	pad::display xbox;
	xbox.active = true;
	xbox.family = "xbox";
	xbox.clip_button = "Share";
	auto shown = legend_for(clips, xbox);
	check(shown.save == save_keys && shown.record == record_keys, "the keyboard keys show while a pad is in use");
	check(shown.save_button == keys{true, false, "Share"} && shown.record_button == keys{true, true, "Share"},
		"beside the pad's button: a tap saves, a hold records");
	check(stop_keys(shown) == keys{true, true, "Share"}, "a recording started from the pad says to hold its button to stop");

	xbox.clip_button.clear();
	shown = legend_for(clips, xbox);
	check(shown.save == save_keys && shown.record == record_keys && shown.save_button.text.empty() && shown.record_button.text.empty(),
		"a pad without a clip button shows the keyboard keys alone");
	check(stop_keys(shown) == record_keys, "and its recording stops with them");
	shown = legend_for(clips, pad::display{});
	check(shown.save == save_keys && shown.save_button.text.empty(), "before any controller reports, the keys");
}

PBD_TEST(PbdClipHud, TheLegendFollowsTheClipsSettings)
{
	const settings clips{true, true, 30};
	const keys record_keys{false, false, "Alt+F9"};
	pad::display keyboard;
	keyboard.active = true;
	keyboard.family = "keyboard";
	pad::display xbox;
	xbox.active = true;
	xbox.family = "xbox";
	settings custom = clips;
	custom.save_key = "F8";
	custom.record_key = "Shift+F8";
	check(legend_for(custom, keyboard).save.text == "F8" && legend_for(custom, keyboard).record.text == "Shift+F8", "changed keys show as changed");
	check(legend_for(custom, xbox).record.text == "Shift+F8", "on a pad as well");

	settings quiet = clips;
	quiet.background = false;
	xbox.clip_button = "Capture";
	const auto shown = legend_for(quiet, xbox);
	check(shown.shown && shown.save.text.empty() && shown.save_button.text.empty() && shown.record == record_keys &&
			  shown.record_button == keys{true, true, "Capture"},
		"without Background recording there is nothing to save, but Record still works");

	settings off = clips;
	off.available = false;
	check(!legend_for(off, keyboard).shown && legend_for(off, keyboard) == legend{} && legend_for(off, xbox) == legend{},
		"no clip keys while this PC cannot make clips");
}

PBD_TEST(PbdClipHud, AShortcutIsOneKeycapForEachKey)
{
	const auto parts = key_parts("Ctrl+Shift+F11");
	check(parts.size() == 3 && parts[0] == "Ctrl" && parts[1] == "Shift" && parts[2] == "F11", "a shortcut is one keycap per key");
	check(key_parts("F8").size() == 1 && key_parts("").empty(), "a single key is one keycap");
}

PBD_TEST(PbdClipHud, AToastReadsAsTheClipsSettingsDo)
{
	check(title(toast_kind::clip_saved) == "CLIP SAVED" && title(toast_kind::recording) == "RECORDING" &&
			  title(toast_kind::recording_saved) == "RECORDING SAVED" && title(toast_kind::none).empty(),
		"the toast titles");
	check(length_text(15) == "15 s" && length_text(30) == "30 s" && length_text(60) == "1 min" && length_text(120) == "2 min" &&
			  length_text(300) == "5 min",
		"clip lengths read as the Clips settings name them");
	check(duration_text(102'000) == "1:42" && duration_text(9'999) == "0:09" && duration_text(3'600'000) == "60:00",
		"a recording's length in minutes and seconds");
}

PBD_TEST(PbdClipHud, AToastFadesInHoldsAndFadesOut)
{
	auto at = frame_at(0);
	check(at.shown && at.alpha == 0.f && at.offset == -6.f && at.dot, "a toast starts clear, 6 units up");
	at = frame_at(fade_in_ms);
	check(at.alpha == 1.f && at.offset == 0.f, "and settles in 135 ms");
	check(frame_at(1999).alpha == 1.f && frame_at(1999).shown, "it holds for 2 s");
	at = frame_at(2125);
	check(at.shown && at.alpha > .49f && at.alpha < .51f, "then fades out over 250 ms");
	check(!frame_at(2250).shown && !frame_at(60'000).shown, "and is gone");
	check(frame_at(499).dot && !frame_at(500).dot && frame_at(1000).dot, "the recording dot blinks in two steps a second");
	// Under a watcher's turn in the lobby the toast keeps its timing and sits under the turn's band.
	at = frame_at(0, true);
	check(at.shown && at.alpha == 0.f && at.offset == turn_drop - 6.f, "under a watcher's turn the toast starts 6 units over its lower slot");
	at = frame_at(fade_in_ms, true);
	check(at.alpha == 1.f && at.offset == turn_drop && !frame_at(2250, true).shown, "and settles there, gone after the same 2.25 s");
}

PBD_TEST(PbdClipHud, AToastSaysWhatTheRecorderJustDid)
{
	events seen;
	check(seen.update(false, "", "", 0).kind == toast_kind::none, "a fresh recorder says nothing");
	auto result = seen.update(true, "", "", 1000);
	check(result.kind == toast_kind::recording, "a recording starts");
	check(seen.update(true, "", "", 1100).kind == toast_kind::none, "and runs quietly");
	check(seen.update(true, "", "a.mp4", 5000).kind == toast_kind::clip_saved, "a clip saved while recording is a clip");
	result = seen.update(false, "b.mp4", "b.mp4", 103'000);
	check(result.kind == toast_kind::recording_saved && result.length_ms == 102'000, "the recording saved, with its length");
	check(seen.update(false, "b.mp4", "b.mp4", 104'000).kind == toast_kind::none, "an unchanged status says nothing again");
	check(seen.update(false, "b.mp4", "c.mp4", 105'000).kind == toast_kind::clip_saved, "a new file while idle is a clip");
	seen.update(true, "b.mp4", "c.mp4", 106'000);
	check(seen.update(false, "b.mp4", "c.mp4", 107'000).kind == toast_kind::none, "a stop that saved nothing says nothing");
	seen.update(true, "b.mp4", "c.mp4", 108'000);
	check(seen.update(false, "b.mp4", "d.mp4", 109'000).kind == toast_kind::clip_saved, "a clip saved as a recording fails is a clip");
}

PBD_TEST(PbdClipHud, ANewToastReplacesTheOneShowing)
{
	publish({});
	show(toast_kind::clip_saved, 1000);
	check(current().kind == toast_kind::none && !toast_showing(1000), "no toast while clips cannot record here");
	publish({true, true, 60, "Ctrl+F10", "Ctrl+Shift+F11"});
	show(toast_kind::clip_saved, 2000);
	const auto shown = current();
	check(shown.kind == toast_kind::clip_saved && shown.seconds == 60 && shown.at_ms == 2000, "a saved clip keeps the length it saved with");
	check(toast_showing(2000) && toast_showing(4249) && !toast_showing(4250), "the toast takes the slot for 2.25 s");
	show(toast_kind::recording_saved, 3000, 102'000);
	check(current().kind == toast_kind::recording_saved && current().serial == shown.serial + 1, "a new toast replaces the one showing");
	show(toast_kind::none, 3500);
	check(current().kind == toast_kind::recording_saved, "nothing to say replaces nothing");
	publish({});
}
