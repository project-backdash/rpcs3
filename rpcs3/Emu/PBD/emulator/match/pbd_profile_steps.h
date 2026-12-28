#pragma once

// A lobby set's PLAYER DATA, ranks and looks, as both PCs agreed them; a watcher shows what its set's players show.

#include "Emu/PBD/emulator/replay/pbd_direct_match_state.h"
#include "Emu/PBD/emulator/session/pbd_session_state.h"
#include "Emu/PBD/emulator/peer/pbd_peer_match.h"
#include "Emu/PBD/emulator/match/pbd_spectator_state.h"
#include "Emu/PBD/core/game/pbd_game_profile.h"
#include "Emu/PBD/core/match/pbd_player_plates.h"
#include "Emu/PBD/core/match/pbd_rank_stakes.h"
#include "Emu/PBD/core/match/pbd_set_commands.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"
#include "Emu/Memory/vm.h"

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace pbd::session_runtime
{
	struct profile_steps
	{
		struct services
		{
			bool (*read_word)(u32 address, u32& value);
			bool (*access)(u32 address, void* bytes, u32 size, bool write);
			decltype(pbd_session_log)& log;
		};
		const session_state& session;
		const pbd::direct_match& replay;
		lobby_state& lobby;
		const bool& peer_enabled;
		const std::unique_ptr<pbd::spectator::local_channel>& watched;
		services host{pbd::session_runtime::read_word,
			[](u32 address, void* bytes, u32 size, bool write)
			{
				return vm::try_access(address, bytes, size, write);
			},
			pbd_session_log};

		bool store_game_profiles(const std::array<std::string_view, 2>& names, const std::array<u32, 2>& ranks);
		bool store_game_records(const std::array<pbd::game_profile::record, 2>& records);
		std::array<std::optional<pbd::game_profile::record>, 2> shown_game_records();
		std::array<std::optional<u32>, 2> shown_game_ranks();
		pbd::player_plates::plan shown_friend_plates();
		std::array<std::optional<pbd::game_profile::record>, 2> agreed_game_records(std::optional<u32> segment);
		void write_game_profiles(u32 boundary, u32 scene, std::optional<u32> segment = std::nullopt);
		void write_custom_looks(u32 boundary, u32 scene);
		pbd::rank_stakes::game_values plan_rank_screens(const pbd::set_channel::command& command, bool next_set);
		void arm_rank_screens(const pbd::rank_stakes::game_values& values);
		void settle_rank_stakes(u32 segment);
		std::array<u32, 2> with_kept_promotions(std::array<u32, 2> ranks);
		void keep_promoted_ranks(u32 boundary);
	};
} // namespace pbd::session_runtime
