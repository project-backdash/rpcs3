#pragma once

#include <atomic>
#include <cstdint>

namespace pbd::practice::punish
{
	enum class label : std::uint8_t
	{
		none,
		counter,
		punish
	};

	// P1's completed Practice result. Zero hits means no combo counter, including on a single qualifying hit.
	struct indicators
	{
		label event = label::none;
		std::uint32_t hits = 0, damage = 0;
	};

	// The renderer accepts the complete local sheet first. A subsequent live Practice publication
	// transfers the text to the overlay. With no available replacement the ordinary game calls run.
	inline std::atomic<bool> font_ready{false}, replacing{false};

	// Return addresses of the two COUNTER calls and the combo block's format, digits and captions,
	// including the separate one-, two-, three- and four-digit branches. Leave other Attack Data alone.
	constexpr bool stock_indicator(std::uint64_t lr) noexcept
	{
		switch (lr)
		{
		case 0x2fa94:
		case 0x2faa8:
		case 0x2fc78:
		case 0x2fca8:
		case 0x2fcc4:
		case 0x2fce0:
		case 0x2fd14:
		case 0x2fd38:
		case 0x2fd44:
		case 0x2fd58:
		case 0x2fd6c:
		case 0x3006c:
		case 0x30090:
		case 0x300a0:
		case 0x300b0:
		case 0x3010c:
		case 0x3017c:
			return true;
		default: return false;
		}
	}

	inline constexpr bool enabled(std::uint32_t attack_data, bool frame_data) noexcept
	{
		return frame_data && (attack_data == 1 || attack_data == 2);
	}
} // namespace pbd::practice::punish
