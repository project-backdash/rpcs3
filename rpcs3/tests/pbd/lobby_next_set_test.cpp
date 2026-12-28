#include "lobby_set_driver_model.h"

#include "Emu/PBD/core/display/pbd_game_overlay.h"
#include "Emu/PBD/core/match/pbd_set_waiting_commands.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

using pbd::test::check;
using namespace lobby_test_state;

PBD_TEST(PbdLobbySetDriver, ARematchLoadsThePicksItNames)
{
	for (bool chosen : {false, true})
		for (unsigned random = 0; random < 2; ++random)
		{
			sample_document test(2, chosen);
			check(test.begin());
			test.won_game();
			const auto previous = test.driver.rematch_state();
			check(previous && previous->epoch == 0);
			check(pbd::rematch::read_state(test.read(3).find("rematchState")) == previous);
			command next;
			next.kind = command_kind::continue_game;
			next.serial = 1;
			next.game_number = 2;
			next.games = {1, 0};
			auto selected = previous->selected;
			if (random)
				selected.stage = 23;
			next.rematch = pbd::rematch::load{1, 2, previous->end_frame, 1, selected, previous->rules, random != 0};
			check(test.driver.continue_game(next, 11, 0x8000008c));
			if (!chosen)
				check(test.events.identity().stage_id == selected.stage);
			const auto context = applied(selected.stage, selected.rows[0], selected.rows[1]);
			check(test.record(11, phase::vs, 0, 0, winner::none, context));
			check(test.record(12, phase::character_intro, 0, 0, winner::none, context));
			check(test.publish(13));
			const auto started = test.read(6);
			check(pbd::rematch::read_load(started.find("start")->find("load")) == next.rematch);
		}
}

PBD_TEST(PbdLobbySetDriver, ARematchLoadThatDiffersFromTheLastGameIsRefused)
{
	for (unsigned changed = 0; changed < 7; ++changed)
	{
		sample_document test(2, true);
		check(test.begin());
		test.won_game();
		const auto previous = *test.driver.rematch_state();
		command next;
		next.kind = command_kind::continue_game;
		next.serial = 1;
		next.game_number = 2;
		next.games = {1, 0};
		next.rematch = pbd::rematch::load{1, 2, previous.end_frame, 1, previous.selected, previous.rules, false};
		auto& load = *next.rematch;
		switch (changed)
		{
		case 0: load.epoch++; break;
		case 1: load.end_frame++; break;
		case 2: load.selected.rows[0]++; break;
		case 3: load.rules.time_index++; break;
		case 4: load.selected.stage++; break;
		case 5: load.previous_game++; break;
		case 6: load.next_game++; break;
		}
		check(!test.driver.continue_game(next, 11, 0x8000008c));
		check(!test.driver.healthy() && test.events.last_command() == 0);
	}
}

