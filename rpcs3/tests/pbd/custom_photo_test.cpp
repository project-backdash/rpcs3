#include "pbd_test.h"
#include "pbd_test_directory.h"

#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/customs/pbd_custom_wire.h"
#include "Emu/PBD/emulator/customs/pbd_custom_photo.h"
#include "Emu/PBD/emulator/customs/pbd_worn_picture.h"
#include "Emu/PBD/emulator/practice/pbd_practice_start.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <vector>

#include <stb_image.h>

using pbd::test::check;

namespace
{
	using pbd::custom_photo::entry_pose;
	namespace scene = pbd::supported_game::scene;
	namespace battle_phase = pbd::supported_game::battle_phase;

	bool observe_practice_load(entry_pose& pose, bool visible = true)
	{
		return pose.observe(pbd::supported_game::practice_mode, scene::resource_load, 0, visible);
	}
	bool observe_practice_fight(entry_pose& pose, bool visible = true)
	{
		return pose.observe(pbd::supported_game::practice_mode, scene::round_play, battle_phase::practice_fight, visible);
	}
	bool observe_versus(entry_pose& pose, std::uint32_t at_scene, std::uint32_t phase, bool visible = true)
	{
		return pose.observe(pbd::supported_game::versus_mode, at_scene, phase, visible);
	}
} // namespace

PBD_TEST(PbdCustomPhoto, OnlyPracticeChecksTheBinaryForWornPictures)
{
	unsigned checks = 0;
	const auto verify = [&]
	{
		++checks;
		return true;
	};
	pbd::custom_photo::picture_queue looks;
	const auto mode = pbd::supported_game::practice_mode;
	check(!looks.ready(mode, true, verify) && checks == 0);
	const pbd::custom_wire::drawn worn{3, {7}};
	looks.load({worn});
	check(!looks.ready(pbd::supported_game::versus_mode, true, verify) && checks == 0);
	check(!looks.ready(mode, false, verify) && checks == 0);
	check(looks.ready(mode, true, verify) && checks == 1);
	check(!looks.ready(mode, true, []
		{
			return false;
		}));
	check(looks.begin(worn.value, 1, [](const auto&) { return false; }));
	check(looks.ready(mode, true, verify) && checks == 2);
	looks.finish();
	check(!looks.ready(mode, true, verify) && checks == 2);
	looks.load({worn});
	check(looks.ready(mode, true, verify) && checks == 3);
}

PBD_TEST(PbdCustomPhoto, ASecondPortraitCannotRemoveTheFirst)
{
	const pbd::test::temporary_directory folder;
	const auto target = folder.path / "custom-portrait.png";
	const std::array<std::uint8_t, 4> first{1, 0, 2, 255}, second{3, 4, 5, 6};
	check(pbd::custom_photo::save_picture(target, first));
	check(!pbd::custom_photo::save_picture(target, second));
	std::array<std::uint8_t, 4> saved{};
	std::ifstream input(target, std::ios::binary);
	input.read(reinterpret_cast<char*>(saved.data()), saved.size());
	check(input && saved == first);
	check(!std::filesystem::exists(folder.path / "custom-portrait.png.tmp"));
}

PBD_TEST(PbdCustomPhoto, EncodesTheFramePixelsAsAPortablePng)
{
	using namespace pbd::custom_photo;
	frame value{1, 2, 3, 2, 2, true, {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255}};
	const auto png = encode_png(value);
	check(png.size() > 8);
	int width = 0, height = 0, channels = 0;
	auto* decoded = stbi_load_from_memory(png.data(), static_cast<int>(png.size()), &width, &height, &channels, 4);
	check(decoded && width == 2 && height == 2 && channels == 4);
	const bool identical = std::equal(value.rgba.begin(), value.rgba.end(), decoded);
	stbi_image_free(decoded);
	check(identical);
	value.width = 3;
	check(encode_png(value).empty());
	value.width = 2;
	value.valid = false;
	check(encode_png(value).empty());
}

