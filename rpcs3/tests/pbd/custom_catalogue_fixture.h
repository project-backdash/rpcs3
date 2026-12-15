#pragma once

#include "Emu/PBD/core/customs/pbd_custom_look.h"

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
} // namespace pbd::test
