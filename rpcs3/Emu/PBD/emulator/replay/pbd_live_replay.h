#pragma once
#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include "util/types.hpp"
#include "Emu/PBD/core/game/pbd_game_profile.h"
#include "Emu/PBD/core/customs/pbd_custom_wire.h"
#include "Emu/PBD/core/practice/pbd_throw_break.h"

class ppu_thread;
namespace pbd::lobby_set
{
	struct sync_facts;
}

namespace pbd
{
	// Live semantic records, never a memory archive. Final packaging consumes these records, not an earlier game's trace.
	class live_replay
	{
		struct state;
		std::unique_ptr<state> data;

	public:
		struct player
		{
			std::string id, name;
		};
		// What the bars show now, left then right: the names, and the PLAYER DATA numbers, none for a side without a record.
		using names_source = std::function<std::array<std::string, 2>()>;
		using records_source = std::function<std::array<std::optional<pbd::game_profile::record>, 2>()>;
		using looks_source = std::function<pbd::custom_wire::pair()>;
		// The throw break setting from the owner's tick on, at a game or round start; nothing before the delay applies.
		using throw_break_source = std::function<std::optional<pbd::throw_break::lookahead_setting>(bool)>;
		live_replay() noexcept;
		~live_replay();
		static bool requested() noexcept;
		bool enabled() const noexcept;
		// The canonical game_start captured at the initializer, shared immutably with the local set channel.
		std::shared_ptr<const std::string> game_start_record(u64 generation) const noexcept;
		// Where each game's start takes the names, the PLAYER DATA numbers and the costumes it records, asked on the owner thread at
		// the initializer. Without them, a start records the names given to configure and neither numbers nor costumes.
		void record_player_names(names_source source) noexcept;
		void record_player_stats(records_source source) noexcept;
		void record_custom_looks(looks_source source) noexcept;
		// Where each game start and round start takes the rule's setting it records, asked on the owner thread at the initializer.
		// Without one, they record none.
		void record_throw_break(throw_break_source source) noexcept;
		bool configure(u64 generation, const std::filesystem::path& run, bool session, bool round_lifecycle,
			bool playback_or_practice, u32 seed, std::array<player, 2> players, bool checkpoint_source = false) noexcept;
		// Called only from the session's confirmed prefix. Non-executed alignment gaps do not become inputs.
		bool confirmed(u32 boundary, u32 segment, u32 counter, std::array<u16, 2> input,
			u32 scene, bool executed, const pbd::lobby_set::sync_facts& sync) noexcept;
		void observe_boundary(u32 boundary, u32 scene) noexcept;
		// Ends the current game's recording as incomplete; the next game start records again.
		void abandon_game(const char* reason) noexcept;
		// Ends recording for the rest of the session.
		void close_incomplete(const char* reason) noexcept;
		void drain(const char* reason) noexcept;
		static bool function_event(ppu_thread&, u32 address) noexcept;
	};
} // namespace pbd
