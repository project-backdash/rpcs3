#include "pbd_test.h"
#include "custom_catalogue_fixture.h"

#include "Emu/PBD/core/customs/pbd_fight_money.h"
#include "Emu/PBD/core/customs/pbd_custom_wire.h"
#include "Emu/PBD/core/replay/pbd_replay_capture.h"

#include <algorithm>
#include <cstring>
#include <vector>

using pbd::test::check;

namespace
{
	using namespace pbd::fight_money;
	struct memory
	{
		std::array<std::vector<u8>, 3> data;
		u32 unreadable = 0, unwritable = 0, failed_write = 0, torn_write = 0, reads = 0, writes = 0;
		bool putting_back = false;
		memory()
		{
			for (auto& save : data)
			{
				save.resize(pbd::setup_digest::save_size);
				for (u32 i = 0; i < save.size(); ++i)
					save[i] = static_cast<u8>(i * 31 + 7);
				put(save, 0, 0x0132406d);
				put(save, profile_offset, 765);
				put(save, profile_offset + 4, 0x29a0);
				put(save, money_offset, 0);
			}
		}
		static void put(std::vector<u8>& save, u32 offset, u32 value)
		{
			for (u32 i = 0; i < 4; ++i)
				save[offset + i] = static_cast<u8>(value >> (24 - i * 8));
		}
		u8* at(u32 address, std::size_t size)
		{
			for (std::size_t i = 0; i < saves.size(); ++i)
				if (address >= saves[i] && address - saves[i] + size <= data[i].size())
					return data[i].data() + (address - saves[i]);
			return nullptr;
		}
		result apply(bool pinned = true)
		{
			return write_balances(pinned, [&](u32 address, std::span<u8> bytes)
				{
					++reads;
					const auto* source = at(address, bytes.size());
					if (!source || address == unreadable)
						return false;
					std::memcpy(bytes.data(), source, bytes.size());
					return true;
				},
				[&](u32 address, u32 size)
				{
					return address != unwritable && at(address, size);
				},
				[&](u32 address, std::span<const u8> bytes)
				{
					++writes;
					check(bytes.size() == 4 && (std::equal(bytes.begin(), bytes.end(), limit_bytes.begin()) || putting_back),
						"every write is exactly the game's four-byte limit");
					if (address == failed_write)
						return false;
					if (address == torn_write)
					{
						// Only the first half arrives, once.
						torn_write = 0;
						putting_back = true;
						std::memcpy(at(address, bytes.size()), bytes.data(), 2);
						return false;
					}
					std::memcpy(at(address, bytes.size()), bytes.data(), bytes.size());
					return true;
				});
		}
	};
} // namespace

PBD_TEST(PbdFightMoney, NewAndExistingProfilesChangeOnlyTheirMoney)
{
	for (const u32 amount : {0u, 27000u, balance_limit - 1, balance_limit})
	{
		memory m;
		for (auto& save : m.data)
			memory::put(save, money_offset, amount);
		auto expected = m.data;
		for (auto& save : expected)
			memory::put(save, money_offset, balance_limit);
		const auto result = m.apply();
		check(result.state == status::applied && result.profiles == 3);
		check(m.data == expected, "progress, records, name, looks and all other save bytes stay identical");
		check(result.writes == (amount == balance_limit ? 0u : 3u));
		const auto writes = m.writes;
		check(m.apply().state == status::applied && m.writes == writes, "a save already at the limit needs no write");
	}
}

PBD_TEST(PbdFightMoney, NoSaveYetWaitsAndEmptySideCopiesStayEmpty)
{
	memory m;
	for (auto& save : m.data)
		std::fill(save.begin(), save.end(), 0);
	check(m.apply().state == status::waiting && m.writes == 0);
	m.data[0] = memory{}.data[0];
	const auto result = m.apply();
	check(result.state == status::applied && result.profiles == 1 && result.writes == 1);
	check(std::all_of(m.data[1].begin(), m.data[1].end(), [](u8 byte)
		{
			return byte == 0;
		}));
	check(m.data[1] == m.data[2], "the game creates the side copies from the updated main save later");
}

