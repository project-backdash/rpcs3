#include "pbd_test_directory.h"
#include "Emu/PBD/core/rollback/pbd_rewind_ranges.h"
#include "Emu/PBD/core/session/pbd_atrac_failure.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <functional>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <vector>

using pbd::test::check;
using namespace pbd::atrac_failure;

namespace
{
	sample rejected_unit()
	{
		sample s;
		s.guest = 0x400e2fd0;
		s.unit_length = s.packet_length = 688;
		s.ffmpeg_error = -1094995529;
		s.ps3_error = 0x80612281;
		s.scene = 8;
		s.tick = 129768;
		s.rate = 48000;
		s.channels = 2;
		std::array<std::uint8_t, 688> bytes{};
		for (std::size_t i = 0; i < bytes.size(); ++i)
			bytes[i] = static_cast<std::uint8_t>(i);
		s.packet_hex = hex(bytes);
		return s;
	}
} // namespace

PBD_TEST(PbdAtracFailure, RestoringGameStateLeavesRejectedAudioUnitsAlone)
{
	using pbd::game_address::static_ranges;
	using pbd::game_address::undo_deny;
	const auto size = rejected_unit().unit_length;
	for (const auto start : {0x400e2fd0u, 0x400e4550u, 0x400e62e0u})
	{
		const auto end = start + size;
		for (const auto& [low, high] : static_ranges)
			check(end <= low || start >= high);
		check(std::any_of(undo_deny.begin(), undo_deny.end(), [&](const auto& range)
			{
				return range.first <= start && end <= range.second;
			}));
	}
}

PBD_TEST(PbdAtracFailure, RejectedUnitFixtureKeepsEveryByteAndContext)
{
	recorder r;
	r.open(7, 0x45c04780, 1000);
	std::string line;
	r.record(7, 0x45c04780, 9, 876000, rejected_unit, [&](const auto& value)
		{
			line = value;
		});
	check(line.starts_with("{\"type\":\"atrac_failure\",\"schema\":2,\"record\":1,\"limit\":4,"));
	check(line.ends_with("\"}"));
	check(line.find("\"open_age_us\":875000") != std::string::npos);
	check(line.find("\"ffmpeg_error\":-1094995529,\"ps3_error\":2153849473") != std::string::npos);
	check(line.find("\"scene\":8,\"phase\":\"load\",\"tick\":129768,\"replay_pass\":0") != std::string::npos);
	check(line.find("\"packet_complete\":true,\"sample_time\":\"after_send_error\",\"packet_hex\":") != std::string::npos);
	const auto expected = rejected_unit().packet_hex;
	check(expected.size() == 1376 && expected.starts_with("0001020304050607") && expected.ends_with("acadaeaf"));
	check(line.find("unit_hex") == std::string::npos && line.find("unit_readable") == std::string::npos,
		"the access unit in guest memory is not copied a second time");
	check(line.find("\"packet_hex\":\"" + expected + "\"") != std::string::npos);
}

PBD_TEST(PbdAtracFailure, FourRecordsAcrossHandlesAndNoObservationAfterBound)
{
	recorder r;
	unsigned reads = 0, writes = 0;
	for (unsigned i = 0; i < 100; ++i)
	{
		r.open(1, i + 1, 0);
		r.record(1, i + 1, 1, 10, [&]
			{
				++reads;
				return rejected_unit();
			},
			[&](const auto&)
			{
				++writes;
			});
		r.close(1, i + 1);
	}
	check(reads == 4 && writes == 4);
	r.record(2, 1, 1, 10, [&]
		{
			++reads;
			return rejected_unit();
		},
		[&](const auto&)
		{
			++writes;
		});
	check(reads == 5 && writes == 5);
}

PBD_TEST(PbdAtracFailure, ReenteredCommandIsOnceAndReopenedHandleHasNewLifetime)
{
	recorder r;
	r.open(0, 1, 100);
	check(r.claim(0, 1, 0x100000001ull, 120)->open_age_us == 20);
	check(!r.claim(0, 1, 0x100000001ull, 150));
	check(r.claim(0, 1, 1, 160).has_value(), "command ordinals are not narrowed to 32 bits");
	r.close(0, 1);
	r.open(0, 1, 200);
	check(r.claim(0, 1, 1, 230)->open_age_us == 30);
}

