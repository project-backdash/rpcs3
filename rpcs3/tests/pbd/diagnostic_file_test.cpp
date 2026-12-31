#include "Emu/PBD/core/session/pbd_diagnostic_file.h"
#include "Emu/PBD/core/game/pbd_memory_dump.h"
#include "Emu/PBD/core/session/pbd_mismatch_bundle.h"
#include "Emu/PBD/core/session/pbd_session_trace.h"
#if defined(_WINDOWS_) || defined(_WINSOCK2API_)
#error Diagnostic core headers must not expose Windows declarations
#endif
#include "pbd_test.h"
#include "pbd_test_directory.h"
#include "test_switches.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <vector>

using pbd::test::check;

namespace
{
	struct disk
	{
		inline static std::map<std::string, std::string> files;
		inline static int calls = 0, fail_at = -1;
		inline static bool throws = false;
		inline static std::string refused;
		std::string name;
		std::size_t at = 0;
		bool open(const std::string& path, bool replace)
		{
			if (path == refused || (!replace && files.contains(path)))
				return false;
			name = path;
			at = 0;
			files[path].clear();
			return true;
		}
		void close() {}
		bool truncate()
		{
			files[name].resize(at);
			return true;
		}
		std::uint64_t seek(std::uint64_t offset)
		{
			at = static_cast<std::size_t>(offset);
			return offset;
		}
		std::size_t write(const void* source, std::size_t size)
		{
			if (++calls == fail_at)
			{
				if (throws)
					throw std::runtime_error("disk full");
				if (size)
					--size;
			}
			auto& text = files[name];
			text.resize(std::max(text.size(), at + size));
			text.replace(at, size, static_cast<const char*>(source), size);
			at += size;
			return size;
		}
	};
	void reset()
	{
		disk::files.clear();
		disk::calls = 0;
		disk::fail_at = -1;
		disk::throws = false;
		disk::refused.clear();
	}
	std::uint64_t total()
	{
		std::uint64_t n = 0;
		for (const auto& [name, bytes] : disk::files)
			n += bytes.size();
		return n;
	}
	template <typename Backend>
	std::vector<std::uint64_t> saved_rows(pbd::diagnostics::bounded_file<Backend>& file)
	{
		pbd::session_trace::buffer<std::uint64_t, 8> trace;
		std::vector<std::uint64_t> hashes;
		std::uint64_t state = 1;
		for (std::uint64_t tick = 0; tick < 1000; ++tick)
		{
			state = state * 6364136223846793005ull + tick;
			trace.push([&]
				{
					return state;
				});
			trace.consume([&](auto row)
				{
					if (file.write(&row, sizeof(row)) != sizeof(row))
						return false;
					hashes.push_back(row);
					return true;
				});
		}
		return hashes;
	}
	// The bytes other category-4 files can still write: 64 KiB pieces into fresh files until the shared allowance refuses one.
	std::uint64_t shared_room(const std::shared_ptr<pbd::diagnostics::budget>& limits, const std::string& folder)
	{
		const std::string piece(64 * 1024, 'f');
		std::uint64_t accepted = 0;
		for (int index = 0;; ++index)
		{
			pbd::diagnostics::bounded_file<disk> output;
			check(output.open(folder + "/filler-" + std::to_string(index) + ".bin", false, limits, 1024 * 1024));
			for (int count = 0; count < 15; ++count)
			{
				if (output.write(piece.data(), piece.size()) != piece.size())
					return accepted;
				accepted += piece.size();
			}
		}
	}
	std::string peer_row(int index)
	{
		auto row = "{\"type\":\"hash\",\"tick\":" + std::to_string(index) + ",\"pad\":\"";
		row.resize(250, 'p');
		return row + "\"}\n";
	}
	// More rows than the file's whole extent, so it wraps through both tails more than once.
	void write_peer_rows(pbd::diagnostics::bounded_file<disk>& peer, int rows)
	{
		for (int index = 0; index < rows; ++index)
		{
			const auto row = peer_row(index);
			check(peer.write(row.data(), row.size()) == row.size());
		}
	}
} // namespace

