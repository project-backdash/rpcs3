#include "pbd_test.h"
#include "Emu/PBD/core/replay/pbd_replay_projection.h"
#include <map>

namespace
{
	using namespace pbd::replay_carry;
	using pbd::test::check;
	namespace mem = pbd::replay_memory;
	// Stand-in words at the real addresses and a site made from them: these tests exercise the check, not the game's code.
	constexpr std::array<std::uint32_t, 4> stand_in{0x11111111, 0x22222222, 0x33333333, 0x44444444};
	const pbd::code_digest::site<4>& test_code()
	{
		static const auto code = []
		{
			std::array<std::uint8_t, 16> bytes{};
			for (std::size_t i = 0; i < stand_in.size(); ++i)
				pbd::bytes::put_be32(bytes.data() + 4 * i, stand_in[i]);
			return pbd::code_digest::site<4>{mem::projection_code.addresses, pbd::code_digest::of(bytes)};
		}();
		return code;
	}
	struct memory
	{
		std::map<std::uint32_t, std::uint32_t> words;
		std::vector<std::pair<std::uint32_t, std::uint32_t>> writes;
		unsigned reads = 0;
		bool retain = true, writable = true;
		memory()
		{
			words[mem::projection_distance_toc_slot] = mem::projection_distance;
			for (std::size_t i = 0; i < stand_in.size(); ++i)
				words[mem::projection_code.addresses[i]] = stand_in[i];
			words[mem::projection_distance] = 0x43480000;
		}
		bool read(std::uint32_t address, std::uint32_t& out)
		{
			++reads;
			const auto found = words.find(address);
			if (found == words.end())
				return false;
			out = found->second;
			return true;
		}
		bool restore(const std::optional<stage_projection>& saved)
		{
			return restore_projection(saved, [&](auto address, auto& out)
				{
					return read(address, out);
				},
				[&](auto address, auto value)
				{
					writes.emplace_back(address, value);
					if (writable && retain)
						words[address] = value;
					return writable;
				},
				test_code());
		}
	};
} // namespace

PBD_TEST(PbdReplayProjection, ProjectionRestoresOnlyRecordedWord)
{
	memory live, fresh;
	live.words[mem::projection_distance] = 0x4520b7f6;
	stage_projection saved;
	check(capture_projection([&](auto address, auto& out)
			  {
				  return live.read(address, out);
			  },
			  saved, test_code()),
		"History capture failed");
	check(saved.distance_bits == 0x4520b7f6, "History capture changed the bits");
	const auto before = fresh.words;
	check(fresh.restore(saved), "Projection history was not restored");
	check(fresh.writes == std::vector<std::pair<std::uint32_t, std::uint32_t>>{{0x10053590, 0x4520b7f6}},
		"Projection restoration wrote outside its one scalar");
	for (const auto& [address, value] : before)
		check(fresh.words[address] == (address == mem::projection_distance ? saved.distance_bits : value), "Unrelated state changed");
}

PBD_TEST(PbdReplayProjection, AnOlderFilesMissingHistoryTouchesNoMemory)
{
	memory old;
	old.words.clear();
	check(old.restore(std::nullopt), "Old absent history refused");
	check(old.reads == 0 && old.writes.empty(), "Old absent history touched memory");
}

