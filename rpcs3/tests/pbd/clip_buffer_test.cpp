#include "pbd_test.h"

#include "Emu/PBD/core/display/pbd_clip_buffer.h"
#include "Emu/PBD/platform/display/pbd_clip_checks.h"

#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using namespace pbd::clips;
using pbd::test::check;

PBD_TEST(PbdClipBuffer, AClipNeverTakesTheNameOfAnother)
{
	const auto occupied = [](const std::string& file)
	{
		return file == "Match.mp4" || file == "Match (2).mp4.part";
	};
	check(available_filename("Match", occupied) == "Match (3).mp4", "pending encodes and completed clips both reserve a name");
	check(!available_filename("Match", [](const auto&)
			  {
				  return true;
			  }),
		"exhausted names must never overwrite a clip");
	check(available_filename("Match", [](const auto&)
			  {
				  return false;
			  }) == "Match.mp4",
		"a free filename needs no suffix");
}

PBD_TEST(PbdClipBuffer, AClipsLabelKeepsOnlyWhatAFileNameMayHold)
{
	check(file_label("Ranked Fighter A vs Fighter B") == "Ranked Fighter A vs Fighter B", "a launcher label is kept as written");
	check(file_label("Lobby UNIT-5 vs Fighter B.") == "Lobby UNIT-5 vs Fighter B", "name marks stay; a trailing dot never meets the extension");
	check(file_label("..\\..\\Windows/System32:x*?\"<>|") == "Windows System32 x", "no path separator, drive mark or reserved character survives");
	check(file_label("Practice\t\r\nFighter\xC3\x91") == "Practice Fighter", "control characters and other bytes become one space at most");
	check(file_label(std::string(200, 'a')).size() == 80 && file_label("").empty() && file_label(" . ").empty(), "labels stay short and may be empty");
}

PBD_TEST(PbdClipBuffer, AClipHoldsTheAskedForSecondsFromAKeyframe)
{
	buffer saved;
	saved.seconds(15);
	for (int second = 0; second < 40; ++second)
	{
		auto video = std::make_shared<packet>();
		video->time_us = second * 1'000'000ll;
		video->keyframe = second % 2 == 0;
		video->bytes.resize(100);
		saved.push(video);
		auto sound = std::make_shared<packet>();
		sound->time_us = video->time_us;
		sound->audio = true;
		sound->bytes.resize(10);
		saved.push(sound);
	}
	const auto clip = saved.snapshot();
	check(!clip.empty() && !clip.front()->audio && clip.front()->keyframe, "a clip must start on a video keyframe");
	check(clip.front()->time_us == 24'000'000 && clip.back()->time_us == 39'000'000, "save only the requested last part");
	check(saved.bytes() <= 17 * 110, "the encoded ring must evict old packets");
	saved.clear();
	check(saved.snapshot().empty(), "turning off background recording drops its history");
	saved.push(std::make_shared<packet>());
	check(saved.snapshot().empty(), "never save an undecodable partial GOP");
}

PBD_TEST(PbdClipBuffer, AFileFailureEndsOnlyTheCurrentRecording)
{
	struct output
	{
		bool full;
		unsigned written = 0;
		void append(const packet_ptr&)
		{
			if (full)
				throw std::runtime_error("disk full");
			++written;
		}
	};
	live_recording<output> recording;
	auto frame = std::make_shared<packet>();
	frame->keyframe = true;
	int attempt = 0;
	const auto open = [&](std::int64_t)
	{
		if (++attempt == 1)
			throw std::runtime_error("folder unavailable");
		return std::make_unique<output>(output{attempt == 2});
	};
	int failures = 0, files = 0;
	const auto failed = [&](std::unique_ptr<output> file)
	{
		++failures;
		files += file != nullptr;
	};
	for (int i = 0; i < 2; ++i)
	{
		recording.start();
		check(recording.append(frame, open, failed));
		check(!recording.active() && failures == i + 1);
		check(files == i, "only a file that opened is handed over, with what it holds");
	}
	recording.start();
	frame->keyframe = false;
	check(!recording.append(frame, open, failed));
	check(recording.active() && attempt == 2);
	frame->keyframe = true;
	check(recording.append(frame, open, failed));
	frame->keyframe = false;
	check(!recording.append(frame, open, failed));
	auto saved = recording.stop();
	check(saved && saved->written == 2 && !recording.active());
}

PBD_TEST(PbdClipBuffer, AnEncoderThatDoesNotStartLeavesTheNextOneItsTurn)
{
	std::vector<int> tried;
	int failures = 0;
	const std::vector<int> encoders{1, 2, 3};
	const auto failed = [&]
	{
		++failures;
	};
	const auto only = [&](int works)
	{
		tried.clear();
		failures = 0;
		return start_first(encoders, [&](int encoder)
			{
				tried.push_back(encoder);
				require(encoder == works);
			},
			failed);
	};
	check(only(2) && tried == std::vector{1, 2} && failures == 1, "the second encoder runs when the first does not start");
	check(only(1) && tried == std::vector{1} && !failures, "an encoder that starts is the only one touched");
	check(!only(4) && tried == encoders && failures == 3, "no encoder that starts means no recording");
}