PBD_TEST(PbdDiagnosticFile, FailedWriteKeepsTheAcceptedPrefix)
{
	reset();
	pbd::diagnostics::bounded_file<disk> baseline;
	check(baseline.open("base/update-inputs.jsonl"));
	const auto expected = saved_rows(baseline);
	check(expected.size() == 1000);
	for (bool throws : {false, true})
	{
		reset();
		disk::fail_at = 4;
		disk::throws = throws;
		pbd::diagnostics::bounded_file<disk> output;
		check(output.open(throws ? "throw/update-inputs.jsonl" : "short/update-inputs.jsonl"));
		const auto prefix = saved_rows(output);
		check(prefix.size() == 3 && std::equal(prefix.begin(), prefix.end(), expected.begin(), expected.begin() + 3));
		check(output.stopped());
		const auto& bytes = disk::files.at(std::string(throws ? "throw" : "short") + "/update-inputs.jsonl");
		check(bytes == std::string_view(reinterpret_cast<const char*>(prefix.data()), prefix.size() * sizeof(prefix.front())));
		const auto calls = disk::calls;
		check(output.write("ignored", 7) == 0);
		check(disk::calls == calls);
		check(disk::files[std::string(throws ? "throw" : "short") + "/update-inputs.jsonl.stopped"].find("write_failed") != std::string::npos);
	}
}

PBD_TEST(PbdDiagnosticFile, CapKeepsStartAndNewestTailWithoutChangingHashes)
{
	reset();
	auto limits = std::make_shared<pbd::diagnostics::budget>(std::array<std::uint64_t, 5>{4096, 4096, 4096, 4096, 4096}, false);
	pbd::diagnostics::bounded_file<disk> output;
	check(output.open("cap/update-inputs.jsonl", false, limits, 512));
	const auto expected = saved_rows(output);
	check(expected.size() == 1000);
	check(!output.stopped());
	check(total() <= 512);
	check(disk::files["cap/update-inputs.jsonl"].size() > 0);
	const auto last = expected.back();
	const std::string bytes(reinterpret_cast<const char*>(&last), sizeof(last));
	check(disk::files["cap/update-inputs.jsonl.tail.0"].find(bytes) != std::string::npos ||
		  disk::files["cap/update-inputs.jsonl.tail.1"].find(bytes) != std::string::npos);
	const auto newest = disk::files["cap/update-inputs.jsonl.tail.0"].find(bytes) != std::string::npos ? "0" : "1";
	check(disk::files["cap/update-inputs.jsonl.stopped"].find(std::string("newest_tail=") + newest) != std::string::npos);
	reset();
	pbd::diagnostics::bounded_file<disk> baseline;
	check(baseline.open("uncapped/update-inputs.jsonl"));
	check(saved_rows(baseline) == expected);
}

PBD_TEST(PbdDiagnosticFile, CountsOnlyInputStepsStillPresentAfterTailReplacement)
{
	reset();
	auto limits = std::make_shared<pbd::diagnostics::budget>(std::array<std::uint64_t, 5>{4096, 4096, 4096, 4096, 4096}, false);
	pbd::diagnostics::bounded_file<disk> output;
	check(output.open("cap/update-inputs.jsonl", false, limits, 512));
	check(output.write("header\n", 7) == 7);
	for (unsigned i = 0; i < 30; ++i)
	{
		const auto row = "step " + std::to_string(i) + std::string(30, ' ') + "\n";
		check(output.write_step(row));
	}
	const std::string end(90, '!');
	check(output.write(end.data(), end.size()) == end.size());
	unsigned found = 0;
	for (const auto& [name, bytes] : disk::files)
		for (auto at = bytes.find("step "); at != std::string::npos; at = bytes.find("step ", at + 5))
			++found;
	check(found && found < 30 && output.retained_steps() == found);
}

