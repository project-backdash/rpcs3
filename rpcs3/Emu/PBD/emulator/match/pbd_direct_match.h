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
namespace pbd::test
{
	struct practice_moment_fixture;
}
enum class pbd_replay_continuation : u8
{
	recorded,
	take_left,
	take_right
};
struct pbd_replay_cursor
{
	u64 generation = 0;
	u32 anchor = ~0u, input_base = 0, position = 0;
	pbd_replay_continuation continuation = pbd_replay_continuation::recorded;
	bool valid = false, battle_seen = false;
};
struct pbd_replay_round_result
{
	// Reconstructed acknowledges native initialization and the first resumed sync check; picture/sound readiness is separate.
	enum class status : u8
	{
		none,
		queued,
		reconstructed,
		unavailable,
		refused
	};
	status state = status::none;
	u64 generation = 0, native_call_ns = 0;
	u32 request_id = 0, round = 0, native_round = 0, input_offset = 0;
	std::array<u16, 2> score{};
	pbd_replay_continuation continuation = pbd_replay_continuation::recorded;
	const char* dependency = ""; // Engine-owned literal, valid for this binary's lifetime.
};
// One independently recorded game, entered through the stock match loader without menu input.
class pbd_direct_match
{
	friend struct pbd::test::practice_moment_fixture;
	struct state;
	std::unique_ptr<state> data;
	void poll_round_request_file() noexcept;

public:
	pbd_direct_match() noexcept;
	~pbd_direct_match();
	static bool requested() noexcept;
	bool enabled() const noexcept
	{
		return !!data;
	}
	bool configure(u64 generation, bool isolated, u32 seed) noexcept;
	// An isolated live watcher uses the same stock initializer, then takes its inputs from the spectator channel.
	bool configure_capsule_start(u64 generation, bool isolated, u32 seed, u32 source_game, std::string_view capsule, bool preserve_ambient = false) noexcept;
	bool live_inputs() const noexcept;
	u32 start_boundary() const noexcept;
	bool configure_file(u64 generation, bool isolated, u32 seed, const std::filesystem::path& file,
		std::string_view expected_sha256) noexcept;
	bool start(ppu_thread& owner, u32 boundary) noexcept;
	// Requests are consumed at the next owned frame boundary. Callers keep this runtime alive while using its engine.
	u32 captured_rounds() const noexcept;
	std::optional<u32> round_frame(u32 round) const noexcept;
	bool request_round(u64 generation, u32 round, u32 request_id = 0,
		pbd_replay_continuation continuation = pbd_replay_continuation::recorded) noexcept;
	bool set_continuation(u64 generation, pbd_replay_continuation continuation) noexcept;
	bool verify_sync(u32 boundary, u32 segment, u32 scene, u32 counter, u32 mask,
		const std::array<u64, 3>& combat, bool verified, const std::function<void()>& before_refusal) noexcept;
	void stop_round_request() noexcept;
	// The owner-local flag reports a reconstruction in this call, independently of asynchronous result readers.
	bool round_boundary(ppu_thread& owner, u32 boundary, bool* reconstructed = nullptr) noexcept;
	u32 position() const noexcept;
	u32 recorded_frame(u32 boundary) const noexcept;
	u32 recorded_round(u32 boundary) const noexcept;
	// The recorded game's input count: position() reaches it when the recording runs out.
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
	pbd_replay_cursor capture_cursor() const noexcept;
	bool can_restore_cursor(const pbd_replay_cursor& cursor) const noexcept;
	bool restore_cursor(const pbd_replay_cursor& cursor) noexcept;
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
		bool recorded_only = false) noexcept;
};
