#include "guest_memory.h"
#include "pbd_test_directory.h"

#include "Emu/PBD/emulator/input/pbd_input_live.h"
#include "Emu/PBD/emulator/input/pbd_input_ring.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/session/pbd_setup_capture_record.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"
#include "Utilities/StrFmt.h"

#include <cstdint>
#include <fstream>
#include <utility>
#include <vector>

namespace pbd::test
{
	struct input_live_fixture : input_live
	{
		const temporary_directory scratch;
		const std::filesystem::path& directory = scratch.path;
		input_live_fixture()
		{
			m_dir = directory;
			m_run_id = "native-live";
			m_enabled = true;
		}
		const std::string& last_row() const
		{
			pbd::test::check(!m_history.empty());
			return m_history.back();
		}
		void press(u32 hold, u32 release, u32 number = 1)
		{
			std::ofstream out(directory / fmt::format("cmd-%06u.txt", number));
			out << "DR2026-LIVE-CMD 1\nrun native-live\nseq " << number << "\nop press\nbuttons 16 64\nhold_polls " << hold
				<< "\nrelease_polls " << release << "\nstable_polls 2\nend\n";
			out.close();
			pbd::test::check(out.good());
		}
		json::json_value observation(u32 number = 1) const
		{
			const auto text = pbd::json::read_text(directory / fmt::format("obs-%06u.json", number));
			pbd::test::check(text.value);
			auto parsed = pbd::json::json_parser(*text.value).parse();
			pbd::test::check(parsed.value);
			return std::move(*parsed.value);
		}
	};
} // namespace pbd::test

PBD_TEST(PbdInputRing, EachPortSeesOnlyCompletedSlotsAcrossTheWrap)
{
	using pbd::session_runtime::read_input_ring;
	using pbd::test::check;
	const pbd::test::guest_memory memory{0x104c0000};
	pbd::input_taps::ring_reader left, right;
	u32 written = 0;
	constexpr auto first = pbd::game_address::input_ring;
	constexpr auto second = first + 32;
	constexpr auto count = pbd::game_address::input_ring_written;
	vm::write32(count, 15);
	vm::write16(first + 30, pbd::pad_bits::square);
	vm::write16(second + 30, pbd::pad_bits::right);
	check(read_input_ring(left, 0, std::nullopt, &written) == 0 && written == 15);
	check(read_input_ring(right, 1) == 0);
	// Slot 15 has the tap, slot 0 the release. Neither tap may survive a second read.
	vm::write32(count, 17);
	check(read_input_ring(left, 0, std::nullopt, &written) == pbd::pad_bits::square && written == 17);
	check(read_input_ring(right, 1) == pbd::pad_bits::right);
	check(read_input_ring(left, 0) == 0 && read_input_ring(right, 1) == 0);
	check(read_input_ring(right, 1, pbd::pad_bits::cross) == pbd::pad_bits::cross);
}

PBD_TEST(PbdInputLive, CommandsReturnTheRequestedPressAndReleaseCounts)
{
	using pbd::json::number;
	using pbd::test::check;
	for (const u32 hold : {1u, 2u, 3u, 30u})
		for (const u32 release : {1u, 2u, 3u, 120u})
		{
			pbd::test::input_live_fixture input;
			input.press(hold, release);
			std::vector<std::pair<u16, u16>> samples;
			for (u32 poll = 0; poll < 256 && !std::filesystem::exists(input.directory / "obs-000001.json"); ++poll)
				samples.push_back(input.next({}));
			const auto observed = input.observation();
			check(pbd::json::is(observed.find("status"), "done"));
			std::uint64_t command_poll = 0, press_offset = 0, release_offset = 0, pressed = 0, released = 0, completed = 0;
			check(number(observed.find("command_poll"), 0, 256, command_poll));
			check(number(observed.find("press_offset"), 0, 256, press_offset) && press_offset == 2, "two neutral polls precede input");
			check(number(observed.find("release_offset"), 0, 256, release_offset) && release_offset == press_offset + hold);
			check(number(observed.find("pressed_polls"), 0, 30, pressed) && pressed == hold);
			check(number(observed.find("released_polls"), 0, 120, released) && released == release);
			check(number(observed.find("poll"), 0, 256, completed) && completed == command_poll + release_offset + release + 1,
				"acknowledgement takes two stable polls after all requested release samples");
			for (usz i = 0; i < samples.size(); ++i)
			{
				const auto poll = i + 1;
				const bool down = poll >= command_poll + press_offset && poll < command_poll + release_offset;
				check(samples[i] == (down ? std::pair<u16, u16>{16, 64} : std::pair<u16, u16>{0, 0}),
					"the real command stream returns each pressed and neutral word at its reported offset");
			}
			check(input.next({}) == std::pair<u16, u16>{0, 0}, "a completed command is not replayed");
		}
}

