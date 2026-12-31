#include "pbd_test.h"

#include "Emu/PBD/core/match/pbd_spectator_ui.h"
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using pbd::test::check;

namespace
{
	using namespace pbd::spectator_ui;
	namespace pad = pbd::pad_bits;
	pbd::json::json_value json(const std::string& text)
	{
		auto parsed = pbd::json::json_parser(text).parse();
		check(parsed.value);
		return *parsed.value;
	}
	pbd::json::result<state> parse_text(const std::string& fields, u64 previous = 0)
	{
		return parse(json("{\"type\":\"watch_ui\"," + fields + "}"), previous);
	}
	const std::string base = "\"revision\":1,\"bar\":true,\"firstTo\":2,\"unread\":0";
	const std::string chat = ",\"chat\":{\"tabs\":[\"All\",\"Lobby\",\"Direct\"],\"tab\":1,\"to\":\"To: Lobby\","
							 "\"lines\":[{\"author\":\"Rook\",\"text\":\"gg\"},{\"text\":\"Koi beat LowParry 2-1.\",\"system\":true}]}";
} // namespace

PBD_TEST(PbdSpectatorUi, AStateNeedsItsFourFieldsAndAGrowingRevision)
{
	// The minimal screen: the four required fields, nothing open.
	const auto plain = parse_text(base);
	check(plain.value && plain.value->revision == 1 && plain.value->bar && plain.value->first_to == 2 && plain.value->unread == 0);
	check(!plain.value->new_line && !plain.value->chat);
	// null means absent.
	check(parse_text(base + ",\"preview\":null,\"chat\":null").value);
	// Every required field, and a revision that only grows.
	check(!parse_text("\"bar\":true,\"firstTo\":2,\"unread\":0").value);
	check(!parse_text("\"revision\":1,\"firstTo\":2,\"unread\":0").value);
	check(!parse_text("\"revision\":1,\"bar\":1,\"firstTo\":2,\"unread\":0").value);
	check(!parse_text(base, 1).value && parse_text("\"revision\":2,\"bar\":false,\"firstTo\":0,\"unread\":99", 1).value);
	check(!parse_text("\"revision\":2,\"bar\":false,\"firstTo\":11,\"unread\":0", 1).value);
	check(!parse_text("\"revision\":2,\"bar\":false,\"firstTo\":2,\"unread\":100", 1).value);
	check(parse_text(base).error.empty() && parse_text(base, 5).error == "watch_ui_invalid");
}