PBD_TEST(PbdLobbySetDriver, ACharacterChangeKeepsTheWinnerAndTheStage)
{
	for (unsigned kept_changed = 0; kept_changed < 3; ++kept_changed)
	{
		// Change character: Left won, so the Right side picks again. Its new row is this game's pick; the kept row, the stage and
		// the rules must still be the frozen ones, and the next Rematch freezes the new row.
		sample_document test(3, true);
		check(test.begin());
		test.won_game();
		const auto previous = *test.driver.rematch_state();
		command next;
		next.kind = command_kind::continue_game;
		next.serial = 1;
		next.game_number = 2;
		next.games = {1, 0};
		next.rematch = pbd::rematch::load{1, 2, previous.end_frame, 1, previous.selected, previous.rules, false};
		next.rematch->repick = 1;
		check(test.driver.continue_game(next, 11, 0x8000008c));
		auto context = applied(previous.selected.stage, previous.selected.rows[0], 61);
		if (kept_changed == 1)
			context.left_row = 13;
		if (kept_changed == 2)
			context.stage = 23;
		check(test.record(11, phase::vs, 0, 0, winner::none, context));
		check(test.record(12, phase::character_intro, 0, 0, winner::none, context));
		if (kept_changed)
		{
			check(!test.publish(13) && is(test.read(6).find("code"), "rematch_applied_state_changed"));
			continue;
		}
		check(test.publish(13));
		const auto started = test.read(6);
		check(is(started.find("type"), "game_started") && started.find("rightCharacterRow")->text == "61");
		check(started.find("leftCharacterRow")->text == "12" && started.find("stageId")->text == "17");
		const auto frozen = pbd::rematch::read_load(started.find("start")->find("load"));
		check(frozen == next.rematch && frozen->repick == 1u);
		for (std::uint32_t won = 1, boundary = 13; won <= 3; ++won)
		{
			check(test.record(boundary++, phase::round_intro, won - 1, 0, winner::none, context));
			check(test.record(boundary++, phase::fight, won - 1, 0, winner::none, context));
			check(test.record(boundary++, phase::round_result, won, 0, winner::none, context));
		}
		check(test.record(22, phase::match_end, 3, 0, winner::left, context));
		check(test.publish(22));
		const auto after = test.driver.rematch_state();
		check(after && after->game == 2 && after->epoch == 1 && after->selected.rows == (std::array<std::uint32_t, 2>{12, 61}));
	}
}

PBD_TEST(PbdLobbySetDriver, TheFinalInputMayBeConfirmedBeforeTheMatchEnd)
{
	// A scene barrier can confirm the final input before its natural end observation arrives at the same boundary.
	sample_document test(1, true, true);
	check(test.begin(true, false, false, true));
	const auto picks = applied(23, 78, 74);
	check(test.record(0, phase::vs));
	check(test.record(1, phase::character_intro, 0, 0, winner::none, picks));
	for (std::uint32_t won = 1, boundary = 2; won <= 3; ++won)
	{
		check(test.record(boundary++, phase::round_intro, 0, 0, winner::none, picks));
		check(test.record(boundary++, phase::fight, 0, 0, winner::none, picks));
		check(test.record(boundary++, phase::round_result, won, 0, winner::none, picks));
	}
	check(test.publish(11) && !test.driver.complete());
	check(test.record(11, phase::match_end, 3, 0, winner::left, picks));
	check(test.publish(11) && test.driver.complete());
	const auto ended = test.driver.sealed_game();
	check(ended && ended->end_boundary == 11 && ended->final_frame == 11);
	check(test.read(2).find("frameCount")->text == "11");
	check(is(test.read(3).find("type"), "game_result") && test.read(3).find("finalFrame")->text == "11");
	check(is(test.read(4).find("type"), "set_ended"));
	const auto serial = test.events.last_event();
	check(test.publish(11) && test.publish(10) && test.events.last_event() == serial);
}

namespace
{
	// Join Battle's command: the next set, first to `first_to`, at game 1 at 0-0.
	command next_set_command(std::uint32_t first_to = 2)
	{
		command value;
		value.kind = command_kind::next_set;
		value.serial = 1;
		value.game_number = 1;
		value.next_set_id = "set-next";
		value.next_match_id = "match-next";
		value.first_to_games = first_to;
		return value;
	}

	// A first-to-one set that the left player has won with its only game (boundaries 0..11).
	struct completed_set : sample_document
	{
		explicit completed_set(bool chosen = false)
			: sample_document(1, chosen)
		{
			check(begin());
			won_game();
			check(is(read(4).find("type"), "set_ended") && driver.sealed_game()->terminal);
		}
	};
} // namespace

// Join Battle against the same opponent: a completed set continues into the next one from its natural end, at game 1 at 0-0.
PBD_TEST(PbdLobbySetDriver, ARematchedSetLoadsFromTheEndOfTheLast)
{
	completed_set test;
	const auto previous = *test.driver.rematch_state();
	auto value = next_set_command(1);
	auto selected = previous.selected;
	selected.stage = 23;
	value.rematch = pbd::rematch::load{1, 1, previous.end_frame, previous.epoch + 1, selected, previous.rules, true};
	check(test.driver.next_set(value, 11, 0x8000008c));
	check(test.events.identity().stage_id == 23 && test.events.identity().game_number == 1);
	const auto context = applied(selected.stage, selected.rows[0], selected.rows[1]);
	check(test.record(11, phase::vs, 0, 0, winner::none, context));
	check(test.record(12, phase::character_intro, 0, 0, winner::none, context));
	check(test.publish(13));
	check(pbd::rematch::read_load(test.read(6).find("start")->find("load")) == value.rematch);
}

