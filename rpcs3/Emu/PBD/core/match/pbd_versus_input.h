#pragma once

#include <array>
#include <atomic>
#include <cstdint>

#include "Emu/PBD/core/input/pbd_controller_mapper.h"

// What offline play's Versus (Emu/PBD/emulator/match/pbd_versus.h) and the controller backend tell each other between the game's reads.
namespace pbd::versus::input
{
	// Versus writes its state from the game's frames; the controller backend writes each local
	// player's buttons from its polling thread. Each side reads the other's at its next frame or poll.
	struct exchange
	{
		std::atomic<bool> active{false};
		// Each local player's controller as its own buttons: the game word before the controller's layout, from every poll.
		std::array<std::atomic<std::uint16_t>, 2> words{};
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
	inline std::array<std::atomic<std::uint16_t>, 2>& words() noexcept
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