PBD_TEST(PbdFightMoney, UnsupportedOrMalformedDataNeverWrites)
{
	memory other;
	check(other.apply(false).state == status::refused && other.reads == 0 && other.writes == 0);
	for (std::size_t side = 0; side < saves.size(); ++side)
		for (const u32 offset : {0u, profile_offset, profile_offset + 4, money_offset})
		{
			memory m;
			memory::put(m.data[side], offset, 0xffffffff);
			const auto before = m.data;
			check(m.apply().state == status::refused && m.writes == 0 && m.data == before);
		}
}

PBD_TEST(PbdFightMoney, ReadAndWritePreflightFailuresNeverWrite)
{
	for (const u32 base : saves)
	{
		memory missing;
		missing.unreadable = base + profile_offset;
		check(missing.apply().state == status::refused && missing.writes == 0);
		memory protected_save;
		protected_save.unwritable = base + money_offset;
		check(protected_save.apply().state == status::refused && protected_save.writes == 0);
	}
	memory failed;
	failed.failed_write = saves[0] + money_offset;
	failed.putting_back = true;
	check(failed.apply().state == status::refused);
}

PBD_TEST(PbdFightMoney, AHalfWrittenWordGetsItsOldValueBack)
{
	for (const auto base : saves)
	{
		memory m;
		memory::put(m.data[0], money_offset, 27000);
		memory::put(m.data[1], money_offset, 81000);
		const auto before = m.data;
		m.torn_write = base + money_offset;
		const auto result = m.apply();
		check(result.state == status::refused && result.writes == 0 && m.data == before);
	}
}

PBD_TEST(PbdFightMoney, OnlyASaveThatIsNotThereYetIsLookedForAgain)
{
	check(!settled(status::waiting));
	check(settled(status::applied) && settled(status::refused));
}

PBD_TEST(PbdFightMoney, MoneyIsOutsideReplayStaticPages)
{
	check(balance_limit == 0x3b9ac9ff && money_offset == 0x408);
	check(saves[0] + money_offset == 0x10684d68);
	check(saves[1] + money_offset == 0x1054b278 && saves[2] + money_offset == 0x1058e428);
	for (const u32 save : saves)
		for (const auto& [begin, end] : pbd::game_address::static_ranges)
			check(save + money_offset + 4 <= begin || save + money_offset >= end,
				"money is not inside a rollback or replay static page");
}

PBD_TEST(PbdFightMoney, CustomizeSpendingRestoresTheProtectedSaveExactly)
{
	memory m;
	check(m.apply().state == status::applied);
	const auto protected_save = m.data;
	for (auto& save : m.data)
		memory::put(save, money_offset, balance_limit - 100000);
	check(m.apply().state == status::applied);
	check(m.data == protected_save, "an aura purchase leaves the editor's entire protected save identical");
}

PBD_TEST(PbdFightMoney, TheStockCardMoneyMirrorNeverEntersTheSavedOrSharedLook)
{
	const pbd::test::custom_catalogue_scope fixture;
	constexpr auto row = pbd::test::first_fixture_row;
	std::array<u8, 0x1f4> card{};
	const auto blocks = pbd::custom_look::shop_blocks(pbd::custom_look::look{row});
	check(blocks);
	std::copy(blocks->begin(), blocks->end(), card.begin());
	const auto encoded = [&]
	{
		const auto look = pbd::custom_look::read_record(std::span<const u8, pbd::custom_look::blocks_size>(card.data(), pbd::custom_look::blocks_size), row);
		check(look);
		return pbd::custom_wire::pack(*look);
	};
	const auto before = encoded();
	std::copy(limit_bytes.begin(), limit_bytes.end(), card.begin() + 0x114);
	check(encoded() == before, "the stock card's money mirror cannot alter the 12 saved, replayed or shared look bytes");
}