PBD_TEST(PbdLobbySetDriver, DirectMatchesRequireResolvedRematchesAcrossGamesAndSets)
{
	for (const auto first_to : {1u, 2u})
		for (unsigned variant = 0; variant < 4; ++variant)
		{
			sample_document test(first_to);
			pbd::lobby_set::clean_start start{123, 7, std::string(64, 'b'), "NPUB30009", true};
			start.direct_start = true;
			check(test.driver.begin(0, 0x8000007b, std::move(start)));
			test.won_game();
			const auto previous = *test.driver.rematch_state();
			auto command = next_set_command(1);
			if (first_to == 2)
			{
				command.kind = command_kind::continue_game;
				command.game_number = 2;
				command.games = {1, 0};
			}
			auto selected = previous.selected;
			if (variant == 1)
				selected.stage = 23;
			if (variant != 2)
				command.rematch = pbd::rematch::load{1, command.game_number, previous.end_frame, 1,
					selected, previous.rules, variant == 1};
			if (variant == 3)
				command.rematch->repick = 1;
			const bool accepted = first_to == 1 ? test.driver.next_set(command, 11, 0x8000008c) :
			                                      test.driver.continue_game(command, 11, 0x8000008c);
			check(accepted == (variant < 2));
			if (!accepted)
			{
				check(test.events.last_command() == 0 && is(test.read(5).find("code"), "direct_start_load_required"));
				continue;
			}
			const auto context = applied(selected.stage, selected.rows[0], selected.rows[1]);
			check(test.record(11, phase::vs, 0, 0, winner::none, context));
			check(test.record(12, phase::character_intro, 0, 0, winner::none, context));
			check(test.publish(13));
			const auto started = test.read(6);
			check(pbd::rematch::read_load(started.find("start")->find("load")) == command.rematch);
			check(started.find("start")->find("inputPolicy")->find("directStart")->truth);
			check(test.events.identity().stage_id == selected.stage && test.events.identity().left.row == selected.rows[0] &&
				  test.events.identity().right.row == selected.rows[1]);
		}
}

PBD_TEST(PbdLobbySetDriver, NextSetStartsAtGameOne)
{
	completed_set test(true);
	check(test.driver.next_set(next_set_command(), 11, 0x8000008c));
	check(test.driver.healthy() && !test.driver.complete() && !test.driver.sealed_game());
	const auto acknowledged = test.read(5);
	check(is(acknowledged.find("type"), "command_applied") && is(acknowledged.find("setId"), "set-test"));
	const auto& adopted = test.events.identity();
	check(adopted.set_id == "set-next" && adopted.match_id == "match-next" && adopted.first_to_games == 2);
	check(adopted.game_number == 1 && adopted.games.left == 0 && adopted.games.right == 0 && test.events.last_command() == 1);
	// The left player wins again. Had the score been kept, this would end a first-to-two set at 2-0; at 0-0 the set stays open.
	const auto second = applied(0x0b, 0x4f, 0x4d);
	check(test.record(11, phase::vs, 0, 0, winner::none, second));
	check(test.record(12, phase::character_intro, 0, 0, winner::none, second));
	for (std::uint32_t won = 1, boundary = 13; won <= 3; ++won)
	{
		check(test.record(boundary++, phase::round_intro, 0, 0, winner::none, second));
		check(test.record(boundary++, phase::fight, 0, 0, winner::none, second));
		check(test.record(boundary++, phase::round_result, won, 0, winner::none, second));
	}
	check(test.record(22, phase::match_end, 3, 0, winner::left, second));
	check(test.publish(22) && test.driver.complete());
	const auto started = test.read(6), result = test.read(8), ready = test.read(9);
	check(is(started.find("type"), "game_started") && is(started.find("setId"), "set-next"));
	check(started.find("gameNumber")->text == "1" && started.find("stageId")->text == "11");
	check(started.find("leftCharacterRow")->text == "79");
	check(is(result.find("type"), "game_result") && is(result.find("winner"), "left"));
	check(result.find("gameNumber")->text == "1");
	// The new set's Rematch epochs start at 0, as the lobby's do for a new set.
	check(result.find("rematchState")->find("epoch")->text == "0");
	check(is(ready.find("type"), "between_games_ready") && test.events.last_event() == 9);
	const auto sealed = test.driver.sealed_game();
	check(sealed && !sealed->terminal && sealed->games.left == 1 && sealed->games.right == 0 && sealed->game_number == 1);
	// The new set continues like any other.
	command game_two;
	game_two.kind = command_kind::continue_game;
	game_two.serial = 2;
	game_two.game_number = 2;
	game_two.games = {1, 0};
	check(test.driver.continue_game(game_two, 22, 0x80000097));
	check(test.events.identity().game_number == 2 && test.events.identity().set_id == "set-next");
}