PBD_TEST(PbdDiagnosticFile, SharedCapStopsAfterAPrefix)
{
	reset();
	pbd::diagnostics::bounded_file<disk> baseline;
	check(baseline.open("baseline/update-inputs.jsonl"));
	const auto expected = saved_rows(baseline);
	check(expected.size() == 1000);
	reset();
	auto limits = std::make_shared<pbd::diagnostics::budget>(std::array<std::uint64_t, 5>{256, 256, 256, 256, 256});
	pbd::diagnostics::bounded_file<disk> output;
	check(output.open("full/update-inputs.jsonl", false, limits, 1024));
	const auto prefix = saved_rows(output);
	check(prefix.size() < expected.size() && std::equal(prefix.begin(), prefix.end(), expected.begin()));
	check(output.stopped());
	check(total() <= 256);
	const auto calls = disk::calls;
	check(output.write("ignored", 7) == 0);
	check(disk::calls == calls);
}

PBD_TEST(PbdDiagnosticFile, SharedBudgetCountsOtherFilesReopensAndMarkers)
{
	reset();
	auto limits = std::make_shared<pbd::diagnostics::budget>(std::array<std::uint64_t, 5>{1024, 1024, 1024, 1024, 1024}, false);
	std::string bytes(300, 'x');
	for (int i = 0; i < 3; ++i)
	{
		pbd::diagnostics::bounded_file<disk> file;
		const auto name = "shared/probe-" + std::to_string(i) + ".bin";
		check(file.open(name, false, limits, 512));
		check(file.write(bytes.data(), bytes.size()) == bytes.size());
		check(disk::files.at(name) == bytes);
	}
	pbd::diagnostics::bounded_file<disk> extra;
	check(extra.open("shared/extra.bin", false, limits, 512));
	check(extra.write(bytes.data(), bytes.size()) == 0 && extra.stopped());
	check(disk::files.at("shared/extra.bin").empty());
	check(disk::files.at("shared/extra.bin.stopped").find("cap_reached") != std::string::npos);
	const auto used = total();
	check(used <= 1024 && limits->remaining(4) == 1024 - used);

	pbd::diagnostics::bounded_file<disk> again;
	bytes.front() = 'y';
	check(again.open("shared/probe-0.bin", true, limits, 512));
	check(again.write(bytes.data(), bytes.size()) == bytes.size());
	check(disk::files.at("shared/probe-0.bin") == bytes);
	check(total() == used && limits->remaining(4) == 1024 - used);
}

PBD_TEST(PbdDiagnosticFile, TheNextHealthPulseReplacesAShortWrite)
{
	reset();
	pbd::diagnostics::bounded_file<disk> snapshot;
	const std::string path = "pulse/session-health.snapshot";
	check(snapshot.open(path, true));
	disk::fail_at = 1;
	const std::string page(4096, 'a');
	check(snapshot.write(page.data(), page.size()) == 0 && !snapshot);
	const std::string next(4096, 'b');
	check(snapshot.begin_snapshot() && snapshot.write(next.data(), next.size()) == next.size());
	check(disk::files[path] == next);
}

PBD_TEST(PbdDiagnosticFile, DisposableCapCannotStarveTheHealthSnapshot)
{
	reset();
	auto limits = std::make_shared<pbd::diagnostics::budget>(std::array<std::uint64_t, 5>{8192, 8192, 8192, 8192, 8192});
	const std::string bytes(512, 'x');
	for (unsigned i = 0; i < 32; ++i)
	{
		pbd::diagnostics::bounded_file<disk> file;
		check(file.open("health/probe-" + std::to_string(i) + ".bin", false, limits, 1024));
		file.write(bytes.data(), bytes.size());
	}
	pbd::diagnostics::bounded_file<disk> snapshot;
	check(snapshot.open("health/session-health.snapshot", false, limits));
	const std::string page(4096, 'a');
	check(snapshot.write(page.data(), page.size()) == page.size());
	check(snapshot.seek(0) == 0);
	check(snapshot.write(page.data(), page.size()) == page.size());
	check(total() <= 8192);
}

PBD_TEST(PbdDiagnosticFile, TracesCannotStarveTheMismatchBundle)
{
	reset();
	auto limits = std::make_shared<pbd::diagnostics::budget>();
	check(shared_room(limits, "desync") > 0);
	pbd::diagnostics::bounded_file<disk> bundle;
	check(bundle.open("desync/mismatch-97245.bin", true, limits));
	// The reserved space must cover the complete witnessed window.
	const std::string bytes(12 + 17 * (4 + 0x11a0 + 0xc54 + 0x80 + 432), 'm');
	check(bundle.write(bytes.data(), bytes.size()) == bytes.size());
	check(!bundle.stopped());
}