namespace
{
	// One player card as the game holds it, with its own balance at card_money_offset.
	struct card_memory
	{
		std::array<u8, card_stride> card{};
		u32 side = 0, reads = 0, writes = 0, card_writes = 0;
		bool unreadable = false, failed_write = false, torn_write = false, putting_back = false;
		card_memory()
		{
			for (u32 i = 0; i < card.size(); ++i)
				card[i] = static_cast<u8>(i * 13 + 5);
			set(0);
		}
		void set(u32 amount)
		{
			for (u32 i = 0; i < 4; ++i)
				card[card_money_offset + i] = static_cast<u8>(amount >> (24 - i * 8));
		}
		u32 amount() const
		{
			return be32(card.data() + card_money_offset);
		}
		bool fill()
		{
			return write_card(side, [&](u32 address, std::span<u8> bytes)
				{
					++reads;
					check(address == card_money(side) && bytes.size() == 4, "only the card's balance is read");
					if (unreadable)
						return false;
					std::memcpy(bytes.data(), card.data() + card_money_offset, 4);
					return true;
				},
				[&](u32 address, std::span<const u8> bytes)
				{
					++writes;
					check(address == card_money(side) && bytes.size() == 4 &&
							  (std::equal(bytes.begin(), bytes.end(), limit_bytes.begin()) || putting_back),
						"the only write is the four-byte limit at the card's balance");
					if (failed_write)
						return false;
					if (torn_write)
					{
						torn_write = false;
						putting_back = true;
						std::memcpy(card.data() + card_money_offset, limit_bytes.data(), 2);
						return false;
					}
					std::memcpy(card.data() + card_money_offset, bytes.data(), 4);
					return true;
				},
				card_writes);
		}
	};
} // namespace

// The character select's item shop entry spends the player card's own balance, not the profile's. The stock select
// confirm copies the profile's balance into the card; the costume editor opens the shop on a card that never passed that
// confirm, so the shop showed 0 G while every profile held the limit.
PBD_TEST(PbdFightMoney, ACardThatNeverPassedTheSelectConfirmGetsTheMaximum)
{
	check(card_money(0) == 0x106c9a48 && card_money(1) == 0x106c9c3c);
	for (const u32 side : {0u, 1u})
	{
		card_memory m;
		m.side = side;
		auto expected = m.card;
		std::copy(limit_bytes.begin(), limit_bytes.end(), expected.begin() + card_money_offset);
		check(m.amount() == 0);
		check(m.fill() && m.amount() == balance_limit && m.card_writes == 1);
		check(m.card == expected, "the look, name, rank and every other card byte stay identical");
		check(m.fill() && m.writes == 1 && m.card_writes == 1, "a card already at the limit needs no write");
	}
}

PBD_TEST(PbdFightMoney, WhatTheSelectShopSpendsFromTheCardIsGivenBack)
{
	card_memory m;
	check(m.fill());
	// An aura colour roll takes 30000 from the card; an item takes its price.
	m.set(balance_limit - 30000);
	check(m.fill() && m.amount() == balance_limit && m.card_writes == 2);
}

PBD_TEST(PbdFightMoney, ACardBalanceThatCannotBeReadOrWrittenIsReported)
{
	card_memory unread;
	unread.unreadable = true;
	check(!unread.fill() && unread.writes == 0 && unread.card_writes == 0);
	card_memory unwritten;
	unwritten.failed_write = true;
	unwritten.putting_back = true;
	check(!unwritten.fill() && unwritten.amount() == 0 && unwritten.card_writes == 0);
	card_memory torn;
	torn.set(27000);
	torn.torn_write = true;
	check(!torn.fill() && torn.amount() == 27000 && torn.card_writes == 0);
}
