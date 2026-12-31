#include "pbd_test.h"
#include "pbd_test_directory.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/platform/display/pbd_clip_colours.h"
#include "Emu/PBD/platform/display/pbd_clip_saver.h"
#include "Emu/PBD/platform/display/pbd_clip_writer.h"
#include "util/pbd_clips.h"

extern "C"
{
#include <libavformat/avformat.h>
}

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using pbd::test::check;

namespace
{
	using namespace pbd::clips;

	// An H.264 decoder configuration record with one short parameter set of each kind; the MP4 writer copies it as it is.
	const std::vector<std::uint8_t> h264{1, 66, 0xc0, 31, 0xff, 0xe1, 0, 4, 0x67, 66, 0xc0, 31, 1, 0, 2, 0x68, 0xce};

	std::unique_ptr<mp4> open_recording(const pbd::test::temporary_directory& directory)
	{
		options config;
		config.folder = pbd::env::to_utf8(directory.path);
		return open_file(config, true, {1280, 720}, h264, {}, 0);
	}

	std::vector<packet_ptr> one_second()
	{
		std::vector<packet_ptr> packets;
		for (int i = 0; i < 60; ++i)
		{
			auto frame = std::make_shared<packet>();
			frame->bytes.assign(100, static_cast<std::uint8_t>(i));
			frame->time_us = i * 1'000'000ll / 60;
			frame->duration_us = 1'000'000 / 60;
			frame->keyframe = i == 0;
			packets.push_back(std::move(frame));
		}
		return packets;
	}

	void write_second(mp4& file)
	{
		for (const auto& frame : one_second())
			file.append(frame);
	}

	std::string bytes(const std::filesystem::path& path)
	{
		std::ifstream file(path, std::ios::binary);
		return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
	}

	std::size_t files_in(const std::filesystem::path& directory)
	{
		return static_cast<std::size_t>(std::count_if(std::filesystem::directory_iterator(directory), {}, [](const auto& entry)
			{
				return entry.is_regular_file();
			}));
	}
} // namespace

PBD_TEST(PbdClipWriter, AFinishedRecordingTakesItsName)
{
	const pbd::test::temporary_directory directory;
	const auto file = open_recording(directory);
	write_second(*file);
	const auto written = file->finish();
	check(written.complete && written.path == file->destination && bytes(written.path).find("moov") != std::string::npos);
	check(files_in(directory.path) == 1, "no partial file is left behind");
}

PBD_TEST(PbdClipWriter, OnlyShortClipsMoveTheIndexAheadOfTheMedia)
{
	for (const bool recording : {false, true})
	{
		const pbd::test::temporary_directory directory;
		pbd::clips::options config;
		config.folder = pbd::env::to_utf8(directory.path);
		const auto file = pbd::clips::open_file(config, recording, {1280, 720}, h264, {}, 0);
		write_second(*file);
		const auto contents = bytes(file->finish().path);
		const auto index = contents.find("moov"), media = contents.find("mdat");
		check(index != std::string::npos && media != std::string::npos);
		check((media < index) == recording);
	}
}

PBD_TEST(PbdClipWriter, AFileNamesTheColoursOfItsPictures)
{
	const pbd::test::temporary_directory directory;
	const auto file = open_recording(directory);
	write_second(*file);
	// Primaries, transfer function and matrix, each 1 for BT.709, and no mark for the full range.
	constexpr char colours[] = "colrnclx\0\1\0\1\0\1\0";
	check(bytes(file->finish().path).find(std::string(colours, sizeof(colours) - 1)) != std::string::npos);
}