PBD_TEST(PbdAtracFailure, RestoredAndOverflowedOpensHaveUnknownAge)
{
	recorder r;
	check(!r.claim(1, 99, 1, 20)->open_age_us);
	for (unsigned i = 1; i <= 33; ++i)
		r.open(1, i, 100);
	check(!r.claim(1, 33, 1, 200)->open_age_us);
	check(!r.claim(1, 1, 1, 90)->open_age_us, "a backwards clock cannot wrap the age");
}

PBD_TEST(PbdAtracFailure, ConcurrentDecodersShareTheSameBound)
{
	recorder r;
	std::atomic<unsigned> writes{0};
	std::vector<std::thread> workers;
	for (unsigned i = 0; i < 16; ++i)
		workers.emplace_back([&, i]
			{
				r.record(1, i + 1, 1, 100, rejected_unit, [&](const auto&)
					{
						++writes;
					});
			});
	for (auto& worker : workers)
		worker.join();
	check(writes == 4);
}

PBD_TEST(PbdAtracFailure, RecordFailureNeverChangesTheDecoderErrorOrRetries)
{
	recorder r;
	unsigned attempted = 0;
	r.record(1, 1, 1, 100, rejected_unit, [&](const auto&)
		{
			++attempted;
			throw std::runtime_error("fixture sink failure");
		});
	r.record(1, 1, 1, 100, rejected_unit, [&](const auto&)
		{
			++attempted;
		});
	check(attempted == 1);
	r.record(1, 1, 2, 100, []() -> sample
		{
			throw std::bad_alloc();
		},
		[&](const auto&)
		{
			++attempted;
		});
	check(attempted == 1);
	check(!r.claim(1, 1, 2, 100));
}

PBD_TEST(PbdAtracFailure, MetadataHasNoPacketFields)
{
	auto s = rejected_unit();
	s.packet_hex.clear();
	const auto line = json({}, s);
	check(line.find("\"packet_length\":688") != std::string::npos && line.find("\"ffmpeg_error\":") != std::string::npos);
	check(line.find("packet_hex") == std::string::npos && line.find("packet_complete") == std::string::npos);
}

PBD_TEST(PbdAtracFailure, ShortAndExceptionalRecordsAreExplicit)
{
	auto s = rejected_unit();
	s.packet_hex.resize(4);
	s.ps3_error.reset();
	s.scene.reset();
	const auto line = json({}, s);
	check(line.find("\"ps3_error\":null,\"scene\":null,\"phase\":\"unknown\"") != std::string::npos);
	check(line.find("\"packet_complete\":false") != std::string::npos);
	check(std::string(phase(17)) == "fight" && std::string(phase(3)) == "other");
}

PBD_TEST(PbdAtracFailure, AtsUnitAndMaximumPacketRemainSeparate)
{
	auto s = rejected_unit();
	s.ats_bytes = 8;
	s.unit_length += 8;
	check(json({}, s).find("\"unit_length\":696,\"packet_length\":688,\"ats_bytes\":8") != std::string::npos);
	s.packet_length = max_packet_bytes;
	s.unit_length = max_packet_bytes + 8;
	s.packet_hex = std::string(max_packet_bytes * 2, 'a');
	const auto line = json({}, s);
	check(line.find(s.packet_hex) != std::string::npos && line.find("\"packet_complete\":true") != std::string::npos);
	check(line.size() < 18 * 1024, "even the largest supported packet is one bounded log row");
}

namespace
{
	std::string read(const std::filesystem::path& folder)
	{
		std::ifstream in(folder / file_name, std::ios::binary);
		return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
	}
} // namespace