PBD_TEST(PbdCustomPhoto, PracticePortraitContainsThePlayersSideInsteadOfTheCentre)
{
	using namespace pbd::custom_photo;
	frame source{1, 2, 3, 120, 90, true};
	source.rgba.resize(120 * 90 * 4);
	for (u32 y = 0; y < 90; ++y)
		for (u32 x = 0; x < 120; ++x)
		{
			const auto at = (y * 120 + x) * 4;
			source.rgba[at] = x < 80 ? 255 : 0;
			source.rgba[at + 2] = x < 80 ? 0 : 255;
			source.rgba[at + 3] = 255;
		}
	const auto player = portrait(source, true);
	check(player.valid && player.width == 320 && player.height == 480 && player.generation == 2);
	for (std::size_t at = 0; at < player.rgba.size(); at += 4)
		check(player.rgba[at] == 255 && player.rgba[at + 2] == 0);
	const auto centre = portrait(source);
	check(centre.rgba[centre.rgba.size() - 2] == 255);
	source.valid = false;
	check(!portrait(source, true).valid);
}

PBD_TEST(PbdCustomPhoto, PortraitRequestsRequireAnExplicitCustomPracticeOpening)
{
	const std::string start = R"({"schema":"pbd-practice-start-1","id":"portrait","characterId":"nina_williams","characterRow":13,"costume":0,"stage":0)";
	const std::string look = R"(,"custom":{"items":[65535,65535,65535,65535],"colours":[255,255,255]})";
	const auto parsed = pbd::practice::start::parse(start + look + R"(,"portrait":true})");
	check(parsed.value && parsed.value->portrait && parsed.value->custom);
	check(!pbd::practice::start::parse(start + R"(,"portrait":true})").value);
	check(!pbd::practice::start::parse(start + look + R"(,"portrait":"true"})").value);
	check(!pbd::practice::start::parse(start + look + R"(,"portrait":null})").value);
	const auto ordinary = pbd::practice::start::parse(start + look + "}");
	check(ordinary.value && !ordinary.value->portrait);
}

PBD_TEST(PbdCustomPhoto, PortraitExcludesFightHudAtEveryOutputSize)
{
	using namespace pbd::custom_photo;
	for (const u32 height : {90u, 720u, 1080u})
	{
		frame source{1, 2, 3, height * 16 / 9, height, true};
		source.rgba.resize(source.width * source.height * 4);
		for (u32 y = 0; y < height / 4; ++y)
			for (u32 x = 0; x < source.width; ++x)
				source.rgba[(y * source.width + x) * 4] = 255;
		for (const bool side : {false, true})
		{
			const auto image = portrait(source, !side, side);
			check(image.valid && image.width == 320 && image.height == 480);
			for (std::size_t at = 0; at < image.rgba.size(); at += 4)
				check(image.rgba[at] == 0);
		}
	}
}

PBD_TEST(PbdCustomPhoto, CapturesOneFutureGuestFrameAndPreservesItsIdentity)
{
	using namespace pbd::custom_photo;
	channel capture;
	const auto ticket = capture.request(7, 20);
	check(ticket && !capture.request(7, 20));
	check(!capture.wants_frame(8, 21) && !capture.wants_frame(7, 20));
	check(capture.wants_frame(7, 21) == ticket);
	const std::vector<u8> pixels{10, 20, 30, 0, 40, 50, 60, 0};
	capture.deliver(ticket, 8, 21, pixels, 2, 1, true, true);
	check(!capture.take(ticket));
	capture.deliver(ticket, 7, 21, pixels, 2, 1, true, true);
	check(!capture.wants_frame(7, 22));
	const auto result = capture.take(ticket);
	check(result && result->valid && result->generation == 7 && result->flip == 21 && result->width == 2 && result->height == 1);
	check(result->rgba == std::vector<u8>({30, 20, 10, 255, 60, 50, 40, 255}));
	check(!capture.take(ticket));
	const auto next = capture.request(8, 0);
	check(next > ticket);
	capture.cancel(ticket);
	check(capture.wants_frame(8, 1) == next);
	capture.cancel(next);
	check(!capture.wants_frame(8, 1));
}