PBD_TEST(PbdDiagnosticFile, PeerTransportKeepsItsNewestRowsAfterTheSharedAllowanceIsSpent)
{
	reset();
	auto limits = std::make_shared<pbd::diagnostics::budget>();
	shared_room(limits, "late");
	pbd::diagnostics::bounded_file<disk> peer;
	check(peer.open("late/peer-transport.jsonl", false, limits));
	constexpr int rows = 40 * 1024;
	write_peer_rows(peer, rows);
	check(!peer.stopped());
	check(disk::files["late/peer-transport.jsonl"].starts_with(peer_row(0)));
	const auto newest = peer_row(rows - 1);
	check(disk::files["late/peer-transport.jsonl.tail.0"].find(newest) != std::string::npos ||
		  disk::files["late/peer-transport.jsonl.tail.1"].find(newest) != std::string::npos);
}

PBD_TEST(PbdDiagnosticFile, PeerTransportCannotSpendTheSharedAllowance)
{
	reset();
	const auto idle = shared_room(std::make_shared<pbd::diagnostics::budget>(), "idle");
	reset();
	auto limits = std::make_shared<pbd::diagnostics::budget>();
	{
		pbd::diagnostics::bounded_file<disk> peer;
		check(peer.open("busy/peer-transport.jsonl", false, limits));
		write_peer_rows(peer, 40 * 1024);
	}
	check(shared_room(limits, "busy") == idle);
}

PBD_TEST(PbdDiagnosticFile, LaterStallsKeepTheFirstRecordOfThisRun)
{
	const pbd::test::temporary_directory folder;
	const auto& root = folder.path;
	const auto path = root / "freeze-probe.txt";
	{
		std::ofstream previous(path);
		previous << "old run\n";
		check(previous.good());
	}
	{
		pbd::diagnostics::file log;
		check(pbd::diagnostics::write_freeze(log, root, "first\n"));
		check(pbd::diagnostics::write_freeze(log, root, "second\n"));
	}
	{
		std::ifstream input(path, std::ios::binary);
		const std::string text(std::istreambuf_iterator<char>{input}, {});
		check(text == "first\nsecond\n");
	}
}

PBD_TEST(PbdDiagnosticFile, FreezeRecordsOutliveTheSharedAllowance)
{
	reset();
	auto limits = std::make_shared<pbd::diagnostics::budget>();
	shared_room(limits, "stalls");
	pbd::diagnostics::bounded_file<disk> probe;
	check(probe.open("stalls/freeze-probe.txt", true, limits));
	const auto record = [](int stall)
	{
		std::string text = "PBD freeze probe: stall " + std::to_string(stall) + "\n";
		for (int line = 0; line < 200; ++line)
			text += std::string(99, 'r') + '\n';
		return text;
	};
	// More stalls than the record's allowance holds: the first stays at the start and the newest is in a tail.
	for (int stall = 0; stall < 64; ++stall)
	{
		const auto text = record(stall);
		check(probe.write(text.data(), text.size()) == text.size());
	}
	check(!probe.stopped());
	check(disk::files["stalls/freeze-probe.txt"].starts_with("PBD freeze probe: stall 0\n"));
	const std::string newest = "PBD freeze probe: stall 63\n";
	check(disk::files["stalls/freeze-probe.txt.tail.0"].find(newest) != std::string::npos ||
		  disk::files["stalls/freeze-probe.txt.tail.1"].find(newest) != std::string::npos);
}