PBD_TEST(PbdAtracFailure, FileIsAbsentUntilRejectionAndKeepsFourExactJsonLinesPerGeneration)
{
	const pbd::test::temporary_directory folder;
	recorder r;
	file_writer writer;
	r.open(7, 1, 0);
	r.close(7, 1);
	check(!std::filesystem::exists(folder.path / file_name));
	std::string logged;
	const auto sink = [&](const std::string& line)
	{
		logged += line + "\n";
		check(writer.append(7, folder.path, line) == write_result::written);
	};
	for (unsigned command = 1; command <= 10; ++command)
		r.record(7, 1, command, 100, rejected_unit, sink);
	check(read(folder.path) == logged);
	check(std::count(logged.begin(), logged.end(), '\n') == 4);
	check(logged.starts_with("{\"type\":\"atrac_failure\",\"schema\":2,"));
	check(logged.find("\"packet_hex\":\"" + rejected_unit().packet_hex + "\"") != std::string::npos);
	check(logged.find("\"record\":4,\"limit\":4") != std::string::npos);
	r.record(8, 1, 1, 100, rejected_unit, [&](const std::string& line)
		{
			check(writer.append(8, folder.path, line) == write_result::written);
			logged += line + "\n";
		});
	check(read(folder.path) == logged && std::count(logged.begin(), logged.end(), '\n') == 5);
}

PBD_TEST(PbdAtracFailure, FileWriteFailureIsReportedOnceAndNotRetriedWithinGeneration)
{
	const pbd::test::temporary_directory folder;
	const auto absent = folder.path / "missing";
	file_writer writer;
	check(writer.append(7, {}, "unused") == write_result::skipped);
	check(!std::filesystem::exists(folder.path / file_name));
	check(writer.append(7, absent, "first") == write_result::failed);
	std::filesystem::create_directory(absent);
	check(writer.append(7, absent, "second") == write_result::skipped);
	check(!std::filesystem::exists(absent / file_name));
	check(writer.append(8, absent, "third") == write_result::written);
	std::ifstream in(absent / file_name, std::ios::binary);
	check(std::string(std::istreambuf_iterator<char>(in), {}) == "third\n");
}

PBD_TEST(PbdAtracFailure, ConcurrentFileWritesKeepCompleteBoundedRows)
{
	const pbd::test::temporary_directory folder;
	recorder r;
	file_writer writer;
	std::atomic<unsigned> writes{0};
	std::vector<std::thread> workers;
	for (unsigned i = 0; i < 16; ++i)
		workers.emplace_back([&, i]
			{
				r.record(1, i + 1, 1, 100, rejected_unit, [&](const std::string& line)
					{
						if (writer.append(1, folder.path, line) == write_result::written)
							++writes;
					});
			});
	for (auto& worker : workers)
		worker.join();
	check(writes == 4);
	const auto text = read(folder.path);
	check(std::count(text.begin(), text.end(), '\n') == 4);
	std::istringstream rows(text);
	for (std::string line; std::getline(rows, line);)
	{
		check(line.starts_with("{\"type\":\"atrac_failure\",\"schema\":2,"));
		check(line.ends_with("\"packet_hex\":\"" + rejected_unit().packet_hex + "\"}"));
	}
}

PBD_TEST(PbdAtracFailure, RunFolderMatchesPlayerCaptureAndExplicitProbePolicies)
{
	const pbd::test::temporary_directory folder;
	const auto trace = folder.path / "tick-boundary.jsonl";
	const auto pages = folder.path / "restore-pages.bin";
	check(run_folder({}, {}, trace) == folder.path, "ordinary online capture has no probe output");
	check(run_folder(pages, folder.path, {}) == folder.path, "Practice and explicit probes supply their directory");
	check(run_folder({}, {}, {}).empty());
	check(run_folder({}, {}, "relative.jsonl").empty());
	check(run_folder("relative.bin", folder.path, trace).empty());
	check(run_folder(pages, "relative", trace).empty());
}

PBD_TEST(PbdAtracFailure, TheDecoderCanFinishWhileTheFileJobIsHeld)
{
	const pbd::test::temporary_directory folder;
	std::function<void()> drain;
	unsigned launches = 0;
	const auto hold = [&](auto work)
	{
		++launches;
		drain = std::move(work);
	};
	{
		queued_writer files;
		check(!files.offer(7, folder.path, "lost", [](auto)
			{
				throw std::bad_alloc{};
			}));
		for (unsigned i = 0; i < record_limit; ++i)
			check(files.offer(7, folder.path, std::to_string(i), hold));
		check(!files.offer(8, folder.path, "overflow", hold));
		check(launches == 1 && drain && !std::filesystem::exists(folder.path / file_name));
	}
	drain();
	check(read(folder.path) == "0\n1\n2\n3\n", "the drain owns complete rows after decoder teardown");
}
