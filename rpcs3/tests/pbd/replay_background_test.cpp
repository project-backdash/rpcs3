#include "pbd_test.h"
#include "Emu/PBD/core/replay/pbd_replay_carry_codec.h"
#include "Emu/PBD/core/replay/pbd_replay_background.h"
#include <map>

using namespace pbd::replay_carry;
using pbd::test::check;

namespace
{
	json background_record()
	{
		return json::object({{"backgroundCharacters",
			json::object({{"schema", json::string("pbd-background-characters-1")}, {"count", json::number(1)},
				{"characters", json::array({json::object({{"kind", json::number(7)},
								   {"words", json::array({json::number(0x80000000), json::number(0xffffffff), json::number(2), json::number(3), json::number(4),
												 json::number(5), json::number(6), json::number(7)})},
								   {"quiet", json::number(0x10203040)}})})}})}});
	}
} // namespace

PBD_TEST(PbdReplayBackground, RecordedWordsReadBackAsWritten)
{
	const auto original = background_record();
	const auto read = decode_game_values(original);
	check(read.value, "Background record refused");
	const auto encoded = encode_game_values(*read.value);
	const auto* background = encoded.find("backgroundCharacters");
	check(background, "Background character words were discarded");
	check(codec::integer(codec::field(*background, "count")) == 1 &&
			  pbd::json::is(background->find("schema"), "pbd-background-characters-1"),
		"Background schema changed");
	check(pbd::json::serialize(codec::field(*background, "characters")) ==
			  pbd::json::serialize(codec::field(*original.find("backgroundCharacters"), "characters")),
		"Background character words changed");
}

PBD_TEST(PbdReplayBackground, AnOlderRecordWithoutTheCharactersStaysAsItIs)
{
	const auto old = decode_game_values(json::object());
	check(old.value && encode_game_values(*old.value).fields.empty(), "Absent background state invented");
	check(std::find(carried_fields.begin(), carried_fields.end(), "backgroundCharacters") == carried_fields.end(),
		"Background state became required in old files");
}

namespace
{
	struct memory
	{
		std::map<std::uint32_t, std::uint32_t> words;
		std::size_t writes = 0, reads = 0;
		bool corrupt = false;
		std::uint32_t actor(std::uint32_t i) const
		{
			return 0x10200000 + i * 0x2100;
		}
		std::uint32_t controller(std::uint32_t i) const
		{
			return 0x10400000 + i * 0x1700;
		}
		static constexpr std::uint32_t sample_count = 7;
		explicit memory(std::uint32_t count = sample_count)
		{
			namespace mem = pbd::replay_memory;
			words[mem::background_count] = count;
			words[pbd::supported_game::frame_counter] = 1234;
			words[0x20009094] = 0x12345678;
			for (std::uint32_t i = 0; i < count; ++i)
			{
				words[mem::background_table + 4 * i] = actor(i);
				for (std::uint32_t offset = 0; offset < 0x8d0; offset += 4)
					words[actor(i) + offset] = i * 1000 + offset;
				words[actor(i) + mem::background_kind] = i + 7;
				words[actor(i) + mem::background_controller] = controller(i);
				for (std::uint32_t offset = 0; offset < 0xb0; offset += 4)
					words[controller(i) + offset] = 0x80000000u + i * 1000 + offset;
			}
		}
		auto reader()
		{
			return [this](std::uint32_t address, std::uint32_t& out)
			{
				++reads;
				const auto found = words.find(address);
				if (found == words.end())
					return false;
				out = found->second;
				return true;
			};
		}
		auto writer()
		{
			return [this](std::uint32_t address, std::uint32_t value)
			{
				++writes;
				const auto found = words.find(address);
				if (found == words.end())
					return false;
				found->second = value ^ static_cast<std::uint32_t>(corrupt);
				return true;
			};
		}
		background_characters capture()
		{
			const auto before = writes;
			background_characters out;
			check(capture_background(reader(), out) == background_refusal::none, "Capture failed");
			check(writes == before, "Capture wrote guest memory");
			return out;
		}
	};
} // namespace