PBD_TEST(PbdSpectatorUi, WhatThePanelsCannotShowIsLeftOut)
{
	// The preview and the chat panel, with their bounds.
	const auto shown = parse_text(
		"\"revision\":1,\"bar\":true,\"firstTo\":2,\"unread\":3,\"preview\":{\"id\":\"msg-7\",\"author\":\"Velvet\",\"text\":\"Rook is one hit away\"}" + chat);
	check(shown.value);
	const auto& ui = *shown.value;
	check(ui.new_line && ui.new_line->id == "msg-7" && ui.new_line->author == "Velvet" && ui.new_line->text == "Rook is one hit away");
	check(ui.chat && ui.chat->tabs.size() == 3 && ui.chat->tab == 1 && ui.chat->to == "To: Lobby" && ui.chat->lines.size() == 2);
	check(ui.chat->lines[0].author == "Rook" && !ui.chat->lines[0].system && ui.chat->lines[1].system && ui.chat->lines[1].author.empty());
	// A preview needs an identifier and a text. One with control characters or over-long text is left out, and the rest of
	// the control still applies.
	for (const std::string& wrong : {std::string("{\"author\":\"V\",\"text\":\"hi\"}"), std::string("{\"id\":\"a b\",\"text\":\"hi\"}"),
			 std::string("{\"id\":\"m\",\"text\":\"\"}"), std::string("{\"id\":\"m\",\"text\":\"a\\u0007b\"}"),
			 std::string("{\"id\":\"m\",\"author\":\"a\\nb\",\"text\":\"hi\"}"),
			 "{\"id\":\"m\",\"text\":\"" + std::string(line_bytes + 1, 'x') + "\"}"})
	{
		const auto without = parse_text(base + ",\"preview\":" + wrong);
		check(without.value && !without.value->new_line && without.value->left_out && without.value->first_to == 2, wrong);
	}
	const auto longest = parse_text(base + ",\"preview\":{\"id\":\"m\",\"text\":\"" + std::string(line_bytes, 'x') + "\"}");
	check(longest.value && longest.value->new_line && !longest.value->left_out);
	const auto empty = parse_text(base + ",\"chat\":{}");
	check(empty.value && empty.value->chat && !empty.value->left_out);
	// A line that cannot be shown is left out; the panel keeps the others.
	const auto mixed = parse_text(base + ",\"chat\":{\"lines\":[{\"author\":\"x\"},{\"text\":\"a\\u0007b\"},{\"text\":\"kept\"},7]}");
	check(mixed.value && mixed.value->left_out && mixed.value->chat && mixed.value->chat->lines.size() == 1 && mixed.value->chat->lines[0].text == "kept");
	// So is anything else of the panel, which stays open. More tabs or lines than it holds count as wrong too.
	std::string nine;
	for (std::size_t i = 0; i <= max_lines; ++i)
		nine += std::string(i ? "," : "") + "{\"text\":\"l\"}";
	for (const auto& [fields, what] : std::vector<std::pair<std::string, std::string_view>>{
			 {"\"tabs\":[\"All\"],\"tab\":1", "chat tab"}, {"\"tabs\":[\"All\",\"a\\nb\"]", "chat tab"},
			 {"\"tabs\":[\"1\",\"2\",\"3\",\"4\",\"5\"]", "chat tab"}, {"\"to\":\"a\\u0007b\"", "chat recipient"},
			 {"\"to\":\"" + std::string(to_bytes + 1, 'x') + "\"", "chat recipient"}, {"\"lines\":[" + nine + "]", "chat log"}})
	{
		const auto without = parse_text(base + ",\"chat\":{" + fields + "}");
		check(without.value && without.value->left_out == what && without.value->chat, fields);
		check(without.value->chat->tab == 0 && without.value->chat->to.empty() && without.value->chat->lines.empty(), fields);
	}
	const auto no_panel = parse_text(base + ",\"chat\":[]");
	check(no_panel.value && !no_panel.value->chat && no_panel.value->left_out == std::string_view("chat panel"));
	// A field the game does not read cannot end the spectate either.
	check(parse_text(base + ",\"cards\":7,\"profiles\":[]").value);
}

PBD_TEST(PbdSpectatorUi, TheScreenShowsFromTheFightPhaseOn)
{
	// Fight phase marks the first boundary that can show the watcher's screen.
	check(fight_on_screen(16, 5) && fight_on_screen(17, 5));
	for (const u32 pending : {0u, 1u, 2u, 3u, 4u, 6u, 9u, 12u, 37u})
		check(!fight_on_screen(16, pending) && !fight_on_screen(17, pending));
	check(!fight_on_screen(8, 5) && !fight_on_screen(3, 5) && !fight_on_screen(12, 5));
}

PBD_TEST(PbdSpectatorUi, TheScoreStripIsASwitchAndNeedsASetLength)
{
	// The tournament score strip's switch: optional, null is off, and anything but a boolean refuses the whole control.
	const auto plain = parse_text(base);
	check(plain.value && !plain.value->score_strip);
	const auto none = parse_text(base + ",\"scoreStrip\":null");
	check(none.value && !none.value->score_strip);
	const auto on = parse_text(base + ",\"scoreStrip\":true");
	check(on.value && on.value->score_strip);
	const auto off = parse_text(base + ",\"scoreStrip\":false");
	check(off.value && !off.value->score_strip);
	for (const char* wrong : {"1", "\"true\"", "{}", "[]"})
	{
		const auto refused = parse_text(base + ",\"scoreStrip\":" + wrong);
		check(!refused.value && refused.error == "watch_ui_invalid");
	}
	// When it shows: nothing asks for a fight or a mode, so it stays through intros, a K.O. and broadcasts; never under the
	// cover, once the watch failed or stopped, or for a set without a length.
	check(strip_shown(&*on.value, false, true));
	check(!strip_shown(nullptr, false, true) && !strip_shown(&*off.value, false, true));
	check(!strip_shown(&*on.value, true, true) && !strip_shown(&*on.value, false, false));
	auto endless = *on.value;
	endless.first_to = 0;
	check(!strip_shown(&endless, false, true));
}

