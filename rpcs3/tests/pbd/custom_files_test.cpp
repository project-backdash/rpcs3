#include "custom_catalogue_fixture.h"
#include "failing_allocations.h"
#include "pbd_test_directory.h"
#include "release_on_exit.h"

#include "Emu/PBD/core/customs/pbd_custom_files.h"
#include "Emu/PBD/core/customs/pbd_picture_facing.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/util/pbd_small_file.h"
#include "Emu/PBD/emulator/customs/pbd_costume_panel.h"
#include "Emu/PBD/emulator/customs/pbd_custom_photo.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <latch>
#include <memory>
#include <utility>

namespace
{
	using namespace pbd::custom_wire;
	using pbd::test::check;
	using pbd::test::custom_table;
	using pbd::test::custom_table_text;
} // namespace

PBD_TEST(PbdCustomFiles, CustomizeUsesTheLaunchersPackedLookAndExactResultKeys)
{
	const pbd::test::custom_catalogue_scope fixture;
	const pbd::test::temporary_directory work;
	const auto& picture_path = work.path;
	const auto picture_dir = pbd::json::quoted(pbd::env::to_utf8(picture_path));
	const std::string request =
		R"({"schema":"pbd-customize-request-1","id":"01234567-89ab-cdef-0123-456789abcdef","characterId":"armor_king","slot":3,"filled":[3,4],"bytes":"4d0065006600670068ff0308","pictureDir":)" +
		picture_dir + "}";
	const auto parsed = pbd::custom_files::parse_customize(request);
	check(parsed && parsed->slot == 3);
	check(parsed->start.row == 77 && parsed->start.items[0] == 101);
	const auto text = pbd::custom_files::result(*parsed, "saved", 5, parsed->start);
	const auto result = pbd::json::json_parser(text).parse();
	check(result.value && result.value->fields.size() == 5);
	check(result.value->find("slot")->text == "5" && result.value->find("bytes")->text == "4d0065006600670068ff0308");
	check(pbd::custom_files::result(*parsed, "cancelled").find("bytes") == std::string::npos);
	check(pbd::custom_files::result(*parsed, "saved", 5, look{0}).find("unavailable") != std::string::npos);
	for (const auto pair : {std::pair{"[3,4]", "[4,3]"}, {"[3,4]", "[3,3]"}, {"\"slot\":3", "\"slot\":11"},
			 {"armor_king", "nina_williams"}, {"4d0065", "4d0000"}, {picture_dir.c_str(), "\"relative\""}})
	{
		auto invalid = request;
		const auto at = invalid.find(pair.first);
		check(at != std::string::npos);
		invalid.replace(at, std::string_view(pair.first).size(), pair.second);
		check(!pbd::custom_files::parse_customize(invalid));
	}
	check(!pbd::custom_files::parse_customize(request + std::string(8192, ' ')));
}

PBD_TEST(PbdCustomFiles, CustomizeReopensAndSavesARolledAura)
{
	const pbd::test::custom_catalogue_scope fixture;
	const pbd::test::temporary_directory work;
	const auto& picture_path = work.path;
	const auto picture_dir = pbd::json::quoted(pbd::env::to_utf8(picture_path));
	const auto aura = static_cast<u16>(0x0d00 | pbd::test::fixture_aura);
	const std::string encoded = "4dffffffffffff0d61ffffff";
	const std::string request =
		R"({"schema":"pbd-customize-request-1","id":"01234567-89ab-cdef-0123-456789abcdef","characterId":"armor_king","slot":2,"filled":[2],"bytes":")" +
		encoded + R"(","pictureDir":)" + picture_dir + "}";
	const auto parsed = pbd::custom_files::parse_customize(request);
	check(parsed && parsed->start.items[3] == aura);
	const auto text = pbd::custom_files::result(*parsed, "saved", 2, parsed->start);
	const auto result = pbd::json::json_parser(text).parse();
	check(result.value && result.value->find("state")->text == "saved" && result.value->find("bytes")->text == encoded);
}