PBD_TEST(PbdDiagnosticFile, RealFilesRetainCompleteTextRowsAndOverwriteSnapshot)
{
	const pbd::test::temporary_directory folder;
	const auto& root = folder.path;
	{
		pbd::diagnostics::file file;
		const auto path = pbd::env::to_utf8(root / "tick-boundary.jsonl");
		check(file.open(path, false, {}, 512));
		for (int i = 0; i < 200; ++i)
		{
			const auto row = std::string("{\"index\":") + std::to_string(i) + "}\n";
			check(file.write(row.data(), row.size()) == row.size());
		}
		file.close();
		for (const auto& entry : std::filesystem::directory_iterator(root))
		{
			if (entry.path().extension() == ".stopped")
				continue;
			std::ifstream input(entry.path());
			std::string line;
			while (std::getline(input, line))
				check(line.front() == '{' && line.back() == '}');
		}
		pbd::diagnostics::file snapshot;
		check(snapshot.open(pbd::env::to_utf8(root / "session-health.snapshot")));
		const std::string page(4096, 'a');
		for (int i = 0; i < 2000; ++i)
		{
			check(snapshot.seek(0) == 0);
			check(snapshot.write(page.data(), page.size()) == page.size());
		}
	}
}

PBD_TEST(PbdDiagnosticFile, ReplacingAFileDoesNotAttachPreviousRetainedTails)
{
	const pbd::test::temporary_directory folder;
	const auto& root = folder.path;
	const auto path = pbd::env::to_utf8(root / "RPCS3.log");
	pbd::diagnostics::file output;
	check(output.open(path, false, {}, 512));
	const std::string row = "previous game diagnostic row\n";
	for (int i = 0; i < 100; ++i)
		check(output.write(row.data(), row.size()) == row.size());
	output.close();
	check(std::filesystem::exists(root / "RPCS3.log.stopped"));
	check(output.open(path, true, {}, 512));
	check(output.write("new game\n", 9) == 9);
	output.close();
	check(!std::filesystem::exists(root / "RPCS3.log.tail.0"));
	check(!std::filesystem::exists(root / "RPCS3.log.tail.1"));
	check(!std::filesystem::exists(root / "RPCS3.log.stopped"));
}

PBD_TEST(PbdDiagnosticFile, RealDiagnosticFaultStopsAfterTheSelectedBytes)
{
	const pbd::test::temporary_directory folder;
	const auto& root = folder.path;
	pbd::test::test_switches switches{{"PBD_DIAGNOSTIC_TEST_FAIL_FILE", "update-inputs.jsonl"},
		{"PBD_DIAGNOSTIC_TEST_FAIL_AFTER_BYTES", "27"}, {"PBD_DIAGNOSTIC_TEST_MODE", std::nullopt}};
	pbd::diagnostics::file baseline;
	check(baseline.open(pbd::env::to_utf8(root / "update-inputs.jsonl")));
	const auto expected = saved_rows(baseline);
	check(expected.size() == 1000);
	check(!baseline.stopped());
	baseline.close();
	switches.set("PBD_DIAGNOSTIC_TEST_MODE", "1");
	pbd::diagnostics::file fault;
	check(fault.open(pbd::env::to_utf8(root / "update-inputs.jsonl"), true));
	const auto prefix = saved_rows(fault);
#ifdef PBD_DIAGNOSTIC_BUILD
	check(prefix.size() == 3 && std::equal(prefix.begin(), prefix.end(), expected.begin()));
	check(fault.stopped());
	std::ifstream kept(root / "update-inputs.jsonl", std::ios::binary);
	const std::string bytes((std::istreambuf_iterator<char>(kept)), {});
	check(bytes == std::string_view(reinterpret_cast<const char*>(prefix.data()), 24));
	kept.close();
	std::ifstream marker(root / "update-inputs.jsonl.stopped");
	const std::string text((std::istreambuf_iterator<char>(marker)), {});
	check(text.find("write_failed") != std::string::npos);
	marker.close();
#else
	// Player builds ignore the fault switches. Release the file before it is replaced below.
	check(prefix == expected && !fault.stopped());
	fault.close();
#endif
	pbd::diagnostics::file other;
	check(other.open(pbd::env::to_utf8(root / "peer-transport.jsonl")));
	check(saved_rows(other) == expected);
	check(!other.stopped());
	other.close();
	switches.set("PBD_DIAGNOSTIC_TEST_FAIL_AFTER_BYTES", "24bad");
	pbd::diagnostics::file invalid;
	check(invalid.open(pbd::env::to_utf8(root / "update-inputs.jsonl"), true));
	check(saved_rows(invalid) == expected);
	check(!invalid.stopped());
	invalid.close();
}