PBD_TEST(PbdSpectatorUi, TheSpectatorsTurnIsReadShownAndPublished)
{
	// The watcher's own turn in the lobby: optional, null is none; an identifier as a preview's and a text of 1..line_bytes.
	const auto plain = parse_text(base);
	check(plain.value && !plain.value->turn);
	const auto none = parse_text(base + ",\"turn\":null");
	check(none.value && !none.value->turn);
	const auto given = parse_text(base + ",\"turn\":{\"id\":\"turn:9:pair-1\",\"text\":\"9 s \xC2\xB7 Press Start to play.\"}");
	check(given.value && given.value->turn && given.value->turn->id == "turn:9:pair-1" && given.value->turn->text == "9 s \xC2\xB7 Press Start to play.");
	const auto longest =
		parse_text(base + ",\"turn\":{\"id\":\"" + std::string(preview_id_bytes, 'x') + "\",\"text\":\"" + std::string(line_bytes, 'x') + "\"}");
	check(longest.value && longest.value->turn && longest.value->turn->id.size() == preview_id_bytes && longest.value->turn->text.size() == line_bytes);
	// A malformed turn is left out, and the rest of the control still applies.
	const std::vector<std::string> wrong{"true", "\"YOUR TURN\"", "[]", "{}", "{\"text\":\"go\"}", "{\"id\":\"t1\"}", "{\"id\":7,\"text\":\"go\"}",
		"{\"id\":\"\",\"text\":\"go\"}", "{\"id\":\"a b\",\"text\":\"go\"}", "{\"id\":\"" + std::string(preview_id_bytes + 1, 'x') + "\",\"text\":\"go\"}",
		"{\"id\":\"t1\",\"text\":\"\"}", "{\"id\":\"t1\",\"text\":null}", "{\"id\":\"t1\",\"text\":7}", "{\"id\":\"t1\",\"text\":\"a\\u0007b\"}",
		"{\"id\":\"t1\",\"text\":\"" + std::string(line_bytes + 1, 'x') + "\"}"};
	for (const auto& shape : wrong)
	{
		const auto without = parse_text(base + ",\"turn\":" + shape);
		check(without.value && !without.value->turn && without.value->left_out == std::string_view("turn") && without.value->first_to == 2, shape);
	}
	// When it shows: the watch healthy. It asks for no set length and no bar, and (as the channel test shows) no cover, no
	// fight and no mode.
	check(turn_shown(&*given.value, true));
	check(!turn_shown(nullptr, true) && !turn_shown(&*plain.value, true) && !turn_shown(&*given.value, false));
	auto bare = *given.value;
	bare.first_to = 0;
	bare.bar = false;
	check(turn_shown(&bare, true));
	// Stop Watching and Chat stay on the bar during a turn. An open chat keeps its own controls.
	view turned;
	turned.unread = 2;
	turned.turn = given.value->turn;
	const auto bar = bar_items(turned);
	check(bar.size() == 3 && bar[0].keys == "{circle}" && bar[1].keys == "{square}" && bar[1].badge == 2);
	turned.chat = chat_panel{};
	const auto chatting = bar_items(turned);
	check(chatting.size() == 1 && chatting[0].keys == "{circle}" && chatting[0].label == "End Chat");
	// The clip toast asks whether the drawn view of its own emulation has a turn, to sit under the turn's band.
	view drawn;
	drawn.present = true;
	drawn.turn = given.value->turn;
	publish(7, drawn);
	check(turn_published(7) && !turn_published(8));
	publish(7, view{});
	check(!turn_published(7));
}