PBD_TEST(PbdCustomFiles, ReplacingAResultIsAtomicAndBounded)
{
	const pbd::test::temporary_directory work;
	const auto path = work.path / "customize-result.json";
	check(pbd::custom_files::commit_result(path, "old"));
	check(pbd::custom_files::commit_result(path, "new"));
	check(pbd::small_file::read(path, 8).value == "new");
	check(!pbd::custom_files::commit_result(path, std::string(8193, 'x')));
	check(pbd::small_file::read(path, 8).value == "new");
	// A temporary file a crash left does not stop the next result, and a result that cannot be published leaves none.
	const auto temporary = work.path / "customize-result.json.tmp";
	std::ofstream(temporary, std::ios::binary) << "a crash cut this result short";
	check(pbd::custom_files::commit_result(path, "newer") && pbd::small_file::read(path, 8).value == "newer");
	check(!std::filesystem::exists(temporary));
	std::filesystem::remove(path);
	std::filesystem::create_directory(path);
	check(!pbd::custom_files::commit_result(path, "refused") && !std::filesystem::exists(temporary));
}

PBD_TEST(PbdCustomFiles, PracticeLabelsStayLocalAndCannotCreateATableLook)
{
	const pbd::test::temporary_directory work;
	const auto path = work.path / "practice-looks.json";
	const auto write = [&](const std::string& text)
	{
		std::ofstream file(path, std::ios::binary | std::ios::trunc);
		file << text;
		file.close();
		check(file);
	};
	write(R"({"schema":"pbd-practice-looks-1","table":")" + custom_table_text(custom_table()) +
		  R"(","labels":[{"row":77,"slot":3,"name":"Rose"},{"row":77,"slot":4,"name":"Missing"}]})");
	const auto read = pbd::custom_files::read_practice(path);
	check(read.table == custom_table() && read.labels.size() == 1);
	check(read.labels[0].name == "Rose" && !read.labels[0].picture_path);
	write(R"({"schema":"pbd-practice-looks-1","table":"malformed","labels":[{"row":77,"slot":3,"name":"Rose"}]})");
	const auto invalid = pbd::custom_files::read_practice(path);
	check(invalid.table.empty() && invalid.labels.empty());
}

PBD_TEST(PbdCustomFiles, ShopExitKeepsTheRequestedSlot)
{
	const pbd::test::custom_catalogue_scope fixture;
	pbd::custom_files::customize request;
	request.id = "01234567-89ab-cdef-0123-456789abcdef";
	request.slot = 10;
	request.start = look{77};
	pbd::test::check_bytes(pbd::custom_files::result(request, "saved", request.slot, request.start),
		R"({"schema":"pbd-customize-result-1","id":"01234567-89ab-cdef-0123-456789abcdef",)"
		R"("state":"saved","slot":10,"bytes":"4dffffffffffffffffffffff"})"
		"\n");
}

PBD_TEST(PbdCustomFiles, AnIncompleteExitPublishesNoSlotAndNoLook)
{
	const pbd::test::custom_catalogue_scope fixture;
	pbd::custom_files::customize request;
	request.id = "01234567-89ab-cdef-0123-456789abcdef";
	request.start = look{77};
	constexpr auto unavailable = R"({"schema":"pbd-customize-result-1","id":"01234567-89ab-cdef-0123-456789abcdef",)"
								 R"("state":"unavailable"})"
								 "\n";
	using pbd::custom_files::result, pbd::test::check_bytes;
	check_bytes(result(request, "saved", 1), unavailable);
	check_bytes(result(request, "saved", 1, look{0}), unavailable);
	for (const auto slot : {0u, 11u})
		check_bytes(result(request, "saved", slot, request.start), unavailable);
	check_bytes(result(request, "unavailable", 1, request.start), unavailable);
}

