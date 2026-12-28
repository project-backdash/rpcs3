#pragma once

#include "Emu/PBD/core/customs/pbd_custom_wire.h"
#include "Emu/PBD/core/util/pbd_base64.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace pbd::test
{
	inline constexpr std::uint32_t fixture_fighter = 30;
	inline constexpr std::uint32_t first_fixture_row = 77, second_fixture_row = 78;
	inline constexpr std::uint8_t fixture_aura = 97;

	inline constexpr custom_catalogue::table custom_catalogue_fixture = []
	{
		custom_catalogue::table value{};
		for (std::size_t index = 0; index < value.size(); ++index)
			value[index] = {static_cast<std::uint16_t>(index % 35), 3, false, {}, {}};
		const auto dress = [&](std::size_t index, std::uint16_t fighter, std::uint8_t costume)
		{
			value[index] = {fighter, costume, true, {}, {7, 9, 10}};
		};
		const auto add = [&](std::size_t index, std::size_t part, unsigned id)
		{
			value[index].items[part][id / 64] |= std::uint64_t{1} << (id % 64);
		};
		dress(0, 5, 1);
		dress(first_fixture_row, fixture_fighter, 0);
		dress(second_fixture_row, fixture_fighter, 1);
		value[first_fixture_row].aura_item = fixture_aura;
		value[second_fixture_row].aura_item = fixture_aura;
		for (std::size_t part = 0; part < 4; ++part)
		{
			add(first_fixture_row, part, static_cast<unsigned>(101 + part));
			add(second_fixture_row, part, static_cast<unsigned>(106 + part));
		}
		add(first_fixture_row, 0, 111);
		add(first_fixture_row, 3, 110);
		add(first_fixture_row, 3, fixture_aura);
		add(second_fixture_row, 0, 105);
		add(second_fixture_row, 3, fixture_aura);
		add(0, 0, fixture_aura);
		return value;
	}();

	struct custom_catalogue_scope
	{
		const custom_catalogue::table* const previous = custom_catalogue::detail::installed.table_pointer.exchange(&custom_catalogue_fixture);
		~custom_catalogue_scope()
		{
			custom_catalogue::detail::installed.table_pointer.store(previous);
		}
	};

	// The looks one player brings: a row of the catalogue above on one costume slot, nothing on the others.
	inline std::vector<std::uint8_t> custom_table(std::uint32_t row = first_fixture_row, std::uint32_t slot = 3)
	{
		std::vector<std::uint8_t> out(custom_wire::block_bytes, 255);
		const auto look = custom_wire::pack({row, {104, 101, 103, 102}, {-1, 3, 8}});
		std::copy(look.begin(), look.end(), out.begin() + (slot - 1) * custom_wire::look_bytes);
		return out;
	}

	// A table as the launcher's files and the set's manifest carry it.
	inline std::string custom_table_text(std::span<const std::uint8_t> table)
	{
		return base64::encode(table, base64::alphabet::standard);
	}
} // namespace pbd::test