PBD_TEST(PbdSpectatorUi, OnlyNewPressesOfTheLocalPadCount)
{
	// Only new presses count; a watcher's Start remains local display input.
	pad_reader reader;
	const auto closed = parse_text(base).value;
	check(reader.read(pad::circle, &*closed, true).empty());
	check(reader.read(pad::circle, &*closed, true).empty());
	check(reader.read(0, &*closed, true).empty());
	const auto stop = reader.read(pad::circle, &*closed, true);
	check(stop.size() == 1 && stop[0].which == button::circle && !stop[0].chat_open);
	const auto skip = reader.read(pad::circle | pad::start | pad::select | pad::l2, &*closed, true);
	check(skip.size() == 1 && skip[0].which == button::start && button_name(skip[0].which) == "start");
	check(reader.read(pad::circle | pad::start, &*closed, true).empty());
	check(reader.read(0, &*closed, true).empty());
	// Several at once come back in a fixed order.
	const auto many = reader.read(pad::cross | pad::r1 | pad::square | pad::r2 | pad::l1 | pad::triangle, &*closed, true);
	check(many.size() == 4 && many[0].which == button::square && many[1].which == button::triangle &&
		  many[2].which == button::l1 && many[3].which == button::r1);
	check(reader.read(0, &*closed, true).empty());
	// Intro and win screens must still allow local skip and stop.
	const auto hidden = reader.read(pad::circle | pad::start | pad::square | pad::r2, &*closed, false);
	check(hidden.size() == 2 && hidden[0].which == button::circle && hidden[1].which == button::start);
	check(reader.read(0, nullptr, true).empty());
	check(reader.read(pad::square, nullptr, true).size() == 1);
}

PBD_TEST(PbdSpectatorUi, AHeldStartSkipsNothingUntilItIsPressedAgain)
{
	pad_reader reader;
	check(reader.read(pad::start, nullptr, false).empty());
	check(reader.read(pad::start, nullptr, false).empty());
	reader.read(0, nullptr, false);
	check(reader.read(pad::start, nullptr, false, true).empty());
	check(reader.read(pad::start, nullptr, false).empty());
	reader.read(0, nullptr, false);
	const auto skip = reader.read(pad::start, nullptr, false);
	check(skip.size() == 1 && skip[0].which == button::start);
}

PBD_TEST(PbdSpectatorUi, AnOpenChatTakesOnlyItsTabAndItsEnd)
{
	// The open chat: Cross and the directions report nothing (players type in the launcher's chat); R1 changes the tab and
	// Circle ends the chat.
	pad_reader reader;
	const auto open = parse_text("\"revision\":1,\"bar\":true,\"firstTo\":2,\"unread\":0" + chat).value;
	check(reader.read(0, &*open, true).empty());
	check(reader.read(pad::cross | pad::left | pad::right | pad::up | pad::down, &*open, true).empty());
	check(reader.read(0, &*open, true).empty());
	const auto tab = reader.read(pad::r1, &*open, true);
	check(tab.size() == 1 && tab[0].which == button::r1 && tab[0].chat_open);
	check(reader.read(0, &*open, true).empty());
	const auto end = reader.read(pad::circle, &*open, true);
	check(end.size() == 1 && end[0].which == button::circle && end[0].chat_open);
}

PBD_TEST(PbdSpectatorUi, CrossTakesTheTurnOnlyWithANewPress)
{
	const auto turn = parse_text(base + ",\"turn\":{\"id\":\"turn:1\",\"text\":\"Join Battle\"}").value;
	check(turn);
	pad_reader reader;
	reader.read(0, &*turn, true);
	const auto open_chat = reader.read(pad::square | pad::cross, &*turn, true);
	check(open_chat.size() == 1 && open_chat[0].which == button::square);
	check(reader.read(pad::cross, &*turn, true).empty());
	reader.read(0, &*turn, false);
	const auto join = reader.read(pad::cross, &*turn, false);
	check(join.size() == 1 && join[0].which == button::cross);
}

PBD_TEST(PbdSpectatorUi, TheGameMenuKeepsTheButtonsUntilTheyAreReleased)
{
	// The in-game menu captures the buttons so they cannot also stop the watch or open a panel.
	// A button held across menu closure needs a release before another press can be reported.
	pad_reader reader;
	const auto open = parse_text("\"revision\":1,\"bar\":true,\"firstTo\":2,\"unread\":0" + chat).value;
	check(reader.read(0, &*open, true).empty());
	check(reader.read(pad::circle, &*open, true, true).empty());
	check(reader.read(pad::down | pad::square, &*open, true, true).empty());
	check(reader.read(pad::circle, &*open, false, true).empty());
	// The menu has let go with Circle still down.
	check(reader.read(pad::circle, &*open, true).empty());
	check(reader.read(0, &*open, true).empty());
	const auto end = reader.read(pad::circle, &*open, true);
	check(end.size() == 1 && end[0].which == button::circle && end[0].chat_open);
	// A first read under the menu primes the reader too: a held button is never a press when the menu closes.
	pad_reader fresh;
	check(fresh.read(pad::square, nullptr, true, true).empty() && fresh.read(pad::square, nullptr, true).empty());
	check(fresh.read(0, nullptr, true).empty() && fresh.read(pad::square, nullptr, true).size() == 1);
}