// Only a completed set has a next set, and a completed set has no next game.
PBD_TEST(PbdLobbySetDriver, NextSetFollowsACompletedSet)
{
	{
		completed_set test;
		command more;
		more.kind = command_kind::continue_game;
		more.serial = 1;
		more.game_number = 2;
		more.games = {1, 0};
		check(!test.driver.continue_game(more, 11, 0x8000008c) && !test.driver.healthy());
		check(is(test.read(5).find("code"), "natural_continuation_unverified"));
	}
	{
		// A set that is still open: its next game comes first.
		sample_document test(2);
		check(test.begin());
		test.won_game();
		check(!test.driver.next_set(next_set_command(), 11, 0x8000008c) && !test.driver.healthy());
		check(is(test.read(5).find("code"), "next_set_unverified") && test.events.last_command() == 0);
		check(test.events.identity().set_id == "set-test");
	}
	{
		// A drawn game never ends a set.
		sample_document test;
		check(test.begin());
		test.drawn_game();
		check(!test.driver.next_set(next_set_command(), 17, 0x8000008c) && !test.driver.healthy());
		check(is(test.read(6).find("code"), "next_set_unverified"));
	}
	{
		// The next set starts exactly at the completed set's end.
		completed_set test;
		check(!test.driver.next_set(next_set_command(), 12, 0x8000008c) && !test.driver.healthy());
		check(is(test.read(5).find("code"), "next_set_unverified") && test.events.identity().set_id == "set-test");
	}
}

// A next set is game 1 at 0-0 with no Rematch record, under a new identity; anything else is refused before it is acknowledged.
PBD_TEST(PbdLobbySetDriver, OnlyAFreshSetAtGameOneContinuesACompletedOne)
{
	for (unsigned variant = 0; variant < 4; ++variant)
	{
		completed_set test;
		auto value = next_set_command();
		if (variant == 0)
			value.game_number = 2;
		else if (variant == 1)
			value.games = {1, 0};
		else if (variant == 2)
			value.rematch = pbd::rematch::load{1, 2, 11, 1, {{12, 32}, 17}, {}, false};
		else
			value.kind = command_kind::continue_game;
		check(!test.driver.next_set(value, 11, 0x8000008c) && !test.driver.healthy());
		check(is(test.read(5).find("code"), variant == 2 ? "rematch_load_changed" : "next_set_unverified") && test.events.last_command() == 0);
	}
	// The channel refuses an identity the completed set already had.
	completed_set test;
	auto value = next_set_command();
	value.next_set_id = "set-test";
	check(!test.driver.next_set(value, 11, 0x8000008c) && !test.driver.healthy());
	check(is(test.read(5).find("code"), "next_set_channel_failed") && test.events.last_command() == 0);
}