PBD_TEST(PbdDiagnosticFile, MismatchBundleChecksEveryWriteAndFlush)
{
	struct region
	{
		unsigned tag;
		std::array<unsigned char, 1> r0, r1, r2;
		pbd::mismatch_bundle::transition transition{};
	};
	std::array<region, 2> slots{{{1, {1}, {2}, {3}}, {2, {4}, {5}, {6}}}};
	// A delayed decoder leaves one resource on state 4. The other three are ready.
	std::map<unsigned, unsigned char> memory;
	const auto word = [&](unsigned address, unsigned value)
	{
		for (unsigned i = 0; i < 4; ++i)
			memory[address + i] = static_cast<unsigned char>(value >> (24 - 8 * i));
	};
	word(0x10093230, 12);
	word(0x1009347e, 0x12345678);
	word(0x100965f8, 2);
	word(0x100965dc, 2);
	word(0x100965fc, 3);
	word(0x100965e0, 3);
	for (unsigned id : {15u, 16u, 21u, 22u})
	{
		const unsigned ptr = 0x20000000 + id * 0x100;
		word(0x106c7b0c + 8 * id, ptr);
		word(0x106c7b10 + 8 * id, id);
		word(ptr + 12, id);
		word(ptr + 0x48, id == 21 ? 4 : 7);
		word(ptr + 0xb0, 0x20010000);
	}
	memory[0x20010001] = 2;
	const auto read = [&](unsigned address, void* dst, unsigned size)
	{
		for (unsigned i = 0; i < size; ++i)
			static_cast<unsigned char*>(dst)[i] = memory[address + i];
		return true;
	};
	std::array<unsigned char, 0x11a0> actors{};
	auto& observed = slots[1].transition;
	observed.capture(read, actors);
	observed.posted = 0x100000002ull;
	observed.polls.reader(0x8001000a);
	observed.polls.reader(0);
	for (unsigned i = 0; i < 20; ++i)
		observed.polls.decoder(i == 19 ? 3 : 2);
	check(observed.ready == 0xb && observed.resources[2].job_status == 2);
	// On ring reuse a stale serial and an invalid group cannot inherit readiness.
	word(0x106c7b10 + 8 * 15, 0);
	word(0x100965dc, 0xffffffff);
	slots[0].transition = observed;
	slots[0].transition.capture(read, actors);
	check(!slots[0].transition.polls.reader_count && !slots[0].transition.polls.decoder_count);
	check(slots[0].transition.ready == 8 && slots[0].transition.posted == 0);
	struct sink
	{
		bool opened = true, flushed = true;
		std::size_t remaining = 1000;
		std::string bytes;
		explicit operator bool() const
		{
			return opened;
		}
		std::size_t write(const void* p, std::size_t size)
		{
			const auto count = std::min(size, remaining);
			bytes.append(static_cast<const char*>(p), count);
			remaining -= count;
			return count;
		}
		bool sync() const
		{
			return flushed;
		}
	};
	const auto region_at = [&](unsigned t) -> const auto&
	{
		return slots[t];
	};
	sink missing;
	slots[0].tag = 0;
	const auto gap = pbd::mismatch_bundle::write(missing, 1, region_at);
	check(gap.state == pbd::mismatch_bundle::status::partial && gap.ticks == 1);
	slots[0].tag = 1;
	sink complete;
	const auto full = pbd::mismatch_bundle::write(complete, 1, region_at);
	check(full.state == pbd::mismatch_bundle::status::complete && full.ticks == 2 && full.bytes == 26 + 2 * 432);
	const auto& golden = complete.bytes;
	check(golden.substr(0, 19) == std::string("DRMM0002\x01\0\0\0\0\0\0\0\x01\x02\x03", 19));
	check(golden.substr(19 + 432, 7) == std::string("\x01\0\0\0\x04\x05\x06", 7));
	const auto last = golden.substr(26 + 432);
	check(last.size() == 432 && last[8] == 2 && last[12] == 1);
	check(last[67] == 12 && last[82] == 0x12 && last[85] == 0x78);
	check(last[190] == 0xb && last[192 + 2 * 48 + 7] == 2);
	check(last[384] == 2 && last[388] == 20);
	check(static_cast<unsigned char>(last[392]) == 10 && last[396] == 0);
	check(last[416] == 2 && last[430] == 2 && last[431] == 3);
	for (std::size_t cap = 0; cap < full.bytes; ++cap)
	{
		sink short_write;
		short_write.remaining = cap;
		const auto partial = pbd::mismatch_bundle::write(short_write, 1, region_at);
		check(partial.state == pbd::mismatch_bundle::status::partial && partial.bytes == cap);
		check(short_write.bytes == golden.substr(0, cap));
	}
	sink refused;
	refused.opened = false;
	check(pbd::mismatch_bundle::write(refused, 1, region_at).state == pbd::mismatch_bundle::status::unavailable);
	sink flush_failed;
	flush_failed.flushed = false;
	check(pbd::mismatch_bundle::write(flush_failed, 1, region_at).state == pbd::mismatch_bundle::status::partial);
}

