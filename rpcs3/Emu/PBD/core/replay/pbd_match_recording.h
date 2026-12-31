#pragma once

#include <array>
#include <cstdint>
#include <optional>

// Exact replay offsets come from verified native phase observations. Host frame counts and intro-duration estimates cannot
// identify a restorable round-call boundary, so an unknown or skipped phase closes publication instead of guessing an offset.
namespace pbd::match_recording
{
	using u32 = std::uint32_t;

	// The launcher asks for the match replay recording (PBD_MATCH_REPLAY_RECORD=1).
	bool replay_recording_requested() noexcept;
	inline constexpr u32 max_ticks = 216000;
	inline constexpr u32 max_rounds = 255;

	enum class phase : std::uint8_t
	{
		loading,
		vs,
		character_intro,
		round_intro,
		fight,
		round_result,
		match_end
	};
	enum class winner : std::uint8_t
	{
		none,
		left,
		right,
		draw
	};
	enum class kind : std::uint8_t
	{
		clean_start,
		vs,
		intro,
		round_start,
		round_fight,
		round_end,
		match_end
	};
	enum class refusal : std::uint8_t
	{
		none,
		clean_load_missing,
		not_active,
		phase_unverified,
		boundary_order,
		boundary_limit,
		presentation_order,
		round_order,
		round_limit,
		result_unverified,
		score_invalid,
		outcome_invalid,
	};

	struct classified_phase
	{
		phase value = phase::loading;
		bool verified = false;
	};

	// The game copies the pending phase word to the current one before it runs the update. Reading pending at the
	// pre-tick point identifies the update about to execute; current and the completed-update counters are one update late.
	classified_phase classify(u32 scene, u32 pending, bool round_closed, bool match_decided = false) noexcept;

	struct event
	{
		kind type{};
		u32 match = 0, round = 0, boundary = 0;
		u32 counter = 0, score_left = 0, score_right = 0;
		winner outcome = winner::none;
	};
	struct events
	{
		std::array<event, 3> values{};
		u32 count = 0;
		refusal refused = refusal::none;
	};
	struct observation
	{
		// The exact first-dispatch boundary. A battle sample keeps its native words until confirmation.
		u32 boundary = 0;
		phase native_phase = phase::loading;
		bool phase_verified = false;
		bool reexecution = false;
		bool result_verified = false;
		u32 score_left = 0, score_right = 0;
		winner outcome = winner::none;
		std::uint8_t battle_scene = 0, pending = 0;

		// The winner bytes can be absent even though both score words were read.
		bool score_only = false;
		void missing_winner() noexcept
		{
			score_only = result_verified;
			result_verified = false;
		}

		void battle(u32 scene, u32 word) noexcept;
	};

	class lifecycle
	{
		u32 m_match = 0, m_origin = 0, m_last_boundary = 0, m_round = 0, m_last_fight = 0;
		u32 m_score_left = 0, m_score_right = 0, m_rounds_to_win = 0;
		phase m_phase = phase::loading;
		bool m_observed = false, m_active = false, m_complete = false, m_vs = false, m_intro = false;
		bool m_round_open = false, m_round_fighting = false, m_round_lost = false;
		// Closed rounds whose counts have not been read yet, and the last of them for its row.
		u32 m_unscored = 0, m_unscored_round = 0, m_unscored_boundary = 0;
		refusal m_refusal = refusal::none;

		events reject(refusal reason) noexcept;
		void emit(events& output, kind type, u32 boundary, winner outcome = winner::none) const noexcept;
		refusal observe_vs(events& output, const observation& o) noexcept;
		refusal observe_character_intro(events& output, const observation& o) noexcept;
		refusal observe_round_intro(events& output, const observation& o) noexcept;
		refusal observe_fight(events& output, const observation& o) noexcept;
		refusal score_rounds(events& output, const observation& o) noexcept;
		refusal observe_round_result(events& output, const observation& o) noexcept;
		refusal observe_match_end(events& output, const observation& o) noexcept;
		refusal observe_phase(events& output, const observation& o) noexcept;

	public:
		bool active() const noexcept
		{
			return m_active;
		}
		bool complete() const noexcept
		{
			return m_complete;
		}
		refusal refused() const noexcept
		{
			return m_refusal;
		}
		bool round_closed() const noexcept
		{
			return m_round && !m_round_open;
		}
		bool match_decided() const noexcept
		{
			return round_closed() && (m_score_left == m_rounds_to_win || m_score_right == m_rounds_to_win);
		}
		// For classify(): the game may leave a decided match before its last round's counts could be read.
		bool may_be_decided() const noexcept
		{
			return match_decided() || (round_closed() && m_unscored);
		}
		// A round passed whose own end row could not be told apart from the next one's.
		bool round_lost() const noexcept
		{
			return m_round_lost;
		}
		std::optional<std::array<u32, 2>> round_wins() const noexcept
		{
			if (!m_active || !m_round || m_unscored || match_decided())
				return {};
			return std::array{m_score_left, m_score_right};
		}
		u32 rounds_to_win() const noexcept
		{
			return m_rounds_to_win;
		}

		events begin(u32 match, u32 boundary, u32 counter, u32 rounds_to_win, bool clean_loaded) noexcept;
		observation resolve(observation o) const noexcept;
		events observe(const observation& o) noexcept;
	};
} // namespace pbd::match_recording