PBD_TEST(PbdSpectatorUi, TheStripTheBarAndThePreviewsFade)
{
	// The strip's data, the bar and the preview's fade. The names and the set score are the strip's alone.
	view shown;
	shown.game = 7;
	shown.first_to = 5;
	shown.left_score = 3;
	shown.right_score = 4;
	shown.left_name = "Koi";
	shown.right_name = "Rook";
	check(strip_of(shown) == pbd::watch_view::strip{"Koi", "Rook", 5, 3, 4});
	shown.unread = 3;
	const auto bar = bar_items(shown);
	check(bar.size() == 3 && bar[0].keys == "{circle}" && bar[1].keys == "{square}" && bar[1].badge == 3 && bar[2].keys == "{dpad:u}" &&
		  bar[2].label == "HUD" && bar[2].badge == 0);
	check(prompt_button(bar[2].keys) == pad::up);
	shown.chat = chat_panel{};
	shown.chat->tabs = {"All", "Lobby"};
	const auto open = bar_items(shown);
	check(open.size() == 2 && open[0].keys == "{circle}" && open[1].keys == "{l1}/{r1}");
	shown.chat->tabs.clear();
	check(bar_items(shown).size() == 1);
	check(preview_opacity(1000, 1000) == 1.f && preview_opacity(1000, 1000 + preview_ms - fade_ms) == 1.f);
	check(preview_opacity(1000, 1000 + preview_ms - fade_ms / 2) == .5f && preview_opacity(1000, 1000 + preview_ms) == 0.f);
	check(preview_opacity(5000, 1000) == 1.f);
}

PBD_TEST(PbdSpectatorUi, AnEqualViewIsNotPublishedAgain)
{
	// Publication: an equal view does not move the revision; another emulation's view is never loaded.
	view first;
	first.present = true;
	first.game = 1;
	const auto before = revision();
	publish(7, first);
	check(revision() == before + 1 && load(7).present && !load(8).present);
	publish(7, first);
	check(revision() == before + 1);
}

PBD_TEST(PbdSpectatorUi, R2DoesNothing)
{
	pad_reader reader;
	const auto closed = parse_text(base).value;
	check(closed);
	check(reader.read(0, &*closed, true).empty());
	check(reader.read(pad::r2, &*closed, true).empty(), "R2 sends no watcher event");
	check(reader.read(0, &*closed, true).empty());
	const auto square = reader.read(pad::square | pad::r2, &*closed, true);
	check(square.size() == 1 && square[0].which == button::square && !square[0].chat_open);
	const auto open = parse_text(base + chat).value;
	check(open);
	check(reader.read(0, &*open, true).empty());
	check(reader.read(pad::r2, &*open, true).empty());
	const auto circle = reader.read(pad::circle | pad::r2, &*open, true);
	check(circle.size() == 1 && circle[0].which == button::circle && circle[0].chat_open);
	const auto bar = bar_items(view{});
	check(bar.size() == 3 && bar[0].keys == "{circle}" && bar[1].keys == "{square}" && bar[2].keys == "{dpad:u}");
}

PBD_TEST(PbdSpectatorUi, TheHudButtonIsDpadUpWheneverTheGameIsUncovered)
{
	const auto closed = parse_text(base).value;
	const auto open = parse_text(base + chat).value;
	check(closed && open);
	{
		// The stick's Up in the word is no HUD press; D-pad Up is one press while held, before the first fight and with the
		// chat open too.
		pad_reader reader;
		check(reader.read(0, &*closed, false, false, false, true).empty());
		check(reader.read(pad::up, &*closed, false, false, false, true).empty());
		check(reader.read(0, &*closed, false, false, false, true).empty());
		const auto first = reader.read(pad::up, &*closed, false, false, true, true);
		check(first.size() == 1 && first[0].which == button::view && !first[0].chat_open && button_name(first[0].which) == "view");
		check(reader.read(pad::up, &*closed, false, false, true, true).empty());
		check(reader.read(0, &*open, true, false, false, true).empty());
		const auto chatting = reader.read(pad::up, &*open, true, false, true, true);
		check(chatting.size() == 1 && chatting[0].which == button::view && chatting[0].chat_open);
	}
	{
		// Under the cover or in a broadcast (not uncovered), and while the in-game menu holds the controller: nothing, and a
		// press held through it is no press after.
		pad_reader reader;
		check(reader.read(0, &*closed, false, false, false, false).empty());
		check(reader.read(pad::up, &*closed, false, false, true, false).empty());
		check(reader.read(0, &*closed, false, false, false, true).empty());
		check(reader.read(pad::up, &*closed, true, true, true, true).empty());
		check(reader.read(pad::up, &*closed, true, false, true, true).empty());
		check(reader.read(0, &*closed, true, false, false, true).empty());
		check(reader.read(pad::up, &*closed, true, false, true, true).size() == 1);
		// Other buttons with it keep their own presses, after the view.
		check(reader.read(0, &*closed, true, false, false, true).empty());
		const auto both = reader.read(pad::up | pad::circle, &*closed, true, false, true, true);
		check(both.size() == 2 && both[0].which == button::view && both[1].which == button::circle);
	}
}

