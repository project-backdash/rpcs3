#pragma once

#include "Emu/PBD/emulator/match/pbd_hidden_selection.h"
#include "Emu/PBD/core/customs/pbd_custom_look.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"

#include <array>
#include <filesystem>
#include <memory>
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
		std::shared_ptr<const std::filesystem::path> picture_path;
		std::shared_ptr<const std::vector<std::uint8_t>> picture;
		bool operator==(const card&) const = default;
	};

	// Defaults come from the verified stock list, including every third, fourth and fifth costume. Custom slots follow
	// in slot order, at most two tens (custom_wire::choices); malformed looks and looks for another fighter are omitted before
	// any confirm can be produced.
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
		bool selecting(const hidden_selection::observation& seen, u16 raw);
		result pick(const hidden_selection::observation& seen, u16 raw, bool expired);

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

		// Leaving the grid must still release the panel and track held buttons. Only an active pick needs the tables.
		template <typename Read, typename Slots>
		result sample(const hidden_selection::observation& seen, u16 raw, bool expired, Read read, Slots slots)
		{
			if (!selecting(seen, raw))
				return result{};
			// An open row already owns the verified cards. A held confirmation needs no new list either.
			const bool same = m_fighter == seen.base_character;
			const bool held = expired ? same && m_committed.has_value() : m_release;
			// A neutral closed row only displays its last hint. Still pass releases through pick(),
			// and verify the list afresh before a button or the deadline can act on it.
			const bool hint = !raw && !expired && !m_cards.empty();
			if (!held && !(same && (m_open || hint)))
			{
				const auto tables = read();
				if (!tables)
					return result{u16{0}, {}, false};
				m_cards = cards(*tables, seen.base_character, slots());
			}
			return pick(seen, raw, expired);
		}

		result step(const hidden_selection::tables& tables, const hidden_selection::observation& seen, u16 raw,
			std::span<const std::optional<custom_look::look>> customs = {}, bool expired = false);
	};
} // namespace pbd::costume_select
