#include "pbd_test.h"
#include <memory>
#include "release_on_exit.h"
#include "pbd_test_directory.h"
#include "Emu/PBD/core/peer/pbd_peer_log.h"
#include "Emu/PBD/core/peer/pbd_confirmed_hash.h"
#include "Emu/PBD/core/session/pbd_session_health.h"

#include <atomic>
#include <chrono>
#include <future>
#include <fstream>
#include <semaphore>
#include <stdexcept>
#include <string>
#include <thread>

using pbd::test::check;

namespace
{
	struct disk
	{
		std::string text;
		bool fail_open = false, short_write = false, throws = false;
		std::atomic<bool> stall{false};
		std::binary_semaphore entered{0}, release{0}, closed{0};
	};
	struct file
	{
		std::shared_ptr<disk> owner;
		disk* target = nullptr;
		bool open(std::shared_ptr<disk> value)
		{
			owner = std::move(value);
			return open(owner.get());
		}
		bool open(disk* value)
		{
			target = value;
			return !target->fail_open;
		}
		std::size_t write(const void* bytes, std::size_t size)
		{
			if (target->stall)
			{
				target->entered.release();
				target->release.acquire();
			}
			if (target->throws)
				throw std::runtime_error("unavailable disk");
			const auto written = target->short_write && size ? size - 1 : size;
			target->text.append(static_cast<const char*>(bytes), written);
			return written;
		}
	};
	struct reported_file : file
	{
		~reported_file()
		{
			if (target)
				target->closed.release();
		}
	};
} // namespace

PBD_TEST(PbdPeerLog, PreservesBytesAcrossWrapAndFinalDrain)
{
	disk output;
	pbd::peer_log::buffered_file<file, 16> log;
	check(log.open(&output));
	check(log.write("header\n", 7) == 7);
	check(output.text.empty());
	check(log.drain());
	check(log.write("sample\n", 7) == 7);
	check(log.drain());
	check(log.write("terminal\n", 9) == 9);
	check(log.drain());
	check(log.drain());
	check(output.text == "header\nsample\nterminal\n");
}

namespace
{
	struct launch_refused
	{
	};

	void blocked_write(bool refuse)
	{
		using namespace std::chrono_literals;
		disk output;
		pbd::peer_log::buffered_file<file, 16384> log;
		check(log.open(&output));
		check(log.write("header\n", 7) == 7);
		output.stall = true;
		std::future<bool> producer;
		std::jthread reader([&]
			{
				log.drain();
			});
		pbd::test::release_on_exit unblock([&]
			{
				output.release.release();
			});
		check(output.entered.try_acquire_for(1s));
		if (refuse)
			throw launch_refused{};
		producer = std::async(std::launch::async, [&]
			{
				for (unsigned i = 0; i < 1000; ++i)
					if (log.write("sample\n", 7) != 7)
						return false;
				return true;
			});
		const bool finished_before_disk = producer.wait_for(1s) == std::future_status::ready;
		unblock.finish();
		reader.join();
		const bool produced = producer.get();
		output.stall = false;
		check(finished_before_disk && produced);
		check(log.drain());
		check(output.text.size() == 7007);
		check(output.text.starts_with("header\nsample\n"));
	}
} // namespace

PBD_TEST(PbdPeerLog, BoundaryContinuesWhileDiskWriteIsBlocked)
{
	blocked_write(false);
}

PBD_TEST(PbdPeerLog, ARefusedProducerReleasesTheReader)
{
	try
	{
		blocked_write(true);
	}
	catch (const launch_refused&)
	{
		return;
	}
	check(false, "producer launch did not throw");
}

PBD_TEST(PbdPeerLog, FullQueueWithholdsTerminalAndMarksIncomplete)
{
	disk output;
	pbd::peer_log::buffered_file<file, 8> log;
	check(log.open(&output));
	check(log.write("12345678", 8) == 8);
	check(log.write("x", 1) == 0);
	check(!log);
	check(!log.drain());
	check(log.write("end\n", 4) == 0);
	const auto previous = output.text;
	check(!log.drain());
	check(previous == output.text);
	check(output.text == "12345678\n{\"type\":\"peer_log_incomplete\"}\n");
}

PBD_TEST(PbdPeerLog, AWorkerOwnsDrainUntilTheFileIsReopened)
{
	disk output;
	pbd::peer_log::buffered_file<file, 8> log;
	check(log.open(&output) && log.start());
	check(!log.drain());
	log.stop();
	check(!log.drain());
	check(log.open(&output) && log.drain());
}

PBD_TEST(PbdPeerLog, OverflowDuringAWriteLeavesTheAcceptedPrefixBeforeTheMarker)
{
	disk output;
	pbd::peer_log::buffered_file<file, 8> log;
	check(log.open(&output) && log.write("head", 4) == 4);
	output.stall = true;
	check(log.start());
	output.entered.acquire();
	const bool accepted = log.write("tail", 4) == 4 && !log.write("x", 1);
	output.stall = false;
	output.release.release();
	log.stop();
	check(accepted && !log && output.text == "headtail\n{\"type\":\"peer_log_incomplete\"}\n");
}