// Red, green and blue in BT.709 with limited range, at both picture shapes.
PBD_TEST(PbdClipWriter, PicturesAreConvertedToTheColoursOfTheFile)
{
	struct colour
	{
		std::array<std::uint8_t, 4> rgba;
		std::array<int, 3> yuv;
	};
	constexpr int width = 1280, height = 720;
	for (const auto& [rgba, yuv] :
		{colour{{255, 0, 0, 255}, {63, 102, 240}}, colour{{0, 255, 0, 255}, {173, 42, 26}}, colour{{0, 0, 255, 255}, {32, 240, 118}}})
	{
		std::vector<std::uint8_t> picture(std::size_t{4} * width * height);
		for (std::size_t i = 0; i < picture.size(); ++i)
			picture[i] = rgba[i % 4];
		for (const int wide : {1280, 960})
		{
			const std::unique_ptr<SwsContext, decltype(&sws_freeContext)> scaler(
				sws_getContext(width, height, AV_PIX_FMT_RGBA, wide, height, AV_PIX_FMT_NV12, SWS_FAST_BILINEAR, nullptr, nullptr, nullptr), &sws_freeContext);
			check(scaler && convert_to_clip_colours(*scaler));
			std::vector<std::uint8_t> luma(std::size_t{1} * wide * height), chroma(luma.size() / 2);
			const std::uint8_t* const source[]{picture.data(), nullptr, nullptr, nullptr};
			const int stride[]{4 * width, 0, 0, 0}, pitches[]{wide, wide, 0, 0};
			std::uint8_t* const target[]{luma.data(), chroma.data(), nullptr, nullptr};
			check(sws_scale(scaler.get(), source, stride, 0, height, target, pitches) == height);
			const std::array<int, 3> seen{luma[luma.size() / 2], chroma[chroma.size() / 2], chroma[chroma.size() / 2 + 1]};
			for (std::size_t i = 0; i < seen.size(); ++i)
				check(std::abs(seen[i] - yuv[i]) <= 2, "a player that reads BT.709 shows another colour");
		}
	}
}

PBD_TEST(PbdClipWriter, AnotherRecordersPartSurvivesAnOpenAttempt)
{
	const pbd::test::temporary_directory directory;
	const auto part = directory.path / "match.mp4.part";
	std::ofstream(part, std::ios::binary) << "recording";
	bool refused = false;
	try
	{
		mp4 second(directory.path / "match.mp4", {1280, 720}, h264, {}, 0, true);
	}
	catch (const std::runtime_error&)
	{
		refused = true;
	}
	check(refused && bytes(part) == "recording");
}

PBD_TEST(PbdClipWriter, AFileCreatedDuringRecordingKeepsItsContents)
{
	const pbd::test::temporary_directory directory;
	const auto file = open_recording(directory);
	write_second(*file);
	std::ofstream(file->destination, std::ios::binary) << "earlier clip";
	const auto written = file->finish();
	check(bytes(file->destination) == "earlier clip");
	check(written.complete && written.path != file->destination && bytes(written.path).find("moov") != std::string::npos);
}

PBD_TEST(PbdClipWriter, ARecordingWhoseNameIsTakenIsKeptUnderAnother)
{
	const pbd::test::temporary_directory directory;
	const auto file = open_recording(directory);
	write_second(*file);
	// No file can replace a folder.
	std::filesystem::create_directory(file->destination);
	const auto written = file->finish();
	check(written.complete && written.path != file->destination && written.path.extension() == ".mp4");
	check(bytes(written.path).find("moov") != std::string::npos && files_in(directory.path) == 1);
}

PBD_TEST(PbdClipWriter, ARecordingThatCannotBeFinishedIsKept)
{
	const pbd::test::temporary_directory directory;
	const auto file = open_recording(directory);
	write_second(*file);
	// The disk fills up: what was written stays, and nothing after it arrives.
	avio_flush(file->format->pb);
	file->format->pb->error = AVERROR(ENOSPC);
	const auto written = file->finish();
	check(!written.complete && written.path.extension() == ".mp4");
	check(pbd::env::to_utf8(written.path.stem()).ends_with("(unfinished)"), "the name says that the file is not whole");
	check(bytes(written.path).find(std::string(100, '\x3b')) != std::string::npos, "the last frame that reached the disk is still there");
	check(files_in(directory.path) == 1);
}

PBD_TEST(PbdClipWriter, ARecordingWithoutAPictureLeavesNoFile)
{
	const pbd::test::temporary_directory directory;
	const auto file = open_recording(directory);
	const auto written = file->finish();
	check(!written.complete && written.path.empty() && files_in(directory.path) == 0);
}

