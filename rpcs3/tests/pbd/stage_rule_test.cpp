#include "pbd_test.h"

#include "Emu/PBD/core/match/pbd_stage_rule.h"
#include "Emu/PBD/core/session/pbd_setup_digest.h"
#include "Emu/PBD/core/match/pbd_stage_names.h"

#include <string_view>

using pbd::test::check;

PBD_TEST(PbdStageRule, OnlyStagesTheGameHasAreLoadable)
{
	using namespace pbd::stage_rule;
	for (std::uint32_t id = 0; id <= 0x0d; ++id)
		check(original(id) && loadable(id), "Original stages 0x00-0x0d");
	check(original(0x0f) && loadable(0x0f), "the final stage before 0x25");
	for (std::uint32_t id = 0x11; id <= 0x22; ++id)
		check(!original(id) && loadable(id), "main-row stages");
	check(!original(0x25) && loadable(0x25), "the boss stage 0x25");
	for (const std::uint32_t id : {0x0eu, 0x10u, 0x23u, 0x24u, 0x26u, 0xffu, 0xffffffffu})
		check(!original(id) && !loadable(id), "ids with no stage behind them");
	// The display names and the loadable stages are the same set, so every named stage loads and none is unnamed.
	std::uint32_t named = 0;
	for (std::uint32_t id = 0; id < 0x100; ++id)
	{
		check(loadable(id) == !pbd::stage_names::name(id).empty(), "names and loadable stages agree");
		named += loadable(id) ? 1u : 0u;
	}
	check(named == 34 && pbd::stage_names::names.size() == 34, "thirty-four stages");
}

PBD_TEST(PbdStageRule, OnlyTheStageListBitOfTheSaveIsSet)
{
	using namespace pbd::stage_rule;
	// The byte is offset 0x4a of the save image, inside what the session start digest covers.
	check(stage_list_byte == pbd::setup_digest::save_image + 0x4a, "save offset 0x4a");
	check(stage_list_byte < pbd::setup_digest::save_image + pbd::setup_digest::save_size, "inside the save image");
	using pbd::setup_digest::creation;
	for (const auto& span : {creation[0], creation[1], pbd::setup_digest::sound})
		check(0x4a < span.begin || 0x4a >= span.end, "the digest does not skip the byte");

	const observation good{true, pbd::game_address::save_object, stage_list_byte, 0x00};
	check(stage_list_value(good) == std::optional<std::uint8_t>{std::uint8_t{0x10}}, "sets the stage-list bit");
	auto other_bits = good;
	other_bits.value = 0x22;
	check(stage_list_value(other_bits) == std::optional<std::uint8_t>{std::uint8_t{0x32}}, "preserves the other bits for session sync");
	auto done = good;
	done.value = 0x33;
	check(stage_list_value(done) == std::optional<std::uint8_t>{std::uint8_t{0x33}}, "a save that has the bit is unchanged");
	for (std::uint32_t value = 0; value < 0x100; ++value)
	{
		auto any = good;
		any.value = static_cast<std::uint8_t>(value);
		const auto next = stage_list_value(any);
		check(next && *next == (value | 0x10), "only bit 0x10 is set");
	}

	std::uint32_t writes = 0;
	const auto read_only = []
	{
		return false;
	};
	const auto write = [&](std::uint8_t)
	{
		++writes;
	};
	check(!open_stages(done, read_only, write) && !writes, "a byte that has the bit is neither written nor refused");
	const auto* reason = open_stages(good, read_only, write);
	check(reason && std::string_view(reason) == "the stage list byte is not writable" && !writes);
	check(!open_stages(
			  good,
			  []
			  {
				  return true;
			  },
			  write) &&
			  writes == 1,
		"the bit is written");

	auto another = good;
	another.pinned = false;
	check(!stage_list_value(another), "with another executable the rule stays off");
	auto moved = good;
	moved.save_slot = pbd::game_address::save_object + 0x10;
	check(!stage_list_value(moved), "a different save object is refused");
	auto elsewhere = good;
	elsewhere.pointer = stage_list_byte + 1;
	check(!stage_list_value(elsewhere), "a pointer to another byte is refused");
	auto unset = good;
	unset.pointer = 0;
	check(!stage_list_value(unset), "an unset pointer is refused");
	const auto refused = [&](const observation& seen, std::string_view expected)
	{
		const auto* detail = open_stages(seen, read_only, write);
		check(detail && detail == expected && writes == 1);
	};
	refused(another, "the executable was not verified");
	refused(moved, "the save object address differs");
	refused(elsewhere, "the stage list pointer differs");
}