PBD_TEST(PbdReplayBackground, CapturedCharactersAreRestoredWordForWord)
{
	namespace mem = pbd::replay_memory;
	memory source;
	const auto saved = source.capture();
	game_values record;
	record.background = saved;
	const auto decoded = decode_game_values(encode_game_values(record));
	check(decoded.value && decoded.value->background == record.background, "Recorded words changed in codec");
	memory destination;
	// This game's construction has already left its own values, including zero class/selection words.
	for (std::uint32_t i = 0; i < saved.characters.size(); ++i)
	{
		for (const auto offset : mem::background_words)
			destination.words[destination.controller(i) + offset] = 0;
		destination.words[destination.actor(i) + mem::background_quiet] = 0;
	}
	const auto before = destination.words;
	check(restore_background(decoded.value->background, destination.reader(), destination.writer()) == background_refusal::none,
		"Apply failed");
	check(destination.capture() == saved && destination.writes == memory::sample_count * 9, "Applied words differ");
	for (const auto& [address, value] : before)
	{
		bool carried = false;
		for (std::uint32_t i = 0; i < saved.characters.size(); ++i)
		{
			carried |= address == destination.actor(i) + mem::background_quiet;
			for (const auto offset : mem::background_words)
				carried |= address == destination.controller(i) + offset;
		}
		if (!carried)
			check(destination.words.at(address) == value, "A position, pointer, kind, counter or other word changed");
	}
}

PBD_TEST(PbdReplayBackground, CountMismatchRefusesWithoutWrites)
{
	memory state;
	const auto saved = state.capture();
	state.words[pbd::replay_memory::background_count] = memory::sample_count - 1;
	const auto before = state.words;
	const auto reason = restore_background(saved, state.reader(), state.writer());
	check(reason == background_refusal::count && state.writes == 0 && state.words == before, "Count mismatch wrote state");
	check(std::string_view(background_refusal_reason(reason)) == "native_match_background_count", "Count reason unnamed");
}

PBD_TEST(PbdReplayBackground, LastKindMismatchRefusesWithoutWrites)
{
	memory state;
	const auto saved = state.capture();
	++state.words[state.actor(memory::sample_count - 1) + pbd::replay_memory::background_kind];
	const auto before = state.words;
	const auto reason = restore_background(saved, state.reader(), state.writer());
	check(reason == background_refusal::kind && state.writes == 0 && state.words == before, "Kind mismatch wrote state");
	check(std::string_view(background_refusal_reason(reason)) == "native_match_background_kind", "Kind reason unnamed");
}

PBD_TEST(PbdReplayBackground, AbsentBlockDoesNoMemoryAccess)
{
	memory state;
	const auto old = decode_game_values(json::object());
	const auto before = state.words;
	check(restore_background(old.value->background, state.reader(), state.writer()) == background_refusal::none,
		"Old record refused");
	check(state.reads == 0 && state.writes == 0 && state.words == before, "Old record touched background state");
}

PBD_TEST(PbdReplayBackground, FreshPlacementAndPopulationBounds)
{
	namespace mem = pbd::replay_memory;
	// Cover an empty table, a sparse table, one unused slot and a full table.
	for (const auto count : {0u, 3u, mem::background_limit - 1, mem::background_limit})
	{
		memory state(count);
		const auto saved = state.capture();
		check(restore_background(saved, state.reader(), state.writer()) == background_refusal::none, "Valid population refused");
		check(state.writes == count * 9, "Wrong write count");
	}
	memory state(1);
	const auto saved = state.capture();
	// The same kind is loaded elsewhere in a fresh replay; only the current table's objects are destinations.
	const auto old_actor = state.actor(0), old_controller = state.controller(0);
	for (std::uint32_t offset = 0; offset < 0x8d0; offset += 4)
		state.words[old_actor + 0x100000 + offset] = state.words[old_actor + offset];
	for (std::uint32_t offset = 0; offset < 0xb0; offset += 4)
		state.words[old_controller + 0x100000 + offset] = 0;
	state.words[mem::background_table] = old_actor + 0x100000;
	state.words[old_actor + 0x100000 + mem::background_controller] = old_controller + 0x100000;
	check(restore_background(saved, state.reader(), state.writer()) == background_refusal::none, "Relocated objects refused");
	check(state.capture() == saved, "Relocated controller was not restored");
	state.words[mem::background_count] = mem::background_limit + 1;
	background_characters out;
	check(capture_background(state.reader(), out) == background_refusal::count, "Unbounded population accepted");
}

PBD_TEST(PbdReplayBackground, AFailedReadOrWriteBackIsRefused)
{
	namespace mem = pbd::replay_memory;
	memory state;
	const auto saved = state.capture();
	state.words.erase(state.controller(memory::sample_count - 1) + mem::background_words.back());
	check(restore_background(saved, state.reader(), state.writer()) == background_refusal::access && state.writes == 0,
		"Unreadable last destination wrote earlier characters");
	state.words[state.controller(memory::sample_count - 1) + mem::background_words.back()] = 0;
	state.words[state.actor(memory::sample_count - 1) + mem::background_controller] = 0xfffffffc;
	check(restore_background(saved, state.reader(), state.writer()) == background_refusal::access && state.writes == 0,
		"Overflowing controller accepted");
	state.words[state.actor(memory::sample_count - 1) + mem::background_controller] = state.controller(memory::sample_count - 1);
	state.corrupt = true;
	check(restore_background(saved, state.reader(), state.writer()) == background_refusal::readback, "Bad write readback accepted");
}