PBD_TEST(PbdClipWriter, ClosingDoesNotWaitForAParkedRecorderWorker)
{
	using namespace std::chrono_literals;
	std::promise<void> release;
	auto parked = std::make_shared<std::promise<void>>();
	auto entered = parked->get_future();
	auto closed = std::async(std::launch::async, [parked, resume = release.get_future().share()]
		{
			recorder capture({}, [parked, resume, first = true](status) mutable
				{
					if (std::exchange(first, false))
						parked->set_value();
					resume.wait();
				});
			capture.stop();
		});
	const bool stalled = entered.wait_for(10s) == std::future_status::ready;
	const bool returned = closed.wait_for(3s) == std::future_status::ready;
	release.set_value();
	closed.get();
	check(stalled && returned, "stop and destruction must return with the worker still parked");
}

// The game closes while a clip is being written: the clip is finished and the player still learns its name.
PBD_TEST(PbdClipWriter, AClipUnderWayAtTheEndIsReported)
{
	const pbd::test::temporary_directory directory;
	int reported = 0;
	clip_saver saver([](const clip_saver::job& clip)
		{
			return open_file(clip.config, false, {1280, 720}, clip.h264, {}, 0);
		},
		[&]
		{
			++reported;
		});
	options config;
	config.folder = pbd::env::to_utf8(directory.path);
	check(saver.add({config, one_second(), h264}));
	saver.finish();
	const auto clip = saver.take();
	check(reported == 1 && clip && clip->error.empty() && files_in(directory.path) == 1);
	check(std::filesystem::exists(pbd::env::from_utf8(clip->saved)));
	check(!saver.take(), "a result is told once");
	check(!saver.add({config, one_second(), h264}), "a stopped writer cannot promise another file");
}

PBD_TEST(PbdClipWriter, EachOfTwoClipsWrittenAtTheEndIsReported)
{
	const pbd::test::temporary_directory directory;
	int opened = 0;
	clip_saver saver([&](const clip_saver::job& clip)
		{
			if (++opened == 1)
				throw std::runtime_error("no folder");
			return open_file(clip.config, false, {1280, 720}, clip.h264, {}, 0);
		},
		[] {});
	options config;
	config.folder = pbd::env::to_utf8(directory.path);
	check(saver.add({config, one_second(), h264}));
	check(saver.add({config, one_second(), h264}));
	saver.finish();
	const auto first = saver.take();
	check(first && !first->error.empty(), "the first clip's failure is told");
	const auto second = saver.take();
	check(second && second->error.empty() && !second->saved.empty(), "and so is the second clip's file");
	check(!saver.take());
}

PBD_TEST(PbdClipWriter, AClipKeepsEarlierPicturesWhenTheNextPacketFails)
{
	const pbd::test::temporary_directory directory;
	clip_saver saver([&](const clip_saver::job&)
		{
			auto file = open_recording(directory);
			write_second(*file);
			avio_flush(file->format->pb);
			file->format->pb->error = AVERROR(ENOSPC);
			return file;
		},
		[] {});
	auto next = std::make_shared<packet>();
	next->time_us = 1'000'000;
	next->duration_us = 16'667;
	next->bytes.resize(128 * 1024);
	check(saver.add({options{}, {next}, h264}));
	saver.finish();
	const auto clip = saver.take();
	check(clip && clip->saved.empty() && !clip->error.empty());
	check(files_in(directory.path) == 1);
	const auto file = std::filesystem::directory_iterator(directory.path)->path();
	check(pbd::env::to_utf8(file.stem()).ends_with("(unfinished)"));
	check(bytes(file).find(std::string(100, '\x3b')) != std::string::npos);
}

PBD_TEST(PbdClipWriter, AClipThatCannotBeWrittenIsReportedToo)
{
	clip_saver saver([](const clip_saver::job&) -> std::unique_ptr<mp4>
		{
			throw std::runtime_error("no folder");
		},
		[] {});
	check(saver.add({options{}, one_second(), h264}));
	saver.finish();
	const auto clip = saver.take();
	check(clip && clip->saved.empty() && !clip->error.empty());
}

PBD_TEST(PbdClipWriter, AFailedCompletionNoticeLeavesTheSaverRunning)
{
	unsigned calls = 0;
	clip_saver saver([](const clip_saver::job&) -> std::unique_ptr<mp4> { throw std::runtime_error("no folder"); },
		[&] { if (++calls == 1) throw std::bad_alloc{}; });
	check(saver.add({}) && saver.add({}));
	saver.finish();
	check(calls == 2 && saver.take() && saver.take());
}
