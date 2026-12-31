#pragma once

#include "test_ppu.h"

#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/session/pbd_session_record_writer.h"
#include "Emu/System.h"
#include "util/vm.hpp"

#include <memory>

namespace pbd::test
{
	// A session with the real state of each of its parts and a main thread that never starts. It has no worker threads, and
	// configure() did not run. A test makes the boundary calls that the game's thread would make.
	struct session_fixture
	{
		replay_pacing::channel pacing;
		rollback_session runtime;
		std::unique_ptr<ppu_thread> owner;
		u32 pc = rollback_session::boundary_pc;

		session_fixture(const char* thread_name, const configuration::environment& settings)
		{
			Emu.SetTestMode();
			owner = make_ppu(thread_name);
			runtime.m_engine = std::make_unique<session_runtime::rollback_engine>(pacing, settings);
			runtime.m_spectator = std::make_unique<session_runtime::spectator_state>();
			runtime.m_playback = std::make_unique<session_runtime::replay_playback>();
			runtime.m_practice = std::make_unique<session_runtime::practice_state>();
			new_match();
		}
		~session_fixture()
		{
			release();
		}

		session_runtime::rollback_engine& engine() const
		{
			return *runtime.m_engine;
		}
		session_runtime::peer_match& match() const
		{
			return *runtime.m_match;
		}
		session_runtime::spectator_state& spectator() const
		{
			return *runtime.m_spectator;
		}
		session_runtime::replay_playback& playback() const
		{
			return *runtime.m_playback;
		}
		session_runtime::practice_state& practice() const
		{
			return *runtime.m_practice;
		}

		// The main thread's call at the game's frame boundary.
		session_runtime::boundary make_boundary() const
		{
			return {engine(), match(), playback(), practice(), spectator(), *owner, pc};
		}

		session_runtime::peer_match& new_match()
		{
			runtime.m_match = std::make_unique<session_runtime::peer_match>();
			return match();
		}

		// The session's own steps, which its workers and its set-up call.
		bool finalized() const
		{
			return runtime.m_finalized;
		}
		void initialize_pacing()
		{
			runtime.initialize_pacing();
		}
		void prepare_undo_capture(long host_page_bytes = utils::get_page_size())
		{
			runtime.prepare_undo_capture(host_page_bytes);
		}
		session_runtime::record_writer make_record_writer()
		{
			return runtime.make_record_writer();
		}
		void send_session_end(u32 reason)
		{
			runtime.send_session_end(reason);
		}

	protected:
		// Lets the parts go without the session's own ending, whose records and presentation a test does not have.
		void release()
		{
			runtime.m_finalized = true;
			runtime.m_practice.reset();
			runtime.m_playback.reset();
			runtime.m_spectator.reset();
			runtime.m_match.reset();
			runtime.m_engine.reset();
		}
	};
} // namespace pbd::test
