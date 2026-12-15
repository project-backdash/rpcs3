#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/practice/pbd_practice_lesson_channel.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

namespace lesson = pbd::practice::lesson;
using namespace pbd::practice;
#include "pbd_practice_lesson_steps.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

void pbd::session_runtime::practice_control_steps::lesson_boundary()
{
	namespace lesson = pbd::practice::lesson;
	using namespace pbd::practice;
	auto& channel = practice.lessons;
	const std::filesystem::path root = pbd::configuration::current().local_path("PBD_PRACTICE_LESSON_CHANNEL");
	if (root.empty())
	{
		channel = {};
		return;
	}
	const auto generation = fmt::format("%u-%u-%u", static_cast<u64>(Emu.GetEmulationIdentifier()), engine.session.matches, engine.session.match_start);
	if (channel.root != root || channel.generation != generation)
	{
		channel = {};
		channel.root = root;
		channel.generation = generation;
	}
	const auto now = session_clock::now();
	const auto game = read_lesson_game();
	channel.permitted = game.in_match && !game.paused && practice.native.screen == 0 &&
	                    !practice.restart.reset_request && !practice.pause.requested && !practice.pause.resume_native && !practice.resume_settling();
	channel.play.observe(practice.frame_advanced);
	channel.capture.check_setup(game);
	if (channel.capture.active)
	{
		channel.capture.observe(practice.frame_advanced, practice.history_words[channel.capture.port],
			practice.history_sides[channel.capture.port]);
	}
	if (channel.outcome == "playing" && !channel.play.active())
		channel.finish("complete");
	if ((channel.preparing || channel.play.active() || channel.reset) && now >= channel.deadline)
		channel.finish("not_ready");
	if (!game.in_match && (channel.preparing || channel.play.active() || channel.reset))
		channel.finish("not_ready");
	if (channel.preparing && practice_memory && !practice_memory->restore && !game.paused &&
		!practice.resume_settling())
	{
		const auto result = check_lesson(channel.preparing->setup, game);
		channel.finish(result == lesson_check::ready ? "complete" : lesson::refusal(result));
	}
	lesson_steps steps{*this, channel, generation, now, game};
	channel.poll(now, [&](lesson::command command)
		{
			steps.apply_command(std::move(command));
		});
	steps.publish_status();
}

pbd::practice::lesson_game pbd::session_runtime::practice_control_steps::read_lesson_game()
{
	using namespace pbd::practice;
	const auto native = pbd::practice::native::inspect(true);
	lesson_game game;
	read_word(pbd::supported_game::game_mode_address, game.mode);
	game.in_match = engine.session.in_match && native.practice && practice.native.pause_valid;
	game.paused = practice.native.paused || practice.menu.open || engine.game_overlay.claim;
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
		read_word(native.practice + 0x6c, action);
		read_word(native.practice + 0x30, counter);
		if (practice.native.route.controlled)
			action = practice.native.route.action[0];
	}
	game.setup.stance = action == 2 || action == 3 ? lesson_stance::crouching : lesson_stance::standing;
	game.setup.hit_condition = counter == 1 ? lesson_hit_condition::counter : lesson_hit_condition::normal;
	game.in_match = game.in_match && action <= 10 && counter <= 1;

	return game;
}