PBD_TEST(PbdReplayProjection, LegacyProjectionUsesEquivalentCameraDistance)
{
	memory stock;
	stock.words[mem::projection_radians] = 0x3c0efa35;
	stock.words[mem::projection_wide_aspect] = 0x3faaaaab;
	stock.words[mem::projection_wide_scale] = 0x3f7fa89f;
	stock.words[mem::projection_scales[0]] = 0x3f892492;
	stock.words[mem::projection_scales[1]] = 0x3fa49249;
	stock.words[mem::projection_minimum] = 0x43480000;
	stock.words[mem::projection_width_factor] = 0x3f000000;
	const std::map<std::uint32_t, std::uint32_t> tangents{
		{0x3ebf8c95, 0x3ec9042b}, {0x3e9f9fd1, 0x3ea5015d},
		{0x3ea69540, 0x3eacb898}, {0x3ea6953f, 0x3eacb897}, {0x3e8ad1b5, 0x3e8e52ea}};
	game_values old;
	old.history = vs_match_history{1, {1, 0}};
	old.camera.emplace();
	const auto put = [&](std::size_t offset, std::uint32_t bits)
	{
		for (unsigned index = 0; index < 4; ++index)
			old.camera->bytes[offset + index] = static_cast<std::uint8_t>(bits >> (24 - 8 * index));
	};
	const auto projection = [&]
	{
		return match_start_projection(old, [&](auto address, auto& value)
			{
				return stock.read(address, value);
			},
			[&](float angle) -> std::optional<float>
			{
				const auto it = tangents.find(std::bit_cast<std::uint32_t>(angle));
				if (it == tangents.end())
					return {};
				return std::bit_cast<float>(it->second);
			});
	};
	put(0xd0, 0x4518d2cd);
	put(0x2c0, 0x4518d2cd);
	put(0x274, 0x3fe38e39);
	put(0x1b4, 0x42058de6);
	put(0x3a4, 0x42058de6);
	check(projection() == stage_projection{0x4518d2cd}, "Equivalent camera history was lost");
	old.history->completed_games = 0;
	check(!projection(), "A first game used a previous projection");
	old.history->completed_games = 1;
	put(0xd0, 0x4531dbe9);
	put(0x2c0, 0x4531dbe9);
	put(0x1b4, 0x41e84b4f);
	put(0x3a4, 0x41e84b4f);
	check(projection() == stage_projection{0x4531dbea}, "Stock multiplication order changed the restored word");
	put(0x2c0, 0x4531dbea);
	check(!projection(), "Different saved camera distances supplied projection history");
	old.projection = stage_projection{0x4531dbea};
	const auto reads = stock.reads;
	check(projection() == old.projection && stock.reads == reads, "Recorded history lost precedence");
}

PBD_TEST(PbdReplayProjection, ProjectionCapturePublishesOnlyWholeValidHistory)
{
	for (const auto bits : {0u, 0x80000000u, 0xc3480000u, 0x7f800000u, 0x7fc00000u})
	{
		memory invalid;
		invalid.words[mem::projection_distance] = bits;
		stage_projection out{0x4520b7f6};
		check(!capture_projection([&](auto address, auto& word)
				  {
					  return invalid.read(address, word);
				  },
				  out, test_code()) &&
				  out.distance_bits == 0x4520b7f6,
			"Invalid sample published partial history");
	}
	for (const auto bits : {1u, 0x43480000u, 0x4520b7f6u, 0x7f7fffffu})
	{
		memory valid;
		valid.words[mem::projection_distance] = bits;
		stage_projection out;
		check(capture_projection([&](auto address, auto& word)
				  {
					  return valid.read(address, word);
				  },
				  out, test_code()) &&
				  out.distance_bits == bits && valid.restore(out),
			"Positive finite sample changed");
	}
}

PBD_TEST(PbdReplayProjection, ProjectionRefusesUnverifiedMemoryBeforeWriting)
{
	const stage_projection saved{0x4520b7f6};
	for (const auto address : {mem::projection_distance_toc_slot, mem::projection_code.addresses[0],
			 mem::projection_code.addresses[1], mem::projection_code.addresses[2], mem::projection_code.addresses[3],
			 mem::projection_distance})
	{
		memory inaccessible;
		inaccessible.words.erase(address);
		check(!inaccessible.restore(saved) && inaccessible.writes.empty(), "Unreadable projection context wrote state");
		if (address != mem::projection_distance)
		{
			memory changed;
			changed.words[address] ^= 1;
			check(!changed.restore(saved) && changed.writes.empty(), "Changed stock ABI wrote state");
		}
	}
	for (const auto bits : {0u, 0x80000000u, 0xc3480000u, 0x7f800000u, 0x7fc00000u})
	{
		memory invalid;
		check(!invalid.restore(stage_projection{bits}) && invalid.reads == 0 && invalid.writes.empty(), "Invalid float touched memory");
	}
}

PBD_TEST(PbdReplayProjection, ProjectionRequiresWriteAndReadback)
{
	for (const bool writable : {false, true})
	{
		memory failed;
		failed.writable = writable;
		failed.retain = false;
		check(!failed.restore(stage_projection{0x4520b7f6}), "Failed write or unequal readback accepted");
	}
}
