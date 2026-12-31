#pragma once
#include "Emu/PBD/core/customs/pbd_custom_wire.h"
#include "util/types.hpp"
#include "Emu/PBD/core/match/pbd_rank_stakes.h"
#include "Emu/PBD/core/practice/pbd_throw_break.h"
#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

class ppu_thread;
namespace pbd::session_runtime
{
	class match_pass;
}
namespace pbd::test
{
	struct local_fight_fixture;
}
namespace pbd
{
	enum class replay_continuation : u8
	{
		recorded,
		take_left,
		take_right
	};
	struct replay_cursor
	{
		u64 generation = 0;
		u32 anchor = ~0u, position = 0;
		replay_continuation continuation = replay_continuation::recorded;
		bool valid = false, battle_seen = false;
	};
	// One independently recorded game, entered through the stock match loader without menu input.
	class direct_match
	{
		friend struct pbd::test::local_fight_fixture;
		struct state;
		std::unique_ptr<state> data;
		std::array<char, 65> m_refusal{};
		bool refuse_start(std::string_view reason) noexcept;
		bool take_game(std::unique_ptr<state> game);
		void give_game_back() noexcept;

	public:
		direct_match() noexcept;
		~direct_match();
		static bool requested() noexcept;
		bool enabled() const noexcept
		{
			return !!data;
		}
		bool configure(u64 generation, bool isolated, u32 seed) noexcept;
		// An isolated live watcher uses the same stock initializer, then takes its inputs from the spectator channel.
		bool configure_capsule_start(
			u64 generation, bool isolated, u32 seed, u32 source_game, std::string_view capsule, bool preserve_ambient = false) noexcept;
		bool live_inputs() const noexcept;
		u32 start_boundary() const noexcept;
		bool configure_file(u64 generation, bool isolated, u32 seed, const std::filesystem::path& file,
			std::string_view expected_sha256) noexcept;
		// Why the last configure call refused its game, as a code for the launcher; empty when none did.
		const char* refusal() const noexcept
		{
			return m_refusal.data();
		}
		bool start(ppu_thread& owner, u32 boundary) noexcept;
		// The rounds whose start is known, one bit each, and the fight frame a round starts at.
		u32 captured_rounds() const noexcept;
		std::optional<u32> round_frame(u32 round) const noexcept;
		bool can_take(u64 generation) const noexcept;
		bool set_continuation(u64 generation, replay_continuation continuation) noexcept;
		bool verify_sync(u32 boundary, u32 segment, u32 scene, u32 counter, u32 mask,
			const std::array<u64, 3>& combat, bool verified, const std::function<void()>& before_refusal) noexcept;
		u32 position() const noexcept;
		u32 recorded_frame(u32 boundary) const noexcept;
		u32 recorded_round(u32 boundary) const noexcept;
		// Number of recorded inputs. The last sampled position is count minus one. Playback reports its end separately.
		u32 input_count() const noexcept;
		// The players' names the recorded file saved, left and right, which the replayed game
		// draws under the life bars; empty without a file, and for a live watcher's start, whose names come from the launcher.
		const std::array<std::string, 2>& player_names() const noexcept;
		std::array<u32, 2> player_ranks() const noexcept;
		// The PLAYER DATA numbers the recorded game's bars showed, left and right, from its start; zeros when it names none.
		std::array<pbd::game_profile::record, 2> player_records() const noexcept;
		pbd::custom_wire::pair player_looks() const noexcept;
		// The values the recorded game's Ranked screens were written with, from its start;
		// none without a file or when the recording names none.
		std::optional<pbd::rank_stakes::game_values> rank_screens() const noexcept;
		// The throw break setting as the recording ran it at `boundary`, L 0 for a side Take Control gave this PC, and the
		// recorded word.
		pbd::throw_break::lookahead_setting throw_break_setting(u32 boundary) const noexcept;
		std::optional<u16> recorded_word(u32 boundary, u32 port) const noexcept;
		// Whether the replay plays its recording: no side is taken.
		bool follows_recording() const noexcept;
		// Whether the recording reads ahead anywhere.
		bool throw_break_recorded() const noexcept;
		// The stock match initializer has entered the recorded game (direct_match_requested, where the launcher shows the
		// game). Read on the owner thread, which sets it in function_event.
		bool begun() const noexcept;
		// Whether the recording still decides what the game loads: always in a saved replay, which is one game. A spectator's
		// set goes on as its players' games do once the first game has begun. Read on the owner thread, as begun() is.
		bool owns_game() const noexcept;
		// Owner-thread host state kept alongside an in-memory guest checkpoint; never serialized to a replay file.
		replay_cursor capture_cursor() const noexcept;
		bool can_restore_cursor(const replay_cursor& cursor) const noexcept;
		bool restore_cursor(const replay_cursor& cursor) noexcept;
		static bool function_event(ppu_thread& owner, u32 address) noexcept;
		enum class sample_result
		{
			waiting,
			input,
			ended,
			refused
		};
		// The restore bridge re-executes its recorded boundary before the taken controller becomes live.
		sample_result sample(u32 boundary, u32 scene, u32 counter, std::array<u16, 2>& input, u32& segment,
			const session_runtime::match_pass& view, bool recorded_only = false, std::optional<u16> viewer = {}) noexcept;

		static u16 continuation_word(std::optional<u16> viewer, auto read_pad) noexcept
		{
			return viewer ? *viewer : read_pad();
		}
	};
} // namespace pbd