PBD_TEST(PbdDiagnosticFile, ARowThatCannotBeBuiltCostsOnlyThatRow)
{
	const pbd::test::temporary_directory folder;
	const auto path = folder.path / "replay-control.jsonl";
	pbd::diagnostics::file log;
	check(log.open(pbd::env::to_utf8(path)));
	bool short_of_memory = true;
	const auto row = [&]
	{
		if (short_of_memory)
			throw std::bad_alloc();
		return std::string("next\n");
	};
	check(!log.write_row(row));
	short_of_memory = false;
	check(log && log.write_row(row));
	log.close();
	std::ifstream in(path, std::ios::binary);
	check(std::string(std::istreambuf_iterator<char>(in), {}) == "next\n");
}

PBD_TEST(PbdDiagnosticFile, RefusingATailKeepsTheLastSuccessfulMarker)
{
	for (const unsigned successful : {1u, 3u})
	{
		reset();
		pbd::diagnostics::bounded_file<disk> output;
		auto limits = std::make_shared<pbd::diagnostics::budget>();
		check(output.open("rotate.jsonl", false, limits, 512));
		const std::string row(96, 'x');
		for (unsigned n = 0; n < 2 + successful; ++n)
			check(output.write(row.data(), row.size()) == row.size());
		disk::refused = "rotate.jsonl.tail.1";
		check(!output.write(row.data(), row.size()));
		check(disk::files["rotate.jsonl.stopped"].find("newest_tail=0") != std::string::npos);
	}
	reset();
}

PBD_TEST(PbdDiagnosticFile, PresentFramesRespectBothTheFileAndTheRemainingRun)
{
	reset();
	auto limits = std::make_shared<pbd::diagnostics::budget>();
	using output = pbd::diagnostics::bounded_file<disk>;
	const std::string pixels(1280 * 720 * 4, 'p');
	check(output::binary_room(*limits) == 4194176);
	check(output::binary_room(*limits) < 1920 * 1080 * 4);
	for (int index = 0; index < 3; ++index)
	{
		check(output::binary_room(*limits) >= pixels.size());
		output image;
		check(image.open("frames/present-" + std::to_string(index) + ".bin", false, limits));
		check(image.write(pixels.data(), pixels.size()) == pixels.size());
	}
	check(output::binary_room(*limits) < pixels.size());
}

PBD_TEST(PbdDiagnosticFile, AnchorChecksTheWholeMappedBlockBeforeWriting)
{
	reset();
	namespace dump = pbd::memory_dump;
	auto limits = std::make_shared<pbd::diagnostics::budget>();
	using output = pbd::diagnostics::bounded_file<disk>;
	constexpr std::array<dump::range, 1> block{{{0x10000000, 0x10800000}}};
	const auto mapped = [](std::uint32_t) { return true; };
	const auto before = limits->remaining(4);
	check(!dump::fits(block, output::binary_room(*limits), mapped));
	check(!dump::fits(block, dump::record_offset(2048) - 1, mapped));
	check(dump::fits(block, dump::record_offset(2048), mapped));
	check(limits->remaining(4) == before && disk::files.empty());
}
