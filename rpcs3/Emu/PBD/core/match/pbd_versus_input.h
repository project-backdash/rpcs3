#pragma once

#include <array>
#include <atomic>
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include <cstdint>

#include "Emu/PBD/core/input/pbd_controller_mapper.h"

// What offline play's Versus (Emu/PBD/emulator/match/pbd_versus.h) and the controller backend tell each other between the game's reads.
namespace pbd::versus::input
{
	// Versus writes its state from the game's frames; the controller backend writes each local
	// player's buttons from its polling thread. Each side reads the other's at its next frame or poll.
	// Low half: current level. High half: menu presses since the director last sampled this seat.
	class buttons
	{
		std::atomic<std::uint32_t> state{};

	public:
		void store(std::uint16_t level, std::memory_order order) noexcept
		{
			constexpr std::uint32_t mask = pad_bits::cross | pad_bits::up | pad_bits::down;
			auto old = state.load(std::memory_order_relaxed);
			for (;;)
			{
				const auto pressed = (level & ~old & mask) << 16;
				if (state.compare_exchange_weak(old, (old & 0xffff0000u) | pressed | level, order, std::memory_order_relaxed))
					return;
			}
		}
		std::uint16_t read(bool same_menu) noexcept
		{
			const auto sample = state.fetch_and(0xffffu, std::memory_order_acquire);
			return static_cast<std::uint16_t>(sample | (same_menu ? sample >> 16 : 0));
		}
	};

	struct exchange
	{
		std::atomic<bool> active{false};
		// Each local player's controller as its own buttons: the game word before the controller's layout, from every poll.
		std::array<buttons, 2> words{};
		// The Versus character select is up. There a controller's buttons pick and confirm as themselves (its layout gives
		// them actions only in a game), and Select asks which player the controller is.
		std::atomic<bool> select{false};
		// A player's Controller Setup is open: that controller's Select removes a button there and does not ask which player
		// it is.
		std::array<std::atomic<bool>, 2> panel{};
		// Counts each opening of the VS mode and each New Players choice. Each starts with both players free; the selects
		// between a set's games keep the players.
		std::atomic<std::uint32_t> opened{0};
	};
	namespace detail
	{
		inline exchange shared;
	}

	inline std::atomic<bool>& active() noexcept
	{
		return detail::shared.active;
	}
	inline std::array<buttons, 2>& words() noexcept
	{
		return detail::shared.words;
	}
	inline std::atomic<bool>& select() noexcept
	{
		return detail::shared.select;
	}
	inline std::array<std::atomic<bool>, 2>& panel() noexcept
	{
		return detail::shared.panel;
	}
	inline std::atomic<std::uint32_t>& opened() noexcept
	{
		return detail::shared.opened;
	}

	inline pbd::controllers::state home_as_start(pbd::controllers::state value)
	{
		using namespace pbd::controllers;
		if (value.buttons & bit(home))
			value.buttons = (value.buttons & ~bit(home)) | bit(pbd::controllers::start);
		return value;
	}

} // namespace pbd::versus::input
