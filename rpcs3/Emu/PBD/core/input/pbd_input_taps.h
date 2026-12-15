#pragma once

#include <array>
#include <cstdint>

// Short taps: a stick or hitbox button can go down and up within one frame, between two reads of the game's controller
// word.
namespace pbd::input_taps
{
	// Retaining two successive taps must not invent a simultaneous pair of opposite directions. Each axis remembers its
	// latest non-neutral report; an opposite pair actually present in that report remains a pair.
	class direction_history
	{
		std::uint16_t m_latest = 0;
		static constexpr std::array<std::uint16_t, 2> axes{0xa000, 0x5000};

	public:
		void sample(std::uint16_t word) noexcept
		{
			for (const auto axis : axes)
				if (word & axis)
					m_latest = static_cast<std::uint16_t>((m_latest & ~axis) | (word & axis));
		}
		std::uint16_t resolve(std::uint16_t word) const noexcept
		{
			for (const auto axis : axes)
				if ((word & axis) == axis && (m_latest & axis))
					word = static_cast<std::uint16_t>((word & ~axis) | (m_latest & axis));
			return word;
		}
	};

	// The readers of this PC's controller that each read it once per frame.
	enum class reader : unsigned
	{
		game,         // the game's read of the controller's port (cellPadGetData)
		replay,       // replay controls and a fighter taken in a replay (pbd_replay_pad_words)
		continuation, // a fighter taken from a replay round (pbd_direct_match)
		practice,     // Practice's menu, shortcuts and dummy recording
		count
	};

	// A button pressed since a reader's previous read reads as held once, so a tap inside one frame still counts.
	// Presses and releases are never delayed or stretched.
	class tap_buffer
	{
	public:
		// A tap waits this long at most (six frames). A reader that has not read for longer (the game paused, or not yet
		// reading the pads) does not get an old tap afterwards.
		static constexpr std::uint64_t hold_us = 100'000;

		// The controller's word as the host sees it now.
		void sample(std::uint16_t word, std::uint64_t now_us) noexcept
		{
			m_directions.sample(word);
			const auto pressed = static_cast<std::uint16_t>(word & ~m_level);
			for (unsigned bit = 0; bit < m_pressed_us.size(); ++bit)
				if (pressed >> bit & 1)
					m_pressed_us[bit] = now_us;
			for (auto& taps : m_taps)
				taps |= pressed;
			m_level = word;
		}

		// What the reader's read would return now, without taking its taps.
		std::uint16_t peek(reader from, std::uint64_t now_us) const noexcept
		{
			std::uint16_t word = m_level;
			const std::uint16_t taps = m_taps[static_cast<unsigned>(from)];
			for (unsigned bit = 0; bit < m_pressed_us.size(); ++bit)
				if ((taps >> bit & 1) && now_us - m_pressed_us[bit] <= hold_us)
					word |= static_cast<std::uint16_t>(1u << bit);
			return m_directions.resolve(word);
		}

		// The reader's read: the buttons held now and those pressed since its previous read.
		std::uint16_t read(reader from, std::uint64_t now_us) noexcept
		{
			const std::uint16_t word = peek(from, now_us);
			m_taps[static_cast<unsigned>(from)] = 0;
			return word;
		}

		std::uint16_t level() const noexcept
		{
			return m_level;
		}

	private:
		std::uint16_t m_level = 0;
		direction_history m_directions;
		std::array<std::uint16_t, static_cast<unsigned>(reader::count)> m_taps{};
		std::array<std::uint64_t, 16> m_pressed_us{};
	};

	// The stock input ring for one port. When the input thread writes twice between two game updates the older word is
	// never read; ring_reader adds every button pressed in slots written since its last read.
	class ring_reader
	{
	public:
		// The newest slots the input thread has finished; the 16th back may be the one it is writing.
		static constexpr std::uint32_t readable = 15;

		// words: the port's ring, read after the count `written`; newest: the word this read reports as held (the newest
		// slot's, or the word the game's read just returned).
		std::uint16_t read(const std::array<std::uint16_t, 16>& words, std::uint32_t written, std::uint16_t newest) noexcept
		{
			std::uint16_t pressed = 0;
			// A count that went back (the game restarted its input thread) or ran past the ring has no usable history.
			if (m_valid && written - m_written <= readable)
			{
				std::uint16_t previous = m_word;
				for (std::uint32_t slot = m_written; slot != written; ++slot)
				{
					m_directions.sample(words[slot & 15]);
					pressed |= static_cast<std::uint16_t>(words[slot & 15] & ~previous);
					previous = words[slot & 15];
				}
			}
			else
			{
				m_directions = {};
				m_directions.sample(newest);
			}
			m_valid = true;
			m_written = written;
			m_word = words[(written - 1) & 15];
			return m_directions.resolve(static_cast<std::uint16_t>(newest | pressed));
		}

	private:
		std::uint32_t m_written = 0;
		direction_history m_directions;
		std::uint16_t m_word = 0;
		bool m_valid = false;
	};
} // namespace pbd::input_taps
