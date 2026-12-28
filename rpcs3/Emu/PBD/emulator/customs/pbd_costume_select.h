#pragma once

#include "Emu/PBD/emulator/match/pbd_hidden_selection.h"
#include "Emu/PBD/core/customs/pbd_custom_look.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <vector>

// The local costume row produces stock confirm buttons. It owns no game cursor, costume, random generator or save.
namespace pbd::costume_select
{
	using u16 = std::uint16_t;
	using u32 = std::uint32_t;
	using pad_bits::circle, pad_bits::cross, pad_bits::l1, pad_bits::left, pad_bits::r1;
	using pad_bits::right, pad_bits::square, pad_bits::start, pad_bits::triangle;
	inline constexpr u32 custom_slots = 10;

	// Practice moves one physical pad from the player to the dummy and then the stage. A confirmation belongs only to
	// the choice that emitted it; every later read is neutral until that physical press has been released.
	class confirm_release
	{
		bool m_waiting = false;

	public:
		void consume() noexcept
		{
			m_waiting = true;
		}
		bool holds(u16 raw) noexcept;
	};

	struct card
	{
		custom_look::look look;
		u16 confirm = 0;
		std::optional<u32> slot;
		std::string display_name;
		std::vector<std::uint8_t> picture;
		bool operator==(const card&) const = default;
	};

	// Defaults come from the verified stock list, including every third, fourth and fifth costume. Custom slots follow
	// in slot order; malformed looks and looks for another fighter are omitted before any confirm can be produced.
	std::vector<card> cards(const hidden_selection::tables& tables, u32 fighter,
		std::span<const std::optional<custom_look::look>> customs = {});

	struct result
	{
		// No value outside verified Practice or Versus character selection. Zero holds the whole pad neutral.
		std::optional<u16> word;
		std::optional<card> picked;
		bool controller_setup = false;
	};

	class row
	{
		struct remembered
		{
			u32 row = 0;
			std::optional<u32> slot;
		};
		std::array<std::optional<remembered>, supported_game::character_count> m_last{};
		std::vector<card> m_cards;
		std::optional<card> m_committed;
		u32 m_fighter = ~u32{0}, m_focus = 0;
		u16 m_held = 0;
		bool m_open = false, m_release = false;

		result choose();

	public:
		bool open() const noexcept
		{
			return m_open;
		}
		u32 focus() const noexcept
		{
			return m_focus;
		}
		const std::vector<card>& choices() const noexcept
		{
			return m_cards;
		}

		result step(const hidden_selection::tables& tables, const hidden_selection::observation& seen, u16 raw,
			std::span<const std::optional<custom_look::look>> customs = {}, bool expired = false);
	};
} // namespace pbd::costume_select