PBD_TEST(PbdPeerLog, ConcurrentDrainRetainsEveryPublishedByte)
{
	disk output;
	pbd::peer_log::buffered_file<file, 1048576> log;
	check(log.open(&output));
	std::jthread reader([&](std::stop_token stop)
		{
			while (!stop.stop_requested())
				log.drain();
			log.drain();
		});
	std::string expected;
	bool accepted = true;
	for (unsigned i = 0; i < 10000; ++i)
	{
		const auto row = std::to_string(i) + "\n";
		expected += row;
		accepted &= log.write(row.data(), row.size()) == row.size();
	}
	reader.request_stop();
	reader.join();
	check(accepted);
	check(output.text == expected);
}

PBD_TEST(PbdPeerLog, FailedDiskNeverThrowsOnOrRetriesTheBoundary)
{
	for (const bool throws : {false, true})
	{
		disk output;
		output.short_write = !throws;
		output.throws = throws;
		pbd::peer_log::buffered_file<file, 16> log;
		check(log.open(&output));
		check(log.write("sample\n", 7) == 7);
		check(!log.drain());
		check(!log);
		check(log.write("end\n", 4) == 0);
		const auto previous = output.text;
		check(!log.drain());
		check(output.text == previous);
	}
	disk output;
	output.fail_open = true;
	pbd::peer_log::buffered_file<file, 8> unopened;
	check(!unopened.open(&output));
	check(!unopened);
	check(unopened.write("x", 1) == 0);
	check(unopened.drain());
}

PBD_TEST(PbdPeerLog, DisabledLogsSkipSampleFormatting)
{
	disk output;
	pbd::peer_log::buffered_file<file, 8> log;
	unsigned calls = 0;
	const auto sample = [&]
	{
		++calls;
		return std::string("sample\n");
	};
	log.write_line(sample);
	check(!calls);
	check(log.open(&output));
	log.write_line(sample);
	check(calls == 1 && log.drain() && output.text == "sample\n");
	check(!log.write("overflow\n", 9));
	log.write_line(sample);
	check(calls == 1);
}

PBD_TEST(PbdPeerLog, DisabledLogsSkipImmediateHashesAndDeferredSamplingStillApplies)
{
	using namespace pbd::confirmed_hash;
	disk output;
	pbd::peer_log::buffered_file<file, 128> log;
	comparison proof{101, 98, 7, arrival::immediate, {1, 2, 3}, {1, 2, 3}, true};
	unsigned calls = 0;
	const auto format = [&]
	{
		++calls;
		return hash_row(proof, 99);
	};
	check(!log.write_line(format) && !calls);
	check(log.open(&output));
	check(log.write_line(format) && calls == 1);
	proof.path = arrival::deferred;
	check(log.write_line(format) && calls == 2 && log.drain());
	check(output.text == "{\"type\":\"hash\",\"boundary\":101,\"tick\":98,\"equal\":true}\n");
}

PBD_TEST(PbdPeerLog, AFailedFormatterLeavesTheSampleAndStopsOnlyTheLog)
{
	disk output;
	pbd::peer_log::buffered_file<file, 64> log;
	check(log.open(&output));
	unsigned frozen = 0;
	for (const auto sample : {13u, 29u})
	{
		frozen = sample;
		check(!log.write_line([&]() -> std::string
			{
				if (frozen == 13)
					throw std::bad_alloc{};
				return std::to_string(frozen);
			}));
		check(!log && frozen == sample);
	}
	check(!log.drain() && output.text.find("peer_log_incomplete") != std::string::npos);
}

PBD_TEST(PbdPeerLog, NoWorkerForAnUnopenedFileAndNoQueueAfterLaunchFails)
{
	disk output;
	pbd::peer_log::buffered_file<file, 16> log;
	unsigned attempts = 0;
	const auto unavailable = [&](auto) -> std::thread
	{
		++attempts;
		throw std::runtime_error("no worker");
	};
	output.fail_open = true;
	check(!log.open(&output) && !log.start({}, unavailable) && !attempts);
	output.fail_open = false;
	check(log.open(&output) && log.write("header", 6) == 6);
	check(!log.start({}, unavailable) && attempts == 1);
	check(!log && !log.write("x", 1) && !log.drain() && output.text.empty());
}