#ifdef __linux__
PBD_TEST(PbdInputLive, AFullDiskLosesTheObservationAndNotTheRun)
{
	pbd::test::input_live_fixture input;
	input.press(1, 1);
	const auto pending = input.directory / "obs-000001.json.tmp";
	std::filesystem::create_symlink("/dev/full", pending);
	for (u32 poll = 0; poll < 32; ++poll)
		input.next({});
	pbd::test::check(std::filesystem::is_symlink(pending), "an observation that was not written took its final name");
	input.press(1, 1, 2);
	for (u32 poll = 0; poll < 32; ++poll)
		input.next({});
	pbd::test::check(pbd::json::is(input.observation(2).find("status"), "done"), "the next command did not run after the lost observation");
}
#endif

PBD_TEST(PbdInputLive, InterceptionKeepsOnlyConsumedPhaseSamples)
{
	using pbd::json::number;
	using pbd::test::check;
	for (const bool after_release : {false, true})
	{
		pbd::test::input_live_fixture input;
		input.press(3, 3);
		u32 pressed = 0, released = 0;
		for (u32 poll = 0; poll < 16; ++poll)
		{
			const auto word = input.next({});
			if (word == std::pair<u16, u16>{16, 64})
				++pressed;
			else if (pressed)
				++released;
			if ((!after_release && pressed == 1) || released == 1)
				break;
		}
		input.note_intercepted();
		const auto observed = input.observation();
		std::uint64_t consumed = 0;
		check(pbd::json::is(observed.find("status"), "intercepted"));
		check(number(observed.find("pressed_polls"), 0, 30, consumed) && consumed == pressed);
		check(number(observed.find("released_polls"), 0, 120, consumed) && consumed == released);
		check(number(observed.find("intercepted_polls"), 0, 1, consumed) && consumed == 1);
		for (unsigned poll = 0; poll < 8; ++poll)
			check(input.next({}) == std::pair<u16, u16>{0, 0}, "interception aborts the remaining press without resending");
	}
}

PBD_TEST(PbdInputLive, RefusalStartsWithNoSamplesOfThePreviousPress)
{
	using pbd::test::check;
	pbd::test::input_live_fixture input;
	input.press(3, 6);
	for (u32 poll = 0; poll < 32; ++poll)
		input.next({});
	std::ofstream(input.directory / "cmd-000002.txt") << "DR2026-LIVE-CMD 1\nrun native-live\nseq 2\nop press\nend\n";
	for (u32 poll = 0; poll < 2; ++poll)
		check(input.next({}) == std::pair<u16, u16>{0, 0});
	const auto refused = input.observation(2);
	check(pbd::json::is(refused.find("status"), "refused:press_without_buttons"));
	check(refused.find("command_poll")->text == refused.find("poll")->text);
	for (const auto field : {"press_offset", "release_offset", "pressed_polls", "released_polls"})
		check(refused.find(field)->text == "0");
}

PBD_TEST(PbdInputLive, RepeatedAddressesKeepBothRequestedLengths)
{
	using pbd::test::check;
	const pbd::test::guest_memory memory{0x104c0000};
	pbd::test::input_live_fixture input;
	std::ofstream(input.directory / "cmd-000001.txt")
		<< "DR2026-LIVE-CMD 1\nrun native-live\nseq 1\nop observe\ndump 0x104c0000 32\ndump 0x104c0000 4\nend\n";
	input.next({});
	input.next({});
	const auto observed = input.observation();
	const auto* dumps = observed.find("dumps");
	check(dumps && dumps->items.size() == 2);
	check(std::filesystem::file_size(input.directory / dumps->items[0].text) == 32);
	check(std::filesystem::file_size(input.directory / dumps->items[1].text) == 4);
}

PBD_TEST(PbdInputLive, TwoBoundsGiveOneFieldInCheckpointEvidence)
{
	using pbd::test::check;
	const pbd::test::guest_memory memory{0x104c0000};
	vm::write32(0x104c0000, 7);
	pbd::test::input_live_fixture input;
	std::ofstream(input.directory / "cmd-000001.txt")
		<< "DR2026-LIVE-CMD 1\nrun native-live\nseq 1\nop wait\nack u32:0x104c0000 gt 6\nack u32:0x104c0000 lt 8\nstable_polls 2\nend\n";
	for (u32 poll = 0; poll < 8; ++poll)
		input.next({});
	const auto observed = input.observation();
	check(pbd::json::is(observed.find("status"), "acked"));
	check(observed.find("fields")->find("u32:0x104c0000")->text == "7");
	using namespace pbd::setup_capture;
	check(verification_with_save_record("{\"observations\":[" + input.last_row() + "]}", save_record({}, "", "admitted")).value);
}
