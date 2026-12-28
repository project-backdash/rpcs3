#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/practice/pbd_practice_control_steps.h"
#include "Emu/PBD/core/practice/pbd_practice_lesson_channel.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/practice/pbd_practice_lesson.h"
#include "Emu/System.h"

#include <chrono>
#include <string>
#include <utility>

using namespace pbd::practice;

namespace pbd::session_runtime
{
	// One look at the launcher's lesson: its command, carried out in the fight, and the state it is answered with.
	struct lesson_steps : practice_control_steps
	{
		lesson::channel& channel;
		session_clock::time_point now;
		const lesson_game& game;

		void publish_status()
		{
			const auto status = pbd::json::object_writer{}
			                        .string("schema", "pbd-practice-lesson-status-1")
			                        .boolean("captureAvailable", true)
			                        .string("generation", channel.generation)
			                        .integer("mode", game.mode)
			                        .boolean("inMatch", game.in_match)
			                        .boolean("paused", game.paused)
			                        .integer_array("characters", game.setup.characters)
			                        .integer("stage", game.setup.stage)
			                        .string("side", lesson_text(game.setup.side))
			                        .string("stance", lesson_text(game.setup.stance))
			                        .string("hitCondition", lesson_text(game.setup.hit_condition))
			                        .string("ack", channel.ack)
			                        .string("outcome", channel.outcome)
			                        .string("rejected", channel.rejected)
			                        .string("rejection", channel.rejection)
			                        .line();
			channel.publish(now, status);
		}

		void apply_command(lesson::command command)
		{
			channel.seen = command.id;
			const bool busy = channel.running() || (channel.capture.started && command.kind != "play");
			if (command.generation != channel.generation)
				channel.refuse(command.id, "stale_generation");
			else if (command.kind == "cancel")
			{
				channel.ack = command.id;
				channel.capture = {};
				channel.finish("complete");
			}
			else if (command.kind == "record_end")
				channel.end_capture(command.id);
			else if (busy)
				channel.refuse(command.id, "lesson_busy");
			else
				start(std::move(command));
		}

		void start(lesson::command command)
		{
			channel.ack = command.id;
			// Preparing sets the stance and the hit condition, so only the rest has to match the fight already.
			auto expected = game;
			if (command.kind == "prepare")
			{
				expected.setup.stance = command.setup.stance;
				expected.setup.hit_condition = command.setup.hit_condition;
			}
			const auto result = check_lesson(command.setup, expected);
			if (result != lesson_check::ready)
			{
				channel.outcome = lesson::refusal(result);
				return;
			}
			if (practice.dummy.state != dummy_state::idle)
			{
				channel.outcome = "lesson_busy";
				return;
			}
			channel.deadline = now + std::chrono::seconds(65);
			if (command.kind == "prepare")
				prepare(std::move(command));
			else if (command.kind == "play")
				play(std::move(command));
			else if (command.kind == "record_start")
			{
				channel.capture.begin(command.setup);
				channel.outcome = "complete";
			}
			else
			{
				// A lesson sets up its own situation, so the player's Restart Settings stay out of it.
				queue_reset(pbd::game_lifecycle::placement::centre, {});
				channel.reset = practice.restart.reset_request ? practice.restart.reset_request->request_id : 0;
				channel.outcome = channel.reset ? "resetting" : "not_ready";
			}
		}

		// The stance is the game's Dummy Action, and the hit condition its Counter Hit option.
		void prepare(lesson::command command)
		{
			auto options = game_values();
			if (!practice_memory || !options)
			{
				channel.outcome = "setup_unavailable";
				return;
			}
			using pbd::practice::native::option;
			const auto& setup = command.setup;
			(*options)[static_cast<u32>(option::action)] = setup.stance == lesson_stance::crouching ? dummy_action::crouching : dummy_action::standing;
			(*options)[static_cast<u32>(option::counter)] = setup.hit_condition == lesson_hit_condition::counter ? 1 : 0;
			// The lesson's stance and hit condition hold for all of it: no guard choice or random counter hit.
			practice.reactions.guard.choose(guard_option::game);
			practice.reactions.counter_hit.choose(false);
			auto& memory = *practice_memory;
			memory.restore = pack_game_options(*options);
			memory.restore_from = index;
			memory.restore_requested = memory.restore_queued = false;
			channel.preparing = std::move(command);
			channel.outcome = "preparing";
		}

