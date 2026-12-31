#pragma once

#include "Emu/PBD/core/match/pbd_sync_facts.h"
#include "Emu/PBD/core/practice/pbd_throw_break.h"
#include "Emu/PBD/core/replay/pbd_replay_carry_types.h"
#include "Emu/PBD/core/replay/pbd_replay_difference.h"
#include "Emu/PBD/core/replay/pbd_replay_game_file.h"
#include "Emu/PBD/core/replay/pbd_replay_notices.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"
#include "Emu/PBD/emulator/replay/pbd_direct_match.h"
#include "Emu/PBD/emulator/replay/pbd_replay_native.h"
#include "Emu/PBD/emulator/replay/pbd_replay_restore.h"

#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

LOG_CHANNEL(pbd_replay_log, "PBD_REPLAY");

namespace pbd::direct_match_detail
{
	using pbd::json::json_value;
	using event_fields = std::vector<std::pair<std::string, json_value>>;
	extern std::atomic<pbd::direct_match*> active;
	const std::filesystem::path::value_type* game_path() noexcept;
	using pbd::replay_game_file::field;
	using pbd::replay_game_file::integer;
	using pbd::replay_restore::generators;
	using pbd::replay_restore::required_word;
	using pbd::replay_restore::store;
	using pbd::replay_restore::store_word;
} // namespace pbd::direct_match_detail

struct pbd::direct_match::state
{
	u64 generation = 0;
	u32 seed = 0, game = 0, prior = 0, ordinal = 0, pre_ordinal = 0, frame_counter = 0;
	u32 anchor = ~0u, producer_calls = 0, initializer_calls = 0;
	u32 first_battle_input = 0;
	std::array<u32, 2> final_score{};
	u32 recorded_input_counter = 0, recorded_mob_batches = 0;
	u32 input_clock_differences = 0;
	bool recorded_input_context = false;
	bool preserve_ambient = false;
	pbd::replay_native::choices choices;
	bool allow_jinpachi = true;
	std::array<u8, 13> options{};
	std::array<u8, 1> rounds_option{};
	std::array<u8, 44> rules{};
	std::array<u32, 2> handicaps{};
	pbd::replay_carry::game_values carry_values;
	std::unique_ptr<pbd::direct_match_detail::generators> before_styles, before_match;
	struct input
	{
		u32 segment = 0, counter = 0;
		std::array<u16, 2> words{};
	};
	std::vector<input> inputs;
	std::vector<pbd::lobby_set::sync_facts> sync;
	// The first input of each round whose bit is set in captured_round_mask.
	std::array<u32, 32> round_starts{};
	std::atomic<u32> captured_round_mask{0};
	std::atomic<u32> logical_position{0};
	std::atomic<pbd::replay_continuation> continuation{pbd::replay_continuation::recorded};
	bool started = false, handoff_seen = false, redirected = false, failed = false, battle_seen = false;
	bool external_inputs = false;
	// A misaligned frame ends a replay. It plays on through any other hash difference and through another final score, which are
	// noted. PBD_REPLAY_EXACT=1 holds every hash.
	bool exact_hashes = false, hash_difference_noted = false, missing_sync_noted = false;
	std::array<std::string, 2> player_names;
	std::array<u32, 2> player_ranks{};
	std::array<pbd::game_profile::record, 2> player_records{};
	pbd::custom_wire::pair player_looks;
	std::optional<pbd::rank_stakes::game_values> rank_screens;
	std::optional<pbd::replay_notices::placements> placements;
	// The throw break rule as the recording ran it: the game start's setting, then each recorded round's from its first
	// input. Only the game start's for a watched game, whose inputs come from the stream.
	pbd::throw_break::lookahead_rounds throw_break;
	std::chrono::steady_clock::time_point accepted;
	// The rate and the frame limit the load replaced (rate 0: no load runs).
	u32 loading_vblank = 0, loading_limit = 0;
	static constexpr u32 loading_rate = 600;
	void begin_loading() noexcept;
	void finish_loading() noexcept;
	~state();
	void write_event(const char* name, const char* dependency, direct_match_detail::event_fields details);

	// Even the observations and JSON fields belong to the log. Losing them cannot refuse a recorded input.
	template <typename Build, typename... Args>
	void event(const char* name, const char* dependency, Build build, const Args&... args) noexcept
	{
		if (!(*dependency ? pbd_replay_log.error : pbd_replay_log.notice))
			return;
		try
		{
			write_event(name, dependency, build(args...));
		}
		catch (...)
		{
			// Preserve the replay decision, including an actual refusal.
		}
	}
	void event(const char* name) noexcept
	{
		event(name, "", []
			{
				return direct_match_detail::event_fields{};
			});
	}
	struct owner_run
	{
		state& replay;
		ppu_thread& owner;
		pbd::replay_native::owner_guard owner_check;
		owner_run(state& replay, ppu_thread& owner) noexcept
			: replay(replay), owner(owner), owner_check(owner)
		{
		}
		~owner_run() noexcept;
	};
	pbd::replay_game_file::round_position round_at(usz offset) const;
	bool refuse(const char* dependency);
	void capture_round_start(u32 kind) noexcept;
	std::string load_capsule(const pbd::direct_match_detail::json_value& cap);
	void publish_notices(u32 scene, usz offset, const session_runtime::match_pass& view);

	// pbd_direct_match_carry.cpp: the values the recording carried into the game.
	bool apply_actor_terms(ppu_thread& owner);
	bool apply_reaction_result(ppu_thread& owner);
	bool apply_retained_terms(ppu_thread& owner);
	bool apply_hit_contacts(ppu_thread& owner);
	bool apply_bone_segments(ppu_thread& owner);
	bool apply_reaction_conditions(ppu_thread& owner);
	bool apply_actor_reactions(ppu_thread& owner);
	bool apply_descriptor_flag(ppu_thread& owner);
	bool apply_actor_records(ppu_thread& owner);
	bool apply_actor_carry(ppu_thread& owner);
	bool carry(ppu_thread& owner, u32 value);

	// The recorded game's entry, in this order: the fighters' styles are drawn, the loaded models go to the battle, and the
	// match starts.
	bool start_styles(ppu_thread& owner);
	bool hand_over_resources(ppu_thread& owner);
	bool enter_match(ppu_thread& owner);
	void log_difference(const char* name, const char* refusal, const pbd::replay_difference::difference& found, usz offset, u32 scene,
		u32 counter, const std::array<u64, 3>& combat);
	bool check_final_score();
};