PBD_TEST(PbdPeerLog, BlockedDiagnosticWorkerCannotStopAdvancingHealth)
{
	using namespace std::chrono_literals;
	const auto storage = std::make_shared<disk>();
	auto& output = *storage;
	pbd::peer_log::buffered_file<file, 32768> log;
	check(log.open(storage));
	check(log.write("header\n", 7) == 7);
	output.stall = true;
	log.start([storage](std::thread&)
		{
			if (storage->stall.exchange(false))
				storage->release.release();
		});
	const bool blocked = output.entered.try_acquire_for(1s);
	pbd::session_health::activity health;
	bool healthy = true, enqueued = true, pages = true;
	for (std::uint32_t boundary = 1; boundary <= 25 * 60; ++boundary)
	{
		const auto now = std::uint64_t{boundary} * 16'666'667;
		const auto state = health.observe(boundary, now, true, false, false);
		healthy &= state == "running";
		enqueued &= log.write("sample\n", 7) == 7;
		const auto line = "{\"type\":\"health\",\"sequence\":" + std::to_string(boundary) +
		                  ",\"state\":\"" + std::string(state) + "\",\"idle_ms\":0}\n";
		pages &= pbd::session_health::snapshot(line).has_value();
	}
	// The sink stays blocked through all 25 seconds of virtual game/health progress, beyond the launcher's 20 s watchdog.
	log.stop();
	check(blocked && healthy && enqueued && pages);
	check(!log, "cancelled pending diagnostic rows were presented as a complete log");
	check(health.observe(1500, 27'000'000'000, true, false, false) == "waiting",
		"isolating diagnostic I/O hid a genuinely stopped game");
}

PBD_TEST(PbdPeerLog, StopLeavesAWorkerBehindThatTheDiskNeverGivesBack)
{
	using namespace std::chrono_literals;
	static disk output; // Outlives the test: the worker left in the stalled write still owns its file.
	std::future<void> stopped;
	bool blocked = false, bounded = false, complete = false;
	{
		pbd::peer_log::buffered_file<reported_file, 32768> log;
		check(log.open(&output));
		check(log.write("header\n", 7) == 7);
		output.stall = true;
		pbd::test::release_on_exit unblock([&]
			{
				output.stall = false;
				output.release.release();
			});
		check(log.start());
		blocked = output.entered.try_acquire_for(1s);
		stopped = std::async(std::launch::async, [&]
			{
				log.stop();
			});
		bounded = stopped.wait_for(5s) == std::future_status::ready;
		complete = static_cast<bool>(log);
		unblock.finish();
		stopped.wait();
	}
	check(blocked && bounded, "closing a log waited for a stalled disk");
	check(!complete, "a log whose writer was left behind counts as complete");
	check(output.closed.try_acquire_for(5s), "the writer left behind never closed its file");
}

PBD_TEST(PbdPeerLog, ATraceReportsItsOwnGapOnceWithoutWritingAPeerMarker)
{
	static std::atomic<unsigned> failures{0};
	for (const bool short_write : {false, true})
	{
		disk output;
		output.short_write = short_write;
		pbd::peer_log::buffered_file<file, 16> trace;
		check(trace.open(&output));
		failures = 0;
		std::promise<void> release;
		check(trace.start({}, [&](auto work)
			{
				return std::thread([ready = release.get_future(), work = std::move(work)]() mutable
					{
						ready.wait();
						work();
					});
			},
			[]() noexcept
			{
				++failures;
			}));
		pbd::test::release_on_exit unblock([&]
			{
				release.set_value();
			});
		check(trace.write("first", 5) == 5 && trace.write("second", 6) == 6);
		if (!short_write)
			check(!trace.write("overflow", 8));
		check(output.text.empty());
		unblock.finish();
		trace.stop();
		check(!trace && failures == 1 && output.text == (short_write ? "firstsecon" : "firstsecond"));
	}
}

PBD_TEST(PbdPeerLog, WorkerDrainsFinalRowsBeforeItsFileIsDestroyed)
{
	disk output;
	pbd::peer_log::buffered_file<file, 32768> log;
	check(log.open(&output));
	log.start();
	std::string expected;
	bool accepted = true;
	for (unsigned row = 0; row < 1000; ++row)
	{
		const auto text = std::to_string(row) + "\n";
		expected += text;
		accepted &= log.write(text.data(), text.size()) == text.size();
	}
	log.stop();
	check(accepted && log);
	check(output.text == expected);
	disk next;
	check(log.open(&next));
	log.start();
	check(log.write("next\n", 5) == 5);
	log.stop();
	check(next.text == "next\n" && output.text == expected, "reopening reused an old queue or file");
}

PBD_TEST(PbdPeerLog, RealDiagnosticFileIsExclusiveAndPreservesUtf8Paths)
{
	const pbd::test::temporary_directory directory;
	const auto path = directory.path / std::filesystem::path(u8"pbd-peer-log-\u00e9.jsonl");
	const auto name = pbd::env::to_utf8(path);
	{
		pbd::peer_log::buffered_file<pbd::peer_log::diagnostic_file, 128> log;
		check(log.open(name));
		log.start();
		check(log.write("header\nterminal\n", 16) == 16);
		log.stop();
		check(log);
		pbd::peer_log::diagnostic_file duplicate;
		check(!duplicate.open(name), "an existing peer log was truncated");
	}
	std::ifstream input(path, std::ios::binary);
	const std::string text{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
	check(text == "header\nterminal\n", "the real file lost queued bytes at shutdown");
}
