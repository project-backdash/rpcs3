#include "pbd_test.h"

#include "Emu/PBD/core/match/pbd_set_channel.h"
#include "Emu/PBD/core/match/pbd_rematch_json.h"

using pbd::test::check;

using namespace pbd::rematch;
using value = pbd::json::json_value;
static value parse(std::string_view text)
{
	auto parsed = pbd::json::json_parser(text).parse();
	check(parsed.value.has_value());
	return std::move(*parsed.value);
}
static value& field(value& root, std::string_view name)
{
	for (auto& [key, item] : root.fields)
		if (key == name)
			return item;
	pbd::test::fail("no field " + std::string(name), __FILE__, __LINE__);
}

static const sealed_state previous{1, 5700, 0, {{12, 32}, 17}, {3, 2, {100, 100}}};
static const load requested{.previous_game = 1, .next_game = 2, .end_frame = 5700, .epoch = 1, .selected = previous.selected, .rules = previous.rules};

PBD_TEST(PbdRematchJson, AStateAndALoadReadBackAsWritten)
{
	const auto encoded = load_json(requested);
	const auto state = state_json(previous);
	check(read_load(&encoded) == requested);
	check(read_state(&state) == previous);
	auto decoded = parse(pbd::json::serialize(encoded));
	check(read_load(&decoded) == requested);
	check(read_load(&decoded) && validate(*read_load(&decoded), previous, false) == error::none);
}

PBD_TEST(PbdRematchJson, WrongNumbersAndUnknownFieldsAreRefused)
{
	const auto encoded = load_json(requested);
	for (const auto* key : {"epoch", "endFrame", "previousGame", "nextGame"})
	{
		auto changed = encoded;
		field(changed, key) = value::string("1");
		check(!read_load(&changed));
		for (const auto* number : {"-1", "1.0", "1e0", "18446744073709551616"})
		{
			field(changed, key) = value::number(1);
			field(changed, key).text = number;
			check(!read_load(&changed));
		}
	}
	auto changed = encoded;
	field(changed, "epoch") = value::number(max_serial + 1);
	check(!read_load(&changed));
	changed = encoded;
	field(changed, "endFrame") = value::number(0x100000000ull);
	check(!read_load(&changed));
	changed = encoded;
	field(changed, "randomStage") = value::number(1);
	check(!read_load(&changed));
	changed = encoded;
	changed.fields.emplace_back("guestSeed", value::number(1));
	check(!read_load(&changed));
	changed = encoded;
	field(changed, "selection").fields.emplace_back("costume", value::number(0));
	check(!read_load(&changed));
	changed = encoded;
	field(field(changed, "options"), "handicapPercent") = value::array({value::number(100)});
	check(!read_load(&changed));
	changed = encoded;
	field(changed, "schema") = value::string("pbd-rematch-state-1");
	check(!read_load(&changed));
	check(!read_load(nullptr));
}

// A load without a repick keeps its exact earlier form; the repick is the loser's side by name, at most once.
PBD_TEST(PbdRematchJson, ARepickNamesTheLosersSideOnce)
{
	const auto encoded = load_json(requested);
	check(!encoded.find("repick"));
	for (u32 side = 0; side < 2; ++side)
	{
		auto repick = requested;
		repick.repick = side;
		const auto written = load_json(repick);
		check(pbd::json::is(written.find("repick"), side ? "right" : "left"));
		check(read_load(&written) == repick);
		auto reparsed = parse(pbd::json::serialize(written));
		check(read_load(&reparsed) == repick && validate(*read_load(&reparsed), previous, false) == error::none);
		auto changed = written;
		changed.fields.emplace_back("repick", value::string(side ? "right" : "left"));
		check(!read_load(&changed));
		changed = written;
		field(changed, "randomStage") = value::boolean(true);
		check(!read_load(&changed));
	}
	for (const auto& bad : {value::string("Left"), value::string(""), value::string("both"), value::number(1), value::boolean(true), value{}})
	{
		auto changed = encoded;
		changed.fields.emplace_back("repick", bad);
		check(!read_load(&changed));
	}
	// The optional key never stands in for a required one.
	auto changed = encoded;
	changed.fields.erase(changed.fields.end() - 1);
	changed.fields.emplace_back("repick", value::string("left"));
	check(!read_load(&changed));
}