PBD_TEST(PbdReplayBackground, AMalformedRecordIsRefused)
{
	const auto original = background_record();
	for (const auto name : {"count", "characters", "schema"})
	{
		auto malformed = original;
		auto& fields = malformed.fields[0].second.fields;
		std::erase_if(fields, [&](const auto& field)
			{
				return field.first == name;
			});
		check(!decode_game_values(malformed).value, "Incomplete block accepted");
	}
	const auto too_many = pbd::replay_memory::background_limit + 1;
	for (const auto& value : {json::number(2), json::number(too_many), json::string("1")})
	{
		auto malformed = original;
		for (auto& [name, item] : malformed.fields[0].second.fields)
			if (name == "count")
				item = value;
		check(!decode_game_values(malformed).value, "Wrong population accepted");
	}
	for (const auto field : {"words", "kind", "quiet"})
	{
		auto malformed = original;
		for (auto& [name, array] : malformed.fields[0].second.fields)
			if (name == "characters")
				for (auto& [key, value] : array.items[0].fields)
					if (key == field)
						value = json::string("invalid");
		check(!decode_game_values(malformed).value, "Invalid character word accepted");
	}
	auto malformed = original;
	for (auto& [name, array] : malformed.fields[0].second.fields)
		if (name == "characters")
			array.items[0].fields.emplace_back("address", json::number(0x10200000));
	check(!decode_game_values(malformed).value, "Guest pointer accepted in record");
}

namespace
{
	struct scalar_memory
	{
		std::uint32_t count = 2, reads = 0, writes = 0;
		std::array<std::uint32_t, 2> kinds{7, 9};
		std::array<std::array<std::uint32_t, 9>, 2> values{};
		bool corrupt = false;

		constexpr bool access(std::uint32_t address, std::uint32_t& value, bool write)
		{
			namespace mem = pbd::replay_memory;
			write ? ++writes : ++reads;
			if (!write && address == mem::background_count)
			{
				value = count;
				return true;
			}
			for (std::uint32_t i = 0; i < 2; ++i)
			{
				const auto actor = 0x10200000 + i * 0x2100, controller = 0x10300000 + i * 0x1700;
				if (!write && (address == mem::background_table + 4 * i || address == actor + mem::background_controller ||
								  address == actor + mem::background_kind))
				{
					value = address == mem::background_table + 4 * i ? actor :
					        address == actor + mem::background_kind  ? kinds[i] :
					                                                   controller;
					return true;
				}
				for (std::size_t w = 0; w < 9; ++w)
					if (address == (w == 8 ? actor + mem::background_quiet : controller + mem::background_words[w]))
					{
						if (write)
							values[i][w] = value ^ static_cast<std::uint32_t>(corrupt);
						else
							value = values[i][w];
						return true;
					}
			}
			return false;
		}
	};

	constexpr bool scalar_case(unsigned test)
	{
		scalar_memory memory;
		auto read = [&](std::uint32_t address, std::uint32_t& value)
		{
			return memory.access(address, value, false);
		};
		auto write = [&](std::uint32_t address, std::uint32_t value)
		{
			return memory.access(address, value, true);
		};
		if (test == 3)
			return restore_background(std::nullopt, read, write) == background_refusal::none && memory.reads == 0 && memory.writes == 0;
		for (std::uint32_t i = 0; i < 2; ++i)
			for (std::uint32_t w = 0; w < 9; ++w)
				memory.values[i][w] = 0xffffffffu - i * 100 - w;
		const auto original = memory.values;
		background_characters saved;
		if (capture_background(read, saved) != background_refusal::none || memory.writes != 0)
			return false;
		memory.values = {};
		if (test == 1)
			memory.count = 1;
		if (test == 2)
			memory.kinds[1] = 10;
		if (test == 4)
			memory.corrupt = true;
		const auto result = restore_background(saved, read, write);
		if (test == 1)
			return result == background_refusal::count && memory.writes == 0;
		if (test == 2)
			return result == background_refusal::kind && memory.writes == 0;
		if (test == 4)
			return result == background_refusal::readback;
		return result == background_refusal::none && memory.values == original && memory.writes == 18;
	}

	static_assert(scalar_case(0), "Background capture/apply must round trip every word");
	static_assert(scalar_case(1), "A background count mismatch must refuse before writes");
	static_assert(scalar_case(2), "The last background kind mismatch must refuse before writes");
	static_assert(scalar_case(3), "An absent background block must do no memory access");
	static_assert(scalar_case(4), "Background writes must read back exactly");
} // namespace