PBD_TEST(PbdSpectatorUi, TheLaunchersNoticeIsItsOwnFieldAndShowsInEveryView)
{
	const auto given = parse_text(base + ",\"notice\":{\"id\":\"behind:1\",\"text\":\"Skipping to live.\"}");
	check(given.value && given.value->notice && given.value->notice->id == "behind:1" && given.value->notice->text == "Skipping to live.");
	const auto empty = parse_text(base + ",\"notice\":null");
	const auto missing = parse_text(base);
	check(empty.value && !empty.value->notice && !empty.value->left_out);
	check(missing.value && !missing.value->notice && !missing.value->left_out);
	for (const std::string wrong : {"\"x\"", "{}", "{\"id\":\"a b\",\"text\":\"x\"}", "{\"id\":\"n\",\"text\":\"\"}", "{\"text\":\"x\"}"})
	{
		const auto without = parse_text(base + ",\"notice\":" + wrong);
		check(without.value && !without.value->notice && without.value->left_out == std::string_view("notice"), wrong);
	}
}

PBD_TEST(PbdSpectatorUi, EachViewComposesItsOwnGroups)
{
	namespace hud = pbd::watch_view;
	view shown;
	shown.present = true;
	shown.shown = true;
	shown.strip = true;
	shown.bar = true;
	shown.first_to = 2;
	shown.new_line = preview{"m1", "Velvet", "close one"};
	shown.notice = turn_notice{"behind:1", "Skipping to live."};
	check(parts(shown, hud::view::full, false, false) == screen_parts{.strip = true, .bar = true, .preview = true, .notice = true});
	check(parts(shown, hud::view::overlay, false, false) == screen_parts{.strip = true, .notice = true, .picture = true});
	check(parts(shown, hud::view::controls, false, false) == screen_parts{.bar = true, .preview = true, .notice = true});
	check(parts(shown, hud::view::clean, false, false) == screen_parts{.notice = true, .picture = true});
	// Analyze's history is Controls.
	check(parts(shown, hud::view::controls, true, false).history && !parts(shown, hud::view::overlay, true, false).history);
	// An open chat keeps its panel and its own bar in every view; the preview waits. Its bar is a control bar, so a click beside
	// the panel brings nothing back.
	view chatting = shown;
	chatting.chat = chat_panel{};
	const auto chat_clean = parts(chatting, hud::view::clean, false, false);
	check(chat_clean.chat && chat_clean.bar && !chat_clean.preview && !chat_clean.picture);
	check(!parts(chatting, hud::view::overlay, false, false).picture);
	// A turn always shows, in the notice's place.
	view turned = shown;
	turned.turn = turn_notice{"turn:1", "Join Battle"};
	check(parts(turned, hud::view::clean, false, false).turn && !parts(turned, hud::view::clean, false, false).notice);
	// A broadcast draws as it always has, whatever the view: its strip is its scoreboard.
	check(parts(shown, hud::view::clean, false, true) == screen_parts{.strip = true});
	// An older launcher's status band is Overlay, and never in a broadcast.
	view older;
	check(parts(older, hud::view::full, false, false).status && parts(older, hud::view::overlay, false, false).status);
	check(!parts(older, hud::view::controls, false, false).status && !parts(older, hud::view::clean, false, false).status);
	check(!parts(older, hud::view::full, false, true).status);
}