PBD_TEST(PbdCustomPhoto, ALookWithoutItsPictureIsTriedAgain)
{
	using namespace pbd::custom_photo;
	const pbd::custom_wire::drawn worn{3, {7}}, same_look{5, {7}}, pictured{6, {7}}, other{4, {8}};
	channel pictures;
	picture_queue looks;
	looks.load({worn, other, same_look, pictured});
	const auto begin = [&]
	{
		return looks.begin(worn.value, 120, [&](const auto& look)
			{
				return look == pictured;
			});
	};
	check(begin() && looks.capturing() == std::vector{worn, same_look}, "one picture serves every slot with the worn look");
	check(looks.waiting() == std::vector{other}, "a look that has its picture is done");
	const auto elsewhere = pictures.request(1, 0);
	pictures.wants_frame(1, 119);
	pictures.cancel(elsewhere);
	check(!looks.poll(pictures, 1) && pictures.request(1, 119), "nothing is asked for before the fade is over");
	pictures.wants_frame(1, 120);
	for (int boundary = 0; boundary < 3; ++boundary)
		check(!looks.poll(pictures, 1) && looks.capturing().size() == 2, "a refused request keeps the looks");
	pictures.cancel(2);
	check(!looks.poll(pictures, 1), "the next request is taken");
	const auto ticket = pictures.wants_frame(1, 123);
	check(ticket, "the renderer is asked for a picture");
	pictures.deliver(ticket, 1, 123, {}, 0, 0, false, false);
	const auto refused = looks.poll(pictures, 1);
	check(refused && !refused->valid, "a failed copy is reported");
	looks.give_back(pictures);
	check(looks.capturing().empty() && looks.waiting() == std::vector{other, worn, same_look}, "the looks wait for another try");
	check(begin(), "a later opening captures them again");
	looks.poll(pictures, 1);
	const std::array<std::uint8_t, 4> pixel{1, 2, 3, 4};
	pictures.deliver(pictures.wants_frame(1, 130), 1, 130, pixel, 1, 1, false, true);
	const auto picture = looks.poll(pictures, 1);
	check(picture && picture->valid && picture->flip == 130);
	looks.finish();
	check(looks.capturing().empty() && looks.waiting() == std::vector{other}, "a look leaves with its picture");
}

PBD_TEST(PbdCustomPhoto, FirstUseAbandonsAMovingOpening)
{
	entry_pose pose;
	check(!observe_practice_fight(pose));
	pose.arm_practice();
	check(!observe_practice_load(pose));
	for (unsigned frame = 0; frame < entry_pose::maximum_opening_boundaries; ++frame)
		check(observe_practice_fight(pose));
	check(!observe_practice_fight(pose));
	pose.arm_practice();
	check(observe_practice_fight(pose));
	pbd::custom_photo::input_serial.fetch_add(1);
	check(!observe_practice_fight(pose));
	pose.arm_practice();
	pose.finish();
	check(!observe_practice_fight(pose));
	for (unsigned phase = 0; phase < 40; ++phase)
		check(observe_versus(pose, scene::round_play, phase) == (phase == battle_phase::round_call));
	check(!observe_versus(pose, scene::character_select, battle_phase::round_call));
}

PBD_TEST(PbdCustomPhoto, HiddenLoadingKeepsItsOpeningUntilVisibleButNeverCapturesHiddenFrames)
{
	entry_pose pose;
	check(!observe_practice_load(pose, false));
	for (unsigned frame = 0; frame < 1200; ++frame)
		check(!observe_practice_fight(pose, false));
	check(observe_practice_fight(pose));
	// Two dispatches per presented frame still leave enough time for the opening fade.
	for (unsigned frame = 0; frame < 250; ++frame)
		check(observe_practice_fight(pose));
	observe_practice_load(pose, false);
	pbd::custom_photo::input_serial.fetch_add(1);
	check(!observe_practice_fight(pose, false));
	check(!observe_practice_fight(pose));
	check(!observe_versus(pose, scene::round_play, battle_phase::round_call, false));
	check(observe_versus(pose, scene::round_play, battle_phase::round_call));
}

PBD_TEST(PbdCustomPhoto, SelectionAndSuppressedInputKeepTheNeutralOpening)
{
	using namespace pbd::custom_photo;
	entry_pose pose;
	check(!observe_practice_load(pose));
	observe_input(pbd::pad_bits::cross, false);
	observe_input(0, true);
	check(observe_practice_fight(pose));
	observe_input(pbd::pad_bits::right, true);
	check(!observe_practice_fight(pose));
	check(!observe_practice_load(pose));
	check(observe_practice_fight(pose));
}

PBD_TEST(PbdCustomPhoto, RejectsOversizedIncompleteAndUnfencedFrames)
{
	using namespace pbd::custom_photo;
	for (unsigned bad = 0; bad < 4; ++bad)
	{
		channel capture;
		const auto ticket = capture.request(1, 0);
		const std::array<u8, 4> pixel{};
		capture.deliver(ticket, 1, 1, pixel, bad == 0 ? 0 : bad == 1 ? 4097 :
														bad == 2     ? 2 :
																	   1,
			1, false, bad != 3);
		const auto result = capture.take(ticket);
		check(result && !result->valid && result->rgba.empty());
	}
}