namespace
{
	void write_wait_command(const std::filesystem::path& directory, std::uint64_t serial, std::string_view fields)
	{
		const auto temporary = directory / "pending-command.tmp";
		{
			std::ofstream file(temporary, std::ios::binary);
			file << R"({"schema":"pbd-set-contract-1","sessionId":"session-test","setId":"set-test","serial":)"
				 << serial << ',' << fields << '}';
			check(file.good());
		}
		std::filesystem::rename(temporary, directory / ("set-command-" + std::to_string(serial) + ".json"));
	}
} // namespace

// Safe commands ahead of an ending must be applied and acknowledged without releasing the held guest boundary.
PBD_TEST(PbdLobbySetDriver, SafeCommandsCannotObstructAnEndingAtAHeldBoundary)
{
	const std::array<std::pair<command_kind, std::string_view>, 4> predecessors{{{command_kind::chat_overlay,
																					 R"("type":"chat_overlay","visible":true,"additions":[])"},
		{command_kind::vs_cards, R"("type":"vs_cards","visible":true,"left":{"language":"EN","region":""},"right":{"language":"","region":"Europe"})"},
		{command_kind::rank_stakes,
			R"("type":"rank_stakes","left":{"win":"promote","winRank":11,"loss":"none","lossRank":10},"right":{"win":"none","winRank":10,"loss":"demote","lossRank":9})"},
		{command_kind::stream_status, R"("type":"stream_status","status":"paused_slow")"}}};
	for (const bool background : {false, true})
	{
		for (const auto& [kind, fields] : predecessors)
		{
			sample_document test;
			channel source(test.directory, identity(), background);
			std::optional<command> pending;
			std::vector<command_kind> applied;
			const auto poll = [&]
			{
				return pbd::lobby_set::poll_wait_commands(source, pending, [&](const command& value)
					{
						applied.push_back(value.kind);
						check(source.acknowledge(value));
						return true;
					},
					[&](const command& value)
					{
						check(value.kind == command_kind::end_set && value.reason == "left");
						applied.push_back(value.kind);
						check(source.acknowledge(value));
					},
					[](const std::string& error)
					{
						check(false, error);
					});
			};
			check(!poll() && source.last_command() == 0);
			write_wait_command(test.directory, 1, fields);
			if (!background)
				write_wait_command(test.directory, 2, R"("type":"end_set","reason":"left")");
			else
			{
				// The background reader may deliver the predecessor before the ending is published.
				const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
				while (source.last_command() == 0 && std::chrono::steady_clock::now() < deadline)
				{
					check(!poll());
					std::this_thread::sleep_for(std::chrono::milliseconds(1));
				}
				check(source.last_command() == 1 && applied == std::vector<command_kind>{kind});
				check(!poll());
				write_wait_command(test.directory, 2, R"("type":"end_set","reason":"left")");
			}
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
			bool ended = false;
			while (!ended && std::chrono::steady_clock::now() < deadline)
			{
				ended = poll();
				if (!ended)
					std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
			check(ended && source.last_command() == 2 && source.last_event() == 2 && source.flush());
			check(applied == std::vector<command_kind>{kind, command_kind::end_set} && !pending);
		}
	}
}

PBD_TEST(PbdLobbySetDriver, HeldBoundariesDoNotSkipContinuationsOrPendingMenus)
{
	sample_document test;
	write_wait_command(test.directory, 1, R"("type":"continue_game","gameNumber":2,"score":{"left":1,"right":0})");
	channel source(test.directory, identity(2));
	write_wait_command(test.directory, 2, R"("type":"end_set","reason":"left")");
	std::optional<command> pending;
	unsigned applied = 0;
	const auto poll = [&]
	{
		return pbd::lobby_set::poll_wait_commands(source, pending, [&](const command&)
			{
				++applied;
				return true;
			},
			[&](const command&)
			{
				++applied;
			},
			[](const std::string& error)
			{
				check(false, error);
			});
	};
	check(!poll() && !poll() && source.last_command() == 0 && applied == 0 && !pending);
	for (const auto kind : {command_kind::show_post_set, command_kind::choice_rejected})
	{
		pending.emplace();
		pending->kind = kind;
		check(!poll() && pending && pending->kind == kind && source.last_command() == 0 && applied == 0);
	}
	pending->kind = command_kind::end_set;
	check(poll() && !pending && applied == 1);
}

namespace
{
	using pbd::game_overlay::panel_kind;
	// The game's side of the in-game menu in the order it reads: each newer menu.pbd panel as it is applied
	// (overlay_controls::apply_panel) and each command as the channel's reader thread delivers it (lobby_session::poll_command).
	// `applied` lists the serial of each command acknowledged.
	struct menu_reader
	{
		pbd::game_overlay::snapshot shown;
		std::optional<command> pending;
		std::uint64_t before = 0;
		std::vector<std::uint64_t> applied;

		void panel(const pbd::game_overlay::snapshot& next)
		{
			// A panel no newer than the shown one is not applied again (overlay_controls::poll_command).
			if (next.generation <= shown.generation)
				return;
			shown = next;
			if (const auto carried = pbd::lobby_set::menu_panel_applied(shown, pending, before))
				applied.push_back(carried->serial);
		}
		void take(command value)
		{
			if (const auto now = pbd::lobby_set::take_menu_command(std::move(value), shown, pending, before))
				applied.push_back(now->serial);
		}
	};
	command menu_command(std::uint64_t serial, command_kind kind)
	{
		command value;
		value.serial = serial;
		value.kind = kind;
		return value;
	}
	pbd::game_overlay::snapshot menu_panel(std::uint64_t generation, std::uint64_t serial, panel_kind kind, bool visible)
	{
		pbd::game_overlay::snapshot panel;
		panel.generation = generation;
		panel.command_serial = serial;
		panel.kind = kind;
		panel.visible = visible;
		panel.close_on_action = false;
		return panel;
	}
	pbd::game_overlay::snapshot results_panel(std::uint64_t generation, std::uint64_t serial)
	{
		return menu_panel(generation, serial, panel_kind::post_set, true);
	}
	pbd::game_overlay::snapshot ending_panel(std::uint64_t generation, std::uint64_t serial)
	{
		return menu_panel(generation, serial, panel_kind::set_ended, false);
	}
} // namespace

// Panel and command publication may be observed in either order because they have independent readers.
// A matching panel already shown must apply its command without waiting for another panel generation.
PBD_TEST(PbdLobbySetDriver, AResultsMenuReadBeforeItsCommandIsAcknowledged)
{
	menu_reader game;
	game.panel(results_panel(7, 10));
	check(game.applied.empty() && !game.pending, "a panel with no command waiting applied one");
	const auto results = menu_command(10, command_kind::show_post_set);
	check(!pbd::lobby_set::menu_applied(results, 7, game.shown), "only a newer panel applies a command it waits for");
	game.take(results);
	check(game.applied == std::vector<std::uint64_t>{10} && !game.pending, "the results menu read before show_post_set was not acknowledged");
	// The launcher draws an unacknowledged results menu again while a later command waits; once acknowledged that is harmless.
	game.panel(results_panel(8, 10));
	check(game.applied == std::vector<std::uint64_t>{10} && !game.pending, "a results menu drawn again was acknowledged twice");

	menu_reader rejected;
	rejected.panel(menu_panel(3, 5, panel_kind::choice_rejected, true));
	rejected.take(menu_command(5, command_kind::choice_rejected));
	check(rejected.applied == std::vector<std::uint64_t>{5} && !rejected.pending, "a rejection read before its command was not acknowledged");
}

PBD_TEST(PbdLobbySetDriver, AnEndingPanelReadBeforeEndSetEndsTheSet)
{
	menu_reader game;
	game.panel(results_panel(7, 10));
	game.take(menu_command(10, command_kind::show_post_set));
	game.panel(results_panel(8, 10));
	game.panel(ending_panel(9, 11));
	check(!game.pending);
	const auto ending = menu_command(11, command_kind::end_set);
	check(!pbd::lobby_set::menu_applied(ending, 9, game.shown), "only a newer panel applies a command it waits for");
	game.take(ending);
	check(game.applied.size() == 2 && game.applied.back() == 11 && !game.pending, "the ending panel read before end_set did not end the set");
	// The launcher writes an unacknowledged ending panel again every 250 ms: a newer copy and a rewrite of the same copy.
	game.panel(ending_panel(10, 11));
	game.panel(ending_panel(10, 11));
	check(game.applied.size() == 2 && !game.pending, "an ending panel written again ended the set twice");
}

// The usual order, the command first and then its panel, still applies each command once, and a panel already shown applies
// only the command it names, in the form that command needs.
PBD_TEST(PbdLobbySetDriver, AMenuCommandWaitsForThePanelThatCarriesIt)
{
	menu_reader game;
	game.panel(menu_panel(6, 9, panel_kind::menu, false));
	game.take(menu_command(10, command_kind::show_post_set));
	check(game.applied.empty() && game.pending && game.before == 6, "a command applied before its panel came");
	game.panel(results_panel(7, 10));
	check(game.applied == std::vector<std::uint64_t>{10} && !game.pending, "the results menu shown after show_post_set was not acknowledged");
	game.panel(results_panel(8, 10));
	game.take(menu_command(11, command_kind::end_set));
	check(game.applied == std::vector<std::uint64_t>{10} && game.pending, "the results menu applied the ending");
	game.panel(menu_panel(9, 11, panel_kind::set_ended, true));
	check(game.applied == std::vector<std::uint64_t>{10} && game.pending, "a shown ending panel applied end_set, which needs it hidden");
	game.panel(ending_panel(10, 11));
	game.panel(ending_panel(11, 11));
	check(game.applied == (std::vector<std::uint64_t>{10, 11}) && !game.pending, "the ending panel did not end the set once");

	// Already shown at the command but not in its form: a results menu that closes on a press, or the ending drawn visibly.
	menu_reader closing;
	auto pressed = results_panel(4, 3);
	pressed.close_on_action = true;
	closing.panel(pressed);
	closing.take(menu_command(3, command_kind::show_post_set));
	check(closing.applied.empty() && closing.pending, "a results menu that closes on a press acknowledged show_post_set");
	menu_reader drawn;
	drawn.panel(menu_panel(4, 3, panel_kind::set_ended, true));
	drawn.take(menu_command(3, command_kind::end_set));
	check(drawn.applied.empty() && drawn.pending, "a shown ending panel applied end_set at the command");
	// A panel of an earlier command never applies a later one, before or after it is taken.
	menu_reader stale;
	stale.panel(ending_panel(4, 2));
	stale.take(menu_command(3, command_kind::end_set));
	check(stale.applied.empty() && stale.pending);
	stale.panel(ending_panel(5, 2));
	check(stale.applied.empty() && stale.pending, "an earlier command's panel ended the set");
	// Before the first panel nothing can apply a command.
	menu_reader start;
	start.take(menu_command(1, command_kind::end_set));
	check(start.applied.empty() && start.pending && start.before == 0);
}

// A fixed set's next set carries each PLAYER DATA record with the finished set's games, the deciding one included.
PBD_TEST(PbdLobbySetDriver, NextSetCarriesTheGameRecordsWithTheDecidingGame)
{
	completed_set test;
	command named;
	named.kind = command_kind::rank_stakes;
	named.records = {game_record{41, 30}, game_record{0, 0}};
	test.events.hold_records(named);
	// The deciding game is in no score yet.
	auto shown = test.events.shown_records({12, 32});
	check(shown[0] == game_record{41, 30} && shown[1] == game_record{0, 0});
	check(test.driver.next_set(next_set_command(), 11, 0x8000008c));
	shown = test.events.shown_records({12, 32});
	check(shown[0] == game_record{42, 30} && shown[1] == game_record{0, 1});
}
