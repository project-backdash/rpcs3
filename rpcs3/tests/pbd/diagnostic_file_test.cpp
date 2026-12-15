#include "Emu/PBD/core/session/pbd_diagnostic_file.h"
#include "Emu/PBD/core/session/pbd_mismatch_bundle.h"
#include "Emu/PBD/core/session/pbd_session_trace.h"
#if defined(_WINDOWS_) || defined(_WINSOCK2API_)
#error Diagnostic core headers must not expose Windows declarations
#endif
#include <array>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef PBD_DIAGNOSTIC_STANDALONE
#include <iostream>
static void check(bool value)
{
	if (!value)
		throw std::runtime_error("check failed");
}
#define DIAGNOSTIC_TEST(name) void name()
#else
#include "pbd_test.h"
using pbd::test::check;
#define DIAGNOSTIC_TEST(name) PBD_TEST(PbdDiagnosticFile, name)
#endif

namespace
{
	struct disk
	{
		inline static std::map<std::string, std::string> files;
		inline static int calls = 0, fail_at = -1;
		inline static bool throws = false;
		std::string name;
		std::size_t at = 0;
		bool open(const std::string& path, bool replace)
		{
			if (!replace && files.contains(path))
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
				return size ? size - 1 : 0;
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
	}
	std::uint64_t total()
	{
		std::uint64_t n = 0;
		for (const auto& [name, bytes] : disk::files)
			n += bytes.size();
		return n;
	}
	template <typename Backend>
	std::vector<std::uint64_t> confirmed(pbd::diagnostics::bounded_file<Backend>& file)
	{
		pbd::session_trace::buffer<std::uint64_t, 8> trace;
		std::vector<std::uint64_t> hashes;
		std::uint64_t state = 1;
		for (std::uint64_t tick = 0; tick < 1000; ++tick)
		{
			state = state * 6364136223846793005ull + tick;
			hashes.push_back(state);
			trace.push(state);
			trace.consume([&](auto row)
				{
					return file.write(&row, sizeof(row)) == sizeof(row);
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

DIAGNOSTIC_TEST(FailedWriteDoesNotChangeConfirmedHashes)
{
	reset();
	pbd::diagnostics::bounded_file<disk> baseline;
	check(baseline.open("base/update-inputs.jsonl"));
	const auto expected = confirmed(baseline);
	for (bool throws : {false, true})
	{
		reset();
		disk::fail_at = 4;
		disk::throws = throws;
		pbd::diagnostics::bounded_file<disk> output;
		check(output.open(throws ? "throw/update-inputs.jsonl" : "short/update-inputs.jsonl"));
		check(confirmed(output) == expected);
		check(output.stopped());
		const auto calls = disk::calls;
		check(output.write("ignored", 7) == 0);
		check(disk::calls == calls);
		check(disk::files[std::string(throws ? "throw" : "short") + "/update-inputs.jsonl.stopped"].find("write_failed") != std::string::npos);
	}
}

DIAGNOSTIC_TEST(CapKeepsStartAndNewestTailWithoutChangingHashes)
{
	reset();
	auto limits = std::make_shared<pbd::diagnostics::budget>(std::array<std::uint64_t, 5>{4096, 4096, 4096, 4096, 4096}, false);
	pbd::diagnostics::bounded_file<disk> output;
	check(output.open("cap/update-inputs.jsonl", false, limits, 512));
	const auto expected = confirmed(output);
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
	check(confirmed(baseline) == expected);
}

DIAGNOSTIC_TEST(SharedCapStopsOnlyOutputAndKeepsConfirmedHashes)
{
	reset();
	pbd::diagnostics::bounded_file<disk> baseline;
	check(baseline.open("baseline/update-inputs.jsonl"));
	const auto expected = confirmed(baseline);
	reset();
	auto limits = std::make_shared<pbd::diagnostics::budget>(std::array<std::uint64_t, 5>{256, 256, 256, 256, 256});
	pbd::diagnostics::bounded_file<disk> output;
	check(output.open("full/update-inputs.jsonl", false, limits, 1024));
	check(confirmed(output) == expected);
	check(output.stopped());
	check(total() <= 256);
	const auto calls = disk::calls;
	check(output.write("ignored", 7) == 0);
	check(disk::calls == calls);
}

DIAGNOSTIC_TEST(SharedBudgetCountsOtherFilesReopensAndMarkers)
{
	reset();
	auto limits = std::make_shared<pbd::diagnostics::budget>(std::array<std::uint64_t, 5>{1024, 1024, 1024, 1024, 1024}, false);
	std::string bytes(300, 'x');
	for (int i = 0; i < 30; ++i)
	{
		pbd::diagnostics::bounded_file<disk> file;
		const auto name = "shared/probe-" + std::to_string(i) + ".bin";
		if (file.open(name, false, limits, 512))
			file.write(bytes.data(), bytes.size());
	}
	check(total() <= 1024);
	pbd::diagnostics::bounded_file<disk> again;
	if (again.open("shared/probe-0.bin", true, limits, 512))
		again.write(bytes.data(), bytes.size());
	check(total() <= 1024);
}

DIAGNOSTIC_TEST(DisposableCapCannotStarveTheHealthSnapshot)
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

DIAGNOSTIC_TEST(TracesCannotStarveTheMismatchBundle)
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

DIAGNOSTIC_TEST(PeerTransportKeepsItsNewestRowsAfterTheSharedAllowanceIsSpent)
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

DIAGNOSTIC_TEST(PeerTransportCannotSpendTheSharedAllowance)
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

DIAGNOSTIC_TEST(FreezeRecordsOutliveTheSharedAllowance)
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

DIAGNOSTIC_TEST(RealFilesRetainCompleteTextRowsAndOverwriteSnapshot)
{
	const auto root = std::filesystem::temp_directory_path() / ("pbd-diagnostic-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	std::filesystem::create_directory(root);
	{
		pbd::diagnostics::file file;
		const auto path = (root / "tick-boundary.jsonl").string();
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
		check(snapshot.open((root / "session-health.snapshot").string()));
		const std::string page(4096, 'a');
		for (int i = 0; i < 2000; ++i)
		{
			check(snapshot.seek(0) == 0);
			check(snapshot.write(page.data(), page.size()) == page.size());
		}
	}
	std::filesystem::remove_all(root);
}

DIAGNOSTIC_TEST(ReplacingAFileDoesNotAttachPreviousRetainedTails)
{
	const auto root = std::filesystem::temp_directory_path() / ("pbd-diagnostic-replace-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	std::filesystem::create_directory(root);
	const auto path = (root / "RPCS3.log").string();
	pbd::diagnostics::file output;
	check(output.open(path, false, {}, 512));
	const std::string row = "previous game diagnostic row\n";
	for (int i = 0; i < 100; ++i)
		check(output.write(row.data(), row.size()) == row.size());
	output.close();
	check(std::filesystem::exists(path + ".stopped"));
	check(output.open(path, true, {}, 512));
	check(output.write("new game\n", 9) == 9);
	output.close();
	check(!std::filesystem::exists(path + ".tail.0"));
	check(!std::filesystem::exists(path + ".tail.1"));
	check(!std::filesystem::exists(path + ".stopped"));
	std::filesystem::remove_all(root);
}

DIAGNOSTIC_TEST(RealDiagnosticFaultIsExplicitAndLeavesHashesUnchanged)
{
	const auto root = std::filesystem::temp_directory_path() / ("pbd-diagnostic-fault-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	std::filesystem::create_directory(root);
	const auto set = [](const char* name, const char* value)
	{
		pbd::env::set_utf8(name, value);
	};
	set("PBD_DIAGNOSTIC_TEST_FAIL_FILE", "update-inputs.jsonl");
	set("PBD_DIAGNOSTIC_TEST_FAIL_AFTER_BYTES", "24");
	set("PBD_DIAGNOSTIC_TEST_MODE", "");
	pbd::diagnostics::file baseline;
	check(baseline.open((root / "update-inputs.jsonl").string()));
	const auto expected = confirmed(baseline);
	check(!baseline.stopped());
	baseline.close();
	set("PBD_DIAGNOSTIC_TEST_MODE", "1");
	pbd::diagnostics::file fault;
	check(fault.open((root / "update-inputs.jsonl").string(), true));
	check(confirmed(fault) == expected);
#ifdef PBD_DIAGNOSTIC_BUILD
	check(fault.stopped());
	check(std::filesystem::file_size(root / "update-inputs.jsonl") == 24);
	std::ifstream marker(root / "update-inputs.jsonl.stopped");
	const std::string text((std::istreambuf_iterator<char>(marker)), {});
	check(text.find("write_failed") != std::string::npos);
	marker.close();
#else
	// Player builds ignore the fault switches. Release the file before it is replaced below.
	check(!fault.stopped());
	fault.close();
#endif
	pbd::diagnostics::file other;
	check(other.open((root / "peer-transport.jsonl").string()));
	check(confirmed(other) == expected);
	check(!other.stopped());
	other.close();
	set("PBD_DIAGNOSTIC_TEST_FAIL_AFTER_BYTES", "24bad");
	pbd::diagnostics::file invalid;
	check(invalid.open((root / "update-inputs.jsonl").string(), true));
	check(confirmed(invalid) == expected);
	check(!invalid.stopped());
	invalid.close();
	for (const auto* name : {"PBD_DIAGNOSTIC_TEST_MODE", "PBD_DIAGNOSTIC_TEST_FAIL_FILE", "PBD_DIAGNOSTIC_TEST_FAIL_AFTER_BYTES"})
		set(name, "");
	std::filesystem::remove_all(root);
}

DIAGNOSTIC_TEST(MismatchBundleChecksEveryWriteAndFlush)
{
	struct region
	{
		unsigned tag;
		std::array<unsigned char, 1> r0, r1, r2;
		pbd::mismatch_bundle::transition witness{};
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
	for (unsigned id : {15, 16, 21, 22})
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
	auto& observed = slots[1].witness;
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
	slots[0].witness = observed;
	slots[0].witness.capture(read, actors);
	check(!slots[0].witness.polls.reader_count && !slots[0].witness.polls.decoder_count);
	check(slots[0].witness.ready == 8 && slots[0].witness.posted == 0);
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

#ifdef PBD_DIAGNOSTIC_STANDALONE
int main()
{
	MismatchBundleChecksEveryWriteAndFlush();
	FailedWriteDoesNotChangeConfirmedHashes();
	CapKeepsStartAndNewestTailWithoutChangingHashes();
	SharedCapStopsOnlyOutputAndKeepsConfirmedHashes();
	SharedBudgetCountsOtherFilesReopensAndMarkers();
	DisposableCapCannotStarveTheHealthSnapshot();
	TracesCannotStarveTheMismatchBundle();
	PeerTransportKeepsItsNewestRowsAfterTheSharedAllowanceIsSpent();
	PeerTransportCannotSpendTheSharedAllowance();
	FreezeRecordsOutliveTheSharedAllowance();
	RealFilesRetainCompleteTextRowsAndOverwriteSnapshot();
	RealDiagnosticFaultIsExplicitAndLeavesHashesUnchanged();
	ReplacingAFileDoesNotAttachPreviousRetainedTails();
	std::cout << "12 passed, 0 failed\n";
}
#endif