PBD_TEST(PbdCustomFiles, PortraitHasOneFixedCropAndABoundedPixelCount)
{
	using namespace pbd::custom_photo;
	frame source{7, 8, 9, 1280, 720, true};
	source.rgba.resize(source.width * source.height * 4, 255);
	const auto cropped = portrait(source);
	check(cropped.valid && cropped.width == 320 && cropped.height == 480 && cropped.rgba.size() == 320 * 480 * 4);
	check(cropped.ticket == 7 && cropped.generation == 8 && cropped.flip == 9);
	check(std::all_of(cropped.rgba.begin(), cropped.rgba.end(), [](auto byte)
		{
			return byte == 255;
		}));
	source.valid = false;
	check(!portrait(source).valid);
}

PBD_TEST(PbdCustomFiles, CompactPicturesLoadForCustomAndDefaultCards)
{
	using namespace pbd::custom_photo;
	frame source{1, 1, 1, 320, 480, true};
	source.rgba.resize(320 * 480 * 4);
	u32 seed = 1;
	for (auto& byte : source.rgba)
	{
		seed = seed * 1664525u + 1013904223u;
		byte = seed >> 24;
	}
	const auto jpeg = encode_jpeg(source, 1);
	check(jpeg.size() >= 4 && jpeg.size() <= 30 * 1024 && jpeg[0] == 0xff && jpeg[1] == 0xd8);
	check(pbd::picture_facing::taken_on(jpeg) == 1);
	auto retagged = jpeg;
	pbd::picture_facing::record(retagged, 0);
	check(retagged.size() == jpeg.size() && !pbd::picture_facing::taken_on(retagged));
	pbd::picture_facing::record(retagged, 1);
	check(retagged == jpeg);
	check(pbd::picture_facing::mirrored(jpeg, 0) && !pbd::picture_facing::mirrored(jpeg, 1));
	const pbd::test::temporary_directory work;
	const auto& root = work.path;
	for (const auto* name : {"armor_king-03.jpg", "costume-77.jpg"})
	{
		std::ofstream file(root / name, std::ios::binary | std::ios::trunc);
		file.write(reinterpret_cast<const char*>(jpeg.data()), jpeg.size());
		file.close();
		check(file);
	}
	check(pbd::custom_files::picture(root / "armor_king-03.png") == jpeg);
	const auto path = root / "practice-looks.json";
	{
		std::ofstream file(path, std::ios::binary | std::ios::trunc);
		file << R"({"schema":"pbd-practice-looks-1","table":")" << custom_table_text(custom_table())
			 << R"(","labels":[{"row":77,"slot":3,"name":"Rose","picture":)"
			 << pbd::json::quoted(pbd::env::to_utf8(root / "armor_king-03.jpg"))
			 << R"(}],"costumePictures":)" << pbd::json::quoted(pbd::env::to_utf8(root)) << "}";
	}
	const auto read = pbd::custom_files::read_practice(path);
	check(read.labels.size() == 85 && read.labels[0].picture_path && read.labels[78].picture_path);
	pbd::costume_panel::snapshot view{100, true, true};
	view.cards = {{look{77}, 0, 2}, {look{77}, 0, {}}};
	pbd::costume_panel::add_labels(view, read.labels);
	check(!view.cards[0].picture && !view.cards[1].picture);
	pbd::costume_panel::detail::picture_cache cache;
	cache.publish(view, {});
	cache.wait();
	const auto shown = cache.load();
	for (const auto& card : shown.cards)
		check(card.picture && *card.picture == jpeg);
}

PBD_TEST(PbdCustomFiles, PictureFacingKeepsOneImageAndMirrorsOnlyAcrossSides)
{
	using namespace pbd::picture_facing;
	for (std::uint32_t side = 0; side < 2; ++side)
	{
		std::vector<std::uint8_t> jpeg{0xff, 0xd8, 0xff, 0xd9};
		record(jpeg, side);
		check(jpeg.size() == 4 + marker_bytes && taken_on(jpeg) == side);
		check(!mirrored(jpeg, side) && mirrored(jpeg, 1 - side));
		jpeg[14] = 2;
		check(taken_on(jpeg) == 0);
	}
	check(taken_on({}) == 0);
	const std::array<std::uint8_t, 4> legacy{0xff, 0xd8, 0xff, 0xd9};
	check(!mirrored(legacy, 0) && mirrored(legacy, 1));
}

