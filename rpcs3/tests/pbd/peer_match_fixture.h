#pragma once

#include "guest_memory.h"
#include "lobby_set_driver_model.h"
#include "session_fixture.h"

#include "Emu/PBD/core/peer/pbd_peer_message.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/emulator/display/pbd_present_identity.h"
#include "Emu/PBD/emulator/peer/pbd_peer_match.h"
#include "Emu/PBD/emulator/peer/pbd_peer_session.h"
#include "Emu/PBD/emulator/session/pbd_player_volume.h"
#include "Emu/Cell/lv2/sys_sync.h"
#include "Emu/IdManager.h"
#include "Emu/system_config.h"

#include <array>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <thread>

namespace pbd::test
{
	// The guest pages that hold the scene, the pending phase and the round call's counter.
	struct round_call_memory : guest_memory
	{
		static constexpr u32 scene = 0x1008f070, counter = 0x1008f0f0, pending = 0x10093230;

		round_call_memory() : guest_memory({0x10080000, 0x10090000}) {}
	};

	// The player's volume as a test found it, put back when the test ends: a session's end restores the volume it muted.
	struct restore_volume
	{
		int configured = static_cast<int>(g_cfg.audio.volume.get());
		int player;
		bool muted;

		restore_volume()
		{
			auto& state = pbd::player_volume::state();
			std::lock_guard lock(state.mutex);
			player = state.player;
			muted = state.muted;
		}
		~restore_volume()
		{
			auto& state = pbd::player_volume::state();
			std::lock_guard lock(state.mutex);
			state.player = player;
			state.muted = muted;
			g_cfg.audio.volume.set(configured);
		}
	};

	// A restore looks for the renderer and for the game's kernel mutex; a test's game has neither.
	struct no_kernel_objects
	{
		const u64 flip_base = frame_presentation::flip_base.load();
		no_kernel_objects()
		{
			g_fxo->reset();
			g_fxo->init<id_manager::id_map<lv2_obj>>();
		}
		~no_kernel_objects()
		{
			g_fxo->clear();
			frame_presentation::flip_base.store(flip_base);
		}
	};

	// A set against another PC, at its first boundary: its channel is in `directory`, and no transport runs. The other PC's
	// datagrams are what a test queues.
	struct peer_match_fixture : session_fixture
	{
		bool saved_window_close = session_mode::window_closed_by_player();

		explicit peer_match_fixture(const std::filesystem::path& directory,
			const configuration::environment& settings = configuration::current())
			: session_fixture("peer-match-test", settings)
		{
			auto& engine = this->engine();
			auto& match = this->match();
			engine.origin = session_runtime::session_clock::now();
			engine.rows.inputs.resize(2);
			engine.rows.extend(playback().match_replay.requested);
			engine.rows.peer_remote_arrival.fill(-1);
			match.peer.enabled = true;
			engine.session.enabled = true;
			match.peer.phase.delay_on = false;
			match.peer.link.auth.retire();
			match.peer.window_begin = 10;
			match.lobby.channel = std::make_unique<set_channel::channel>(directory, lobby_test_state::identity());
			match.lobby.set = std::make_unique<lobby_set::driver>(*match.lobby.channel,
				[](const std::vector<std::uint8_t>&)
				{
					return std::string(64, 'a');
				});
			engine.active.store(true);
			engine.callback.enter();
		}

		~peer_match_fixture()
		{
			engine().callback.release();
			match().peer.rx.stop.store(true);
			runtime = thread_state::finished;
			release();
			session_mode::detail::window.closed_by_player.store(saved_window_close);
		}

		std::jthread deadline()
		{
			// Bound a broken cancellation or recovery path without changing the production wait's clock or lease.
			return std::jthread([this](std::stop_token stop)
				{
					const auto until = session_runtime::session_clock::now() + std::chrono::seconds(2);
					while (!stop.stop_requested() && session_runtime::session_clock::now() < until)
						std::this_thread::sleep_for(std::chrono::milliseconds(1));
					if (!stop.stop_requested())
						owner->state += cpu_flag::exit;
				});
		}

		// One datagram from the other PC, queued as the receiver leaves it for the poll of boundary `at`.
		void queue_message(peer_message::input_message m, u32 at)
		{
			auto& peer = match().peer;
			m.role = 1 - peer.role;
			m.sync.session = peer.session;
			std::array<u8, peer_message::max_input_bytes> bytes;
			session_runtime::rx_packet packet;
			packet.arrival_us = 1'000 + at;
			packet.size = static_cast<u16>(peer_message::encode_input(m, bytes));
			std::memcpy(packet.bytes.data(), bytes.data(), packet.size);
			packet.source = peer.link.target.load();
			packet.auth_epoch = peer.link.auth.epoch();
			peer.rx.queue.push_back(packet);
		}

		// The poll of boundary `at`; false when a datagram ended the session.
		bool poll(u32 at)
		{
			make_boundary().peer().poll(at);
			return !match().peer.fault;
		}
	};
} // namespace pbd::test
