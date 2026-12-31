#pragma once

#include "Emu/PBD/core/practice/pbd_movement_transitions.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace pbd::practice::movement
{
	// The move-table entry a fighter's move word addresses, or nothing; trusted only through rest_learner.
	inline constexpr std::uint32_t max_move_entries = 8192;
	std::optional<std::uint32_t> move_index(std::uint32_t table, std::uint32_t count, std::uint32_t entry) noexcept;

	// Which entries are the dummy's resting stance: held rest_learn_frames on a neutral word, with at least a quarter
	// of the most-held entry's frames.
	inline constexpr std::uint32_t rest_learn_frames = 45;
	// Who drove a frame the learner observes. Port frames teach stances; frames the game held teach without
	// strengthening; unknown frames only count toward settled().
	enum class teacher : std::uint8_t
	{
		none,
		port,
		game
	};
	struct rest_learner
	{
		static constexpr std::size_t capacity = 4, move_capacity = 16;
		struct entry
		{
			std::uint32_t move = 0, frames = 0;
		};
		std::array<entry, capacity> entries{};
		std::size_t count = 0;
		std::optional<std::uint32_t> last;
		std::uint32_t still = 0;
		// The entry the dummy last read as resting on outside a hit (resting()), and the one the stock Dummy Action last
		// held it still on.
		std::optional<std::uint32_t> stance, held;
		// Entries seen ending into the main stance (newest replaces the oldest when full).
		std::array<std::uint32_t, move_capacity> moves{};
		std::size_t move_count = 0, move_next = 0;
		// The moveset the entries belong to; a new character or costume starts the learning again.
		std::uint64_t identity = 0;

		void reset(std::uint64_t id) noexcept;
		bool learned() const noexcept
		{
			return count != 0;
		}

		bool is_move(std::uint32_t move) const noexcept
		{
			return std::find(moves.begin(), moves.begin() + move_count, move) != moves.begin() + move_count;
		}
		// The most-held learned entry: standing.
		std::optional<std::uint32_t> main_stance() const noexcept;
		void mark_move(std::uint32_t move) noexcept;
		// No entry index reaches this value (max_move_entries), so it marks a freed slot.
		void unmark_move(std::uint32_t move) noexcept
		{
			std::replace(moves.begin(), moves.begin() + move_count, move, 0xffffffffu);
		}

		// One frame that really ran: the dummy's move entry after it (nothing: unreadable), whether its word was neutral (a frame
		// the game drove is), and who drove it. Returns true when an entry becomes a resting stance for the first time.
		bool observe(std::optional<std::uint32_t> move, bool neutral, teacher by = teacher::port) noexcept;
		bool at_rest(std::uint32_t move) const noexcept;

		// The dummy has stayed on `move` with a neutral word for rest_learn_frames up to now. The gates accept this as rest
		// too, so a stance not yet counted (a second idle, a stance a take ends in) costs rest_learn_frames, not the cap.
		bool settled(std::uint32_t move) const noexcept
		{
			return last == move && still >= rest_learn_frames && !is_move(move);
		}

		// The rest reading for the dummy's current entry; while hurt only a learned or game-held stance counts.
		bool resting(std::uint32_t move, bool hurt) noexcept;
	};

	// Readable text for the capture files. Directions are move notation for a fighter on `side` (f is toward the opponent,
	// n is neutral); buttons are the game's after the button map (1 to 4 are the attack buttons).
	std::string direction_text(std::uint16_t word, screen_side side);
	std::string button_text(std::uint16_t word);
	std::string word_hex(std::uint16_t word);
	const char* side_text(std::optional<screen_side> side) noexcept;

	// One row of practice-inputs.jsonl: the word a port gave the game from game frame `frame` on. When the side is unknown
	// the directions are written for `assumed` (P1 on the left, the dummy on the right, as at round start).
	std::string input_row(std::uint64_t frame, std::uint64_t boundary, std::uint32_t port, std::uint16_t word,
		std::optional<screen_side> side, screen_side assumed);

	// A take as run-length steps, the readable part of a saved sequence: [{"frames":3,"word":"0x4000","dirs":"d","buttons":""},...]
	std::string steps_json(std::span<const std::uint16_t> take, screen_side side);

	// Character-table rows (the game's table of character and costume variant; P2's row is the dummy's) for the three
	// characters supported by the wavedash preset, two rows each: 0x22-0x23, 0x24-0x25 and 0x44-0x45.
	inline constexpr bool wavedash_character(std::uint32_t row) noexcept
	{
		return (row >= 0x22 && row <= 0x25) || row == 0x44 || row == 0x45;
	}
} // namespace pbd::practice::movement
