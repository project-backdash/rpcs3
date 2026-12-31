#pragma once

#include "guest_memory.h"
#include "pbd_test_directory.h"
#include "session_fixture.h"

#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/session/pbd_supported_title.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/emulator/replay/pbd_direct_match_state.h"
#include "Emu/System.h"
#include "Utilities/File.h"

#include <memory>
#include <string>

namespace pbd::test
{
	// The process passes for the supported game while this lives.
	struct supported_game_identity
	{
		const pbd::executables::profile* previous = supported_title::loaded();
		std::string title = Emu.GetTitleID(), hash = Emu.GetExecutableHash();

		supported_game_identity()
		{
			const_cast<std::string&>(Emu.GetTitleID()) = supported_game::title_id;
			supported_title::note_boot(&pbd::executables::retail);
			Emu.SetExecutableHash(supported_game::executable_hash);
		}
		~supported_game_identity()
		{
			const_cast<std::string&>(Emu.GetTitleID()) = title;
			supported_title::note_boot(previous);
			Emu.SetExecutableHash(hash);
		}
	};

	// A session of this PC alone, in its first fight. The guest pages that a fight's checkpoint copies are there, so that a
	// test takes and restores one as the game's thread does.
	struct local_fight_fixture : guest_memory, session_fixture
	{
		bool saved_anchor_live = g_pbd_takeover_anchor_live.load();
		const temporary_directory directory;

		local_fight_fixture()
			: guest_memory({0x10080000, 0x10090000, 0x104c0000, 0x10740000}), session_fixture("local-fight-test", configuration::current())
		{
			auto& engine = this->engine();
			auto& replay = playback().replay;
			engine.session.enabled = engine.session.in_match = true;
			engine.session.matches = 1;
			practice().enabled = replay.takeover_fast = true;
			// Only diagnostic metadata uses this stream; the checkpoint bytes remain in memory.
			check(replay.control_file.open(env::to_utf8(directory.path / "control.jsonl"), fs::write_new + fs::isfile));
			engine.checkpoint.pages.start({0x1008e000, 0x1008f000, 0x10090000, 0x10091000, 0x104cc000, 0x10749000}, 0);
			engine.checkpoint.memory.build(engine.checkpoint.pages.addresses());
		}
		~local_fight_fixture()
		{
			// The replay closes its file before the directory goes.
			release();
			g_pbd_takeover_anchor_live.store(saved_anchor_live);
		}

		// The recorded game that the session plays, which a test fills in.
		auto& start_recorded_game() const
		{
			auto& data = engine().direct_match.data;
			data = std::make_unique<direct_match::state>();
			return *data;
		}

		// The tests that need what this fixture may see as a friend. PBD_TEST_IN defines them.
		template <typename Test>
		static void body();
	};
} // namespace pbd::test