PBD_TEST(PbdCustomFiles, OnlinePicturesFollowLocalIdentityOnEitherSideAndRefreshWhileOpen)
{
	const pbd::test::custom_catalogue_scope fixture;
	const pbd::test::temporary_directory work;
	const auto& root = work.path;
	const auto index = root / "picture-looks.json";
	std::filesystem::create_directories(root / "photos");
	const look saved{77, {101, 102, 103, 104}, {static_cast<std::int8_t>(255), 3, 8}};
	{
		std::ofstream file(index);
		file << R"({"schema":"pbd-custom-pictures-1","looks":[{"slot":3,"bytes":"4d0065006600670068ff0308"}]})";
	}
	const std::vector<u8> jpeg{0xff, 0xd8, 0xff, 0xd9};
	{
		std::ofstream file(root / "photos" / "costume-77.jpg", std::ios::binary);
		file.write(reinterpret_cast<const char*>(jpeg.data()), jpeg.size());
	}
	pbd::costume_panel::detail::picture_cache cache;
	for (u32 side = 0; side < 2; ++side)
	{
		pbd::costume_panel::snapshot view{100 + side, true, true, side};
		view.cards = {{look{77}, 0, {}}, {saved, 0, 2}, {look{77}, 0, 2}};
		cache.publish(view, index);
		cache.wait();
		const auto before = cache.load();
		check(before.cards[0].picture && *before.cards[0].picture == jpeg);
		check(!before.cards[1].picture && !before.cards[2].picture);
		{
			std::ofstream file(root / "photos" / "armor_king-03.jpg", std::ios::binary);
			file.write(reinterpret_cast<const char*>(jpeg.data()), jpeg.size());
		}
		pbd::custom_photo::published_pictures.fetch_add(1, std::memory_order_release);
		cache.publish(view, index);
		cache.wait();
		const auto after = cache.load();
		check(after.open && after.side == side && after.cards[1].picture && *after.cards[1].picture == jpeg);
		check(!after.cards[2].picture, "A mismatching online look never borrows the local slot's photo");
		std::filesystem::remove(root / "photos" / "armor_king-03.jpg");
	}
}

PBD_TEST(PbdCustomFiles, AShortPortraitRowCannotReplaceTheRequestedCards)
{
	using namespace pbd::costume_panel;
	pbd::costume_panel::detail::picture_cache cache([](const auto&, auto& row)
		{
			row[0].picture = std::make_shared<const std::vector<u8>>(4, 42);
			row.pop_back();
		});
	snapshot input{42, true, true};
	input.cards = {{look{77}, 0, {}}, {look{78}, 0, {}}};
	cache.publish(input, "picture-looks.json");
	cache.wait();
	const auto view = cache.load();
	check(view.cards.size() == 2 && !view.cards[0].picture);
}

PBD_TEST(PbdCustomFiles, ABlockedPictureReadCannotHoldThePanelOrReplaceANewerLook)
{
	using namespace pbd::costume_panel;
	std::latch release{1};
	int reads = 0;
	pbd::costume_panel::detail::picture_cache cache([&](const auto&, auto& cards)
		{
			if (++reads == 1)
				release.wait();
			cards[0].picture = std::make_shared<const std::vector<u8>>(1024 * 1024, static_cast<u8>(cards[0].look.row));
		});
	snapshot input{42, true, true};
	input.cards = {{look{77}, 0, {}}};
	pbd::test::release_on_exit unblock([&]
		{
			release.count_down();
			cache.wait();
		});
	cache.publish(input, {});
	check(!cache.wait_for_read(), "a request without a picture path needs no reader");
	cache.publish(input, "picture-looks.json");
	check(cache.wait_for_read(), "portrait reader did not start");
	input.cards[0].look.row = 78;
	for (int i = 0; i < 100; ++i)
		cache.publish(input, "picture-looks.json");
	const auto pending = cache.load();
	unblock.finish();
	check(pending.cards[0].look.row == 78 && !pending.cards[0].picture);
	const auto image = cache.load().cards[0].picture;
	check(image && image->front() == 78 && reads == 2);
	const auto serial = cache.revision();
	const std::filesystem::path index = "picture-looks.json";
	{
		pbd::test::failing_allocations fail;
		for (int i = 0; i < 100; ++i)
			cache.publish({42, true, true}, index, &input.cards);
	}
	cache.wait();
	check(cache.revision() == serial && reads == 2 && cache.load().cards[0].picture == image);
	input.open = false;
	cache.publish(input, "picture-looks.json");
	check(cache.load().cards[0].picture == image);
	input.open = true;
	cache.publish(input, "picture-looks.json");
	cache.wait();
	check(reads == 3, "opening refreshes unchanged cards");
}

