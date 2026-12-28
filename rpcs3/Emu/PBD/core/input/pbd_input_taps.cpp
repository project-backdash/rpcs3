#include "Emu/PBD/core/input/pbd_input_taps.h"

namespace pbd::input_taps
{
	void direction_history::sample(std::uint16_t word) noexcept
	{
		for (const auto axis : axes)
			if (word & axis)
				m_latest = static_cast<std::uint16_t>((m_latest & ~axis) | (word & axis));
	}

	std::uint16_t direction_history::resolve(std::uint16_t word) const noexcept
	{
		for (const auto axis : axes)
			if ((word & axis) == axis && (m_latest & axis))
				word = static_cast<std::uint16_t>((word & ~axis) | (m_latest & axis));
		return word;
	}

	void tap_buffer::sample(std::uint16_t word, std::uint64_t now_us) noexcept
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

	std::uint16_t tap_buffer::peek(reader from, std::uint64_t now_us) const noexcept
	{
		std::uint16_t word = m_level;
		const std::uint16_t taps = m_taps[static_cast<unsigned>(from)];
		for (unsigned bit = 0; bit < m_pressed_us.size(); ++bit)
			if ((taps >> bit & 1) && now_us - m_pressed_us[bit] <= hold_us)
				word |= static_cast<std::uint16_t>(1u << bit);
		return m_directions.resolve(word);
	}

	std::uint16_t tap_buffer::read(reader from, std::uint64_t now_us) noexcept
	{
		const std::uint16_t word = peek(from, now_us);
		m_taps[static_cast<unsigned>(from)] = 0;
		return word;
	}

	std::uint16_t ring_reader::read(const std::array<std::uint16_t, 16>& words, std::uint32_t written, std::uint16_t newest) noexcept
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
} // namespace pbd::input_taps