		void play(lesson::command command)
		{
			channel.play.words = std::move(command.words);
			channel.play.port = command.port;
			channel.play.demonstration = command.port == lesson_play_port(command.setup.side, true);
			channel.play.position = 0;
			channel.play.pending = false;
			channel.outcome = "playing";
		}
	};
} // namespace pbd::session_runtime

void pbd::session_runtime::practice_control_steps::lesson_boundary()
{
	auto& channel = practice.lessons;
	const std::filesystem::path root = pbd::configuration::current().local_path("PBD_PRACTICE_LESSON_CHANNEL");
	if (root.empty())
	{
		channel = {};
		return;
	}
	const auto generation = fmt::format("%u-%u-%u", static_cast<u64>(Emu.GetEmulationIdentifier()), run.matches, run.match_start);
	if (channel.root != root || channel.generation != generation)
	{
		channel = {};
		channel.root = root;
		channel.generation = generation;
	}
	const auto now = session_clock::now();
	const auto game = read_lesson_game();
	channel.permitted = game.in_match && !game.paused && practice.native.screen == screen_none &&
	                    !practice.restart.reset_request && !practice.pause.requested && !practice.pause.resume_native && !practice.resume_settling();
	channel.play.observe(practice.frame_advanced);
	auto& capture = channel.capture;
	capture.check_setup(game);
	if (capture.active)
		capture.observe(practice.frame_advanced, practice.completed.words[capture.port], practice.completed.sides[capture.port]);
	if (channel.outcome == "playing" && !channel.play.active())
		channel.finish("complete");
	if (channel.running() && (now >= channel.deadline || !game.in_match))
		channel.finish("not_ready");
	if (channel.preparing && practice_memory && !practice_memory->restore && !game.paused &&
		!practice.resume_settling())
	{
		const auto result = check_lesson(channel.preparing->setup, game);
		channel.finish(result == lesson_check::ready ? "complete" : lesson::refusal(result));
	}
	lesson_steps steps{*this, channel, now, game};
	channel.poll(now, [&](lesson::command command)
		{
			steps.apply_command(std::move(command));
		});
	steps.publish_status();
}

pbd::practice::lesson_game pbd::session_runtime::practice_control_steps::read_lesson_game()
{
	const auto native = pbd::practice::native::inspect(true);
	lesson_game game;
	read_word(pbd::supported_game::game_mode_address, game.mode);
	game.in_match = run.in_match && native.practice && practice.native.pause_valid;
	game.paused = practice.native.paused || practice.menu.open || run.overlay.claim;
	game.setup.side = native.initiating == game_address::actor(1) ? lesson_side::right : lesson_side::left;
	read_word(pbd::supported_game::stage_address, game.setup.stage);
	if (practice_memory && practice_memory->tables)
		for (u32 logical = 0; logical < 2; ++logical)
		{
			const u32 player = lesson_play_port(game.setup.side, true);
			const u32 port = logical ? 1 - player : player;
			u32 row = umax;
			if (read_word(port ? game_address::selected_rows[1] : game_address::selected_rows[0], row) && row <= practice_store::max_character_row)
				game.setup.characters[logical] = practice_memory->tables->characters[row].character;
		}
	u32 action = umax, counter = umax;
	if (native.practice)
	{
		read_word(native.practice + game_address::practice_option::dummy_action, action);
		read_word(native.practice + game_address::practice_option::counter_hit, counter);
		if (practice.native.route.controlled)
			action = practice.native.route.action[0];
	}
	const bool crouches = action == dummy_action::crouching || action == dummy_action::crouching_guard;
	game.setup.stance = crouches ? lesson_stance::crouching : lesson_stance::standing;
	game.setup.hit_condition = counter == 1 ? lesson_hit_condition::counter : lesson_hit_condition::normal;
	game.in_match = game.in_match && action <= dummy_action::highest && counter <= 1;
	return game;
}