PBD_TEST(PbdCustomFiles, ClosingThePanelReleasesTheOwnerDuringAPortraitRead)
{
	using namespace pbd::costume_panel;
	struct read_state
	{
		std::latch release{1}, completed{1};
		bool kept = false;
	};
	const auto state = std::make_shared<read_state>();
	pbd::test::release_on_exit unblock([&]
		{
			state->release.count_down();
		});
	{
		pbd::costume_panel::detail::picture_cache cache([state](const auto& path, auto& row)
			{
				state->release.wait();
				pbd::test::release_on_exit done([&]
					{
						state->completed.count_down();
					});
				state->kept = path == "picture-looks.json" && !row.empty() && row.front().look.row == 77;
			});
		snapshot input{42, true, true};
		input.cards = {{look{77}, 0, {}}};
		cache.publish(input, "picture-looks.json");
		check(cache.wait_for_read(), "portrait reader did not start");
		cache.publish({}, {});
	}
	unblock.finish();
	state->completed.wait();
	check(state->kept);
}

PBD_TEST(PbdCustomFiles, AStalledPracticePhotoSaveDoesNotHoldShutdown)
{
	namespace photo = pbd::custom_photo::detail;
	struct save_state
	{
		std::latch writing{1}, release{1}, completed{1};
		unsigned calls = 0;
	};
	const auto state = std::make_shared<save_state>();
	pbd::test::release_on_exit unblock([&]
		{
			state->release.count_down();
		});
	{
		photo::writer writer([state](const photo::job&)
			{
				++state->calls;
				state->writing.count_down();
				state->release.wait();
				state->completed.count_down();
			},
			std::chrono::milliseconds::zero());
		check(writer.add({}));
		state->writing.wait();
		check(writer.add({}) && writer.add({}) && !writer.add({}));
	}
	unblock.finish();
	state->completed.wait();
	check(state->calls == 1);
}

PBD_TEST(PbdCustomFiles, FirstUsePicturesKeepTheExactSlotAndCostumeIdentity)
{
	const pbd::test::custom_catalogue_scope fixture;
	const pbd::test::temporary_directory work;
	const auto path = work.path / "picture-looks.json";
	{
		std::ofstream file(path);
		file
			<< R"({"schema":"pbd-custom-pictures-1","looks":[{"slot":3,"bytes":"0d006bffffffffffff02ffff"},{"slot":11,"bytes":"0d006bffffffffffff02ffff"},{"slot":4,"bytes":"0d006bffffffffffff02ffff"}]})";
	}
	const auto read = pbd::custom_files::read_picture_looks(path);
	check(read.size() == 2 && read[0].slot == 3 && read[1].slot == 4);
	check(read[0].value[0] == 13 && read[0].value[2] == 107 && read[0].value[9] == 2);
	{
		std::ofstream file(path);
		file << R"({"schema":"pbd-custom-pictures-1","looks":[],"captureDefaults":true})";
	}
	const auto defaults = pbd::custom_files::read_picture_looks(path);
	check(defaults.size() == 84);
	check(defaults[13].slot == 0 && defaults[13].value == pbd::custom_wire::pack(pbd::custom_look::look{13}));
	{
		std::ofstream file(path);
		file << R"({"schema":"pbd-custom-pictures-2","looks":[]})";
	}
	check(pbd::custom_files::read_picture_looks(path).empty());
}
