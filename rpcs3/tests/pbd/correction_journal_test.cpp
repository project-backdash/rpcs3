#include "pbd_test.h"
#include "release_on_exit.h"
#include "pbd_test_directory.h"
#include "Emu/PBD/core/rollback/pbd_correction_journal.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <semaphore>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using pbd::test::check;
using kind = pbd::correction_journal::kind;
using namespace std::chrono_literals;

namespace
{
	// A disk the test controls: it can hold a write until released, cut writes to half or throw.
	struct disk
	{
		std::mutex mutex;
		std::condition_variable written;
		std::string text;
		std::atomic<bool> stall{false}, throws{false}, cancelled{false};
		std::atomic<int> short_writes{0};
		std::counting_semaphore<64> entered{0}, release{0}, closed{0};

		bool wait_for_bytes(std::size_t count)
		{
			std::unique_lock lock(mutex);
			return written.wait_for(lock, 5s, [&]
				{
					return text.size() >= count;
				});
		}

		std::string contents()
		{
			std::lock_guard lock(mutex);
			return text;
		}
	};

	struct file
	{
		std::shared_ptr<disk> owned;
		disk* target = nullptr;
		bool open(std::shared_ptr<disk> value)
		{
			owned = std::move(value);
			return open(owned.get());
		}
		~file()
		{
			if (target)
				target->closed.release();
		}
		bool open(disk* value)
		{
			target = value;
			return true;
		}
		std::size_t write(const void* bytes, std::size_t size)
		{
			if (target->stall.load())
			{
				target->entered.release();
				target->release.acquire();
			}
			if (target->throws.load())
				throw std::runtime_error("unavailable disk");
			if (target->cancelled.load())
				return 0;
			std::size_t written = size;
			if (target->short_writes.load() > 0 && size)
			{
				target->short_writes--;
				written = size / 2;
			}
			std::lock_guard lock(target->mutex);
			target->text.append(static_cast<const char*>(bytes), written);
			target->written.notify_one();
			return written;
		}
	};

	std::vector<std::string> lines(const std::string& text)
	{
		std::vector<std::string> result;
		for (std::size_t at = 0; at < text.size();)
		{
			const auto end = text.find('\n', at);
			result.push_back(text.substr(at, end == std::string::npos ? std::string::npos : end - at));
			at = end == std::string::npos ? text.size() : end + 1;
		}
		return result;
	}

	std::uint64_t field(const std::string& row, std::string_view name)
	{
		const auto key = "\"" + std::string(name) + "\":";
		const auto at = row.find(key);
		check(at != std::string::npos, "summary field missing: " + std::string(name));
		return std::stoull(row.substr(at + key.size()));
	}

	bool summary(const std::string& row)
	{
		return row.starts_with("{\"type\":\"correction_journal_end\",");
	}

	// Rows shaped like the ones the session writes.
	std::string predicted(unsigned index)
	{
		return "{\"type\":\"predicted_update\",\"index\":" + std::to_string(index) +
		       ",\"completed\":true,\"failure\":null,\"raw\":[0,16],\"after_counter\":5,\"held\":[0,16],\"rising\":[0,16]}\n";
	}
	std::string corrected(unsigned index)
	{
		return "{\"type\":\"corrected_update\",\"index\":" + std::to_string(index) +
		       ",\"elapsed_ns\":812345,\"completed\":true,\"failure\":null,\"raw\":[0,16],\"before_counter\":4,\"after_counter\":5,"
		       "\"ports\":[{\"port\":0,\"injected\":true,\"posted\":true,\"injected_r3\":0,\"raw\":0,\"effective\":0,\"held\":0,\"rising\":0,\"stored_held\":0,"
		       "\"stored_rising\":0},"
		       "{\"port\":1,\"injected\":true,\"posted\":true,\"injected_r3\":16,\"raw\":16,\"effective\":16,\"held\":16,\"rising\":16,\"stored_held\":16,"
		       "\"stored_rising\":16}]}\n";
	}
	const std::string restore =
		"{\"type\":\"correction\",\"correct_at\":130,\"depth\":3,\"predict_raw\":0,\"restored\":true,\"reason\":null,\"undo_pages\":[[268435456,1,2,127]]}\n";
	const std::string window_end = "{\"type\":\"correction_end\",\"boundary\":130,\"correction_wall_ns\":3120000}\n";
	const std::string arm = "{\"type\":\"fault_arm\",\"armed\":12,\"by_mb\":[[268435456,12]]}\n";
	const std::string policy = "{\"type\":\"undo_policy\",\"admit_rsx_io\":false,\"deny_spans\":0,\"static_pages\":40}\n";
	const std::string timing = "{\"type\":\"host_timing\",\"through\":600,\"end\":false,\"live_ticks\":600}\n";

	template <typename Sink>
	bool put(Sink& journal, kind type, const std::string& row)
	{
		return journal.write(type, row.data(), row.size());
	}
} // namespace

PBD_TEST(PbdCorrectionJournal, AWorkerThatCannotStartDisablesTheQueue)
{
	disk output;
	pbd::correction_journal::sink<file, 4096> journal;
	check(journal.open(&output));
	check(!journal.start({}, [](auto) -> std::thread
		{
			throw std::runtime_error("no worker");
		}));
	check(!journal && !put(journal, kind::fault, arm) && !journal.finish());
}

PBD_TEST(PbdCorrectionJournal, FormattingBelongsToTheOpenJournal)
{
	disk output;
	pbd::correction_journal::sink<file, 4096> journal;
	unsigned formatted = 0;
	const auto format = [&]() -> std::string
	{
		if (!formatted++)
			throw std::bad_alloc{};
		return "next\n";
	};
	check(!journal.write_line(kind::predicted_update, format) && !formatted);
	check(journal.open(&output) && journal.start());
	check(!journal.write_line(kind::corrected_update, format));
	check(journal.write_line(kind::predicted_update, format) && formatted == 2);
	check(journal.finish());
	journal.close();
	check(output.contents().starts_with("next\n") && field(output.contents(), "dropped_corrected_update") == 1);
	check(!journal.write_line(kind::corrected_update, format) && formatted == 2);
}

PBD_TEST(PbdCorrectionJournal, AcceptedRowsAreByteIdenticalAndTheSummaryComesLast)
{
	disk output;
	pbd::correction_journal::sink<file, 4096> journal;
	check(!journal);
	check(journal.open(&output));
	journal.start();
	check(journal);
	const std::vector<std::pair<kind, std::string>> rows{{kind::undo_policy, policy}, {kind::fault, arm}, {kind::predicted_update, predicted(127)},
		{kind::predicted_update, predicted(128)}, {kind::correction, restore}, {kind::corrected_update, corrected(127)},
		{kind::corrected_update, corrected(128)}, {kind::correction_end, window_end}, {kind::host_timing, timing}};
	std::string expected;
	bool accepted = true;
	for (const auto& [type, row] : rows)
	{
		expected += row;
		accepted &= put(journal, type, row);
	}
	journal.close();
	check(accepted && !journal);
	check(!put(journal, kind::host_timing, timing), "a closed journal took a row");
	const auto text = output.contents();
	check(text.starts_with(expected), "accepted rows changed on their way to the file");
	const auto tail = lines(text.substr(expected.size()));
	check(tail.size() == 1 && summary(tail[0]) && text.ends_with("}\n"), "the file does not end with exactly one summary row");
	const auto& end = tail[0];
	check(field(end, "rows_written") == 9 && field(end, "bytes_written") == expected.size());
	check(field(end, "rows_dropped") == 0 && field(end, "bytes_dropped") == 0 && field(end, "rows_unwritten") == 0);
	check(field(end, "queue_capacity_bytes") == 4096 && field(end, "queue_high_water_bytes") >= corrected(128).size() &&
		  field(end, "queue_high_water_bytes") <= 4096);
	check(end.find("\"write_failed\":false}") != std::string::npos);
	check(end.find("\"owner_enqueue_max_ns\":") != std::string::npos && end.find("\"worker_write_max_ns\":") != std::string::npos);
}

PBD_TEST(PbdCorrectionJournal, RestoresAndReplayWindowsKeepTheirValuesUntilTheWriterReadsThem)
{
	disk output;
	pbd::correction_journal::sink<file, 4096> journal;
	check(journal.open(&output));
	check(put(journal, kind::undo_policy, policy));
	{
		pbd::correction_journal::restore_record snapshot{};
		snapshot.at = 49;
		snapshot.depth = 2;
		snapshot.applied = 2;
		snapshot.cid = 6;
		snapshot.marker = -1;
		std::string reason = "lock \"held\"";
		std::array<std::array<std::uint32_t, 3>, 2> busy{{{19, 0, 3}, {9, 0xffffffffu, 1}}};
		std::array<std::array<std::uint32_t, 4>, 2> undo{{{4096, 1, 2, 47}, {8192, 3, 4, 48}}};
		std::array<std::array<std::uint32_t, 2>, 1> foreign{{{16384, 48}}};
		check(journal.write(snapshot, {reason.c_str(), nullptr, busy, "[5,9]", undo, foreign}));
		undo.fill({});
		foreign.fill({});
		reason.clear();
		busy.fill({});
	}
	pbd::correction_journal::window_record window{};
	window.boundary = 49;
	window.wall_ns = 5'900'000'001;
	window.hooks[1] = {123, 456, 2};
	window.hooks[7] = {234, 567, 3};
	window.cid = 6;
	window.marker = -1;
	window.hit_after_us = -1;
	window.endpoint_changes = 2;
	check(journal.write(window));
	window = {};
	check(journal.write(pbd::correction_journal::remap_record{48, 4294963200u, 8192, 1, true}));
	check(put(journal, kind::host_timing, timing));
	journal.start();
	journal.close();

	const std::string expected = policy +
	                             R"({"type":"correction","correct_at":49,"depth":2,"predict_raw":0,"restored":false,)"
	                             R"("reason":"lock \"held\"","locks_free":false,"locks_wait_ns":0,)"
	                             R"("locks_busy":[[19,0,3],[9,4294967295,1]],"locks_forced":false,"suspend_ns":0,"suspend_skipped":null,)"
	                             R"("restored_bytes":0,"readback_ok":false,"readback_differing_bytes":0,)"
	                             R"("readback_differing_excluded_bytes":0,"readback_spans":[[5,9]],"restore_ns":0,)"
	                             R"("rewind_ns":0,"readback_ns":0,"rearm_ns":0,"readback_checked":false,)"
	                             R"("exclusion_file_ranges":0,"undo_pages_applied":2,"undo_pages_available":0,)"
	                             R"("undo_duplicates_omitted":0,"undo_excluded_bytes":0,)"
	                             R"("undo_saves_total":0,)"
	                             R"("undo_overflows":0,"undo_pages":[[4096,1,2,47],[8192,3,4,48]],)"
	                             R"("published_before":0,)"
	                             R"("fault_captures":0,"fault_foreign":0,"fault_foreign_pages":0,"fault_shared":0,"fault_armed_pages":0,)"
	                             R"("fault_capture_ns":0,"fault_arm_ns":0,"fault_arm_calls":0,"fault_remaps":0,"remapped_in_window":false,)"
	                             R"("undo_foreign_pages":[[16384,48]],"cid":6,"marker":-1,"rsx_ended":0,"rsx_skipped":0,)"
	                             R"("rsx_parked":0,"rsx_get":0,"rsx_put":0})"
	                             "\n"
	                             R"({"type":"correction_end","boundary":49,)"
	                             R"("correction_wall_ns":5900000001,"replay_vblank":false,"virtual_vblanks_granted":0,)"
	                             R"("virtual_vblanks_posted":0,"virtual_vblanks_pending":0,)"
	                             R"("replay_skip_draws":false,"frames_skipped_total":0,"withhold_exact":false,)"
	                             R"("withhold_flagged_total":0,"withhold_estimated":0,"window_hook_ns":0,)"
	                             R"("window_hook_by_pc":[[123,456,2],[234,567,3]],"flip_absorbed":0,"flip_redelivered":0,)"
	                             R"("flip_dropped":0,"flip_resets":0,"audio_underruns_begin":0,"audio_underruns":0,)"
	                             R"("audio_advances_begin":0,"audio_advances":0,"audio_silence_begin":0,"audio_silence":0,)"
	                             R"("cid":6,"marker":-1,"marker_hit":false,"marker_lag_frames":0,"marker_hit_replayed":0,)"
	                             R"("marker_hit_after_us":-1,"rsx_ended_end":0,"rsx_skipped_end":0,"rsx_parked_end":0,)"
	                             R"("handshake_waits":0,"handshake_passed":0,"withheld_at_risk_total":0,)"
	                             R"("expired_withheld_total":0,"peer_dropped_foreign":0,)"
	                             R"("peer_endpoint_changes":2})"
	                             "\n"
	                             R"({"type":"fault_remap","tick":48,"addr":4294963200,"size":8192,"writable":true,"armed":1})"
	                             "\n" +
	                             timing;
	const auto text = output.contents();
	check(text.starts_with(expected), "the writer changed a correction record");
	const auto tail = lines(text.substr(expected.size()));
	check(tail.size() == 1 && summary(tail.front()));
	check(field(tail.front(), "rows_written") == 5);
	check(field(tail.front(), "bytes_written") == expected.size());
}

PBD_TEST(PbdCorrectionJournal, ProtectedPagesAreCountedByMebibyte)
{
	const std::array<std::uint32_t, 4> pages{0x10000, 0x10001, 0x100ff, 0x10100};
	check(pbd::correction_journal::arm_line(pages) == "{\"type\":\"fault_arm\",\"armed\":4,\"by_mb\":[[268435456,3],[269484032,1]]}\n");
}

PBD_TEST(PbdCorrectionJournal, AFullQueueDropsTheWindowRowAndTheWholePageList)
{
	using namespace pbd::correction_journal;
	disk output;
	constexpr auto capacity = sizeof(header) + sizeof(window_record);
	sink<file, capacity> journal;
	check(journal.open(&output));
	window_record window{};
	check(journal.write(window));
	check(!journal.write(window));
	std::array<std::array<std::uint32_t, 4>, 128> pages{};
	check(!journal.write(restore_record{}, {nullptr, nullptr, {}, {}, pages, {}}));
	journal.start();
	journal.close();

	const auto result = lines(output.contents());
	check(result.size() == 2 && summary(result.back()));
	const auto& end = result.back();
	check(field(end, "rows_written") == 1 && field(end, "rows_dropped") == 2);
	check(field(end, "dropped_correction_end") == 1 && field(end, "dropped_correction") == 1);
	check(field(end, "queue_high_water_bytes") == capacity);
	const auto bytes = sizeof(window) + sizeof(restore_record) + sizeof(restore_lengths) + sizeof(pages);
	check(field(end, "bytes_dropped") == bytes);
}

PBD_TEST(PbdCorrectionJournal, NumbersAndTextCanCrossTheEndOfTheQueueAtAnyByte)
{
	using namespace pbd::correction_journal;
	record_buffer<31> buffer;
	const std::uint64_t number = 0xfedcba9876543210ULL;
	const std::string text = "two pages";
	for (std::size_t at = 0; at < 31; ++at)
	{
		const header item{encoding::restore, static_cast<std::uint32_t>(sizeof(number) + text.size())};
		buffer.copy(at, bytes_of(item));
		buffer.copy(at + sizeof(item), bytes_of(number));
		buffer.copy(at + sizeof(item) + sizeof(number), text);
		const auto received = buffer.view(at, sizeof(item)).read<header>();
		check(received.form == item.form && received.length == item.length);
		auto row = buffer.view(at + sizeof(item), received.length);
		check(row.read<std::uint64_t>() == number);
		check(row.text(text.size()) == text);
		check(row.first.empty() && row.second.empty());
	}
}

PBD_TEST(PbdCorrectionJournal, SummaryRowStatesEveryTotal)
{
	pbd::correction_journal::totals t;
	t.rows_written = 1200;
	t.bytes_written = 345678;
	t.dropped_by_kind = {3, 1, 0, 2, 0, 0, 0};
	t.rows_dropped = 6;
	t.bytes_dropped = 2048;
	t.rows_unwritten = 4;
	t.capacity = 4194304;
	t.high_water = 65536;
	t.enqueue_max_ns = 950;
	t.write_max_ns = 812000000;
	t.slow_writes = {7, 3, 2, 1, 1};
	t.write_failed = true;
	const auto row = pbd::correction_journal::summary_row(t);
	check(
		row ==
		"{\"type\":\"correction_journal_end\",\"rows_written\":1200,\"bytes_written\":345678,\"rows_dropped\":6,\"bytes_dropped\":2048,"
		"\"dropped_predicted_update\":3,\"dropped_corrected_update\":1,\"dropped_correction\":0,\"dropped_correction_end\":2,\"dropped_fault\":0,"
		"\"dropped_host_timing\":0,\"dropped_undo_policy\":0,"
		"\"rows_unwritten\":4,\"queue_capacity_bytes\":4194304,\"queue_high_water_bytes\":65536,\"owner_enqueue_max_ns\":950,\"worker_write_max_ns\":812000000,"
		"\"worker_writes_over_ms\":{\"1\":7,\"5\":3,\"16.7\":2,\"50\":1,\"100\":1},\"write_failed\":true}\n");
	// Tools pick rows by a quoted type name, such as any line containing "correction_end": none may match this row.
	for (const char* name : pbd::correction_journal::kind_names)
		check(row.find("\"" + std::string(name) + "\"") == std::string::npos, std::string("the summary quotes the row type ") + name);
}

PBD_TEST(PbdCorrectionJournal, OwnerNeverWaitsForAStalledDiskAndDropsWholeRowsWithCountsWhenFull)
{
	// A slow close can detach the worker, so its file shares ownership of this disk.
	const auto storage = std::make_shared<disk>();
	auto& output = *storage;
	// Policy, three predicted rows and a corrected one leave less room than the short correction_end needs.
	constexpr std::size_t capacity = 960;
	pbd::correction_journal::sink<file, capacity> journal;
	check(journal.open(storage));
	pbd::test::release_on_exit unblock([&]
		{
			output.stall = false;
			output.release.release();
		});
	output.stall = true;
	check(journal.start());
	check(put(journal, kind::undo_policy, policy));
	check(output.entered.try_acquire_for(2s), "the worker never reached the disk");
	// The worker is now held inside its write. The owner keeps producing, beyond the queue's capacity.
	struct offered
	{
		kind type;
		std::string row;
		bool accepted;
	};
	auto producer = std::async(std::launch::async, [&]
		{
			std::vector<offered> result;
			const std::string overlarge = "{\"type\":\"correction\",\"undo_pages\":[" + std::string(1100, '1') + "]}\n";
			for (unsigned i = 0; i < 40; ++i)
			{
				const auto row = i % 4 == 3 ? corrected(i) : predicted(i);
				const auto type = i % 4 == 3 ? kind::corrected_update : kind::predicted_update;
				result.push_back({type, row, put(journal, type, row)});
				if (i % 10 == 0)
					result.push_back({kind::correction, overlarge, put(journal, kind::correction, overlarge)});
				if (i == 20)
					result.push_back({kind::correction_end, window_end, put(journal, kind::correction_end, window_end)});
			}
			return result;
		});
	const bool finished_while_stalled = producer.wait_for(5s) == std::future_status::ready;
	unblock.finish();
	check(finished_while_stalled, "the owner waited for the disk");
	const auto rows = producer.get();
	journal.close();

	std::string expected = policy;
	std::array<std::uint64_t, pbd::correction_journal::kind_count> dropped{};
	std::uint64_t dropped_rows = 0, dropped_bytes = 0, written_rows = 1, accepted = 0;
	for (const auto& entry : rows)
	{
		const auto count = static_cast<std::uint64_t>(std::count(entry.row.begin(), entry.row.end(), '\n'));
		if (entry.accepted)
		{
			expected += entry.row;
			written_rows += count;
			accepted++;
			continue;
		}
		dropped[static_cast<std::size_t>(entry.type)] += count;
		dropped_rows += count;
		dropped_bytes += entry.row.size();
	}
	check(accepted > 0 && dropped[static_cast<std::size_t>(kind::predicted_update)] > 0 && dropped[static_cast<std::size_t>(kind::correction)] == 4 &&
			  dropped[static_cast<std::size_t>(kind::correction_end)] == 1,
		"the test did not fill the queue as intended");
	const auto text = output.contents();
	check(text.starts_with(expected), "accepted rows were reordered, cut or mixed with dropped ones");
	const auto tail = lines(text.substr(expected.size()));
	check(tail.size() == 1 && summary(tail[0]));
	const auto& end = tail[0];
	check(field(end, "rows_written") == written_rows && field(end, "bytes_written") == expected.size());
	check(field(end, "rows_dropped") == dropped_rows && field(end, "bytes_dropped") == dropped_bytes);
	for (std::size_t k = 0; k < pbd::correction_journal::kind_count; ++k)
		check(field(end, std::string("dropped_") + pbd::correction_journal::kind_names[k]) == dropped[k],
			std::string("wrong drop count for ") + pbd::correction_journal::kind_names[k]);
	check(field(end, "queue_high_water_bytes") <= capacity && field(end, "queue_high_water_bytes") > capacity - corrected(0).size());
	check(field(end, "worker_write_max_ns") > 0);
}

PBD_TEST(PbdCorrectionJournal, WorkerDrainsInOrderAcrossManyWraps)
{
	disk output;
	pbd::correction_journal::sink<file, 4000> journal;
	check(journal.open(&output));
	journal.start();
	std::string expected;
	// Sixteen rows and the previous batch's last entry fit together. Wait for the bytes so a slow
	// worker cannot turn this into another queue overflow test.
	for (unsigned i = 0; i < 2000; ++i)
	{
		const auto row = predicted(i);
		check(put(journal, kind::predicted_update, row), "a batch that fits lost a row");
		expected += row;
		if (i % 16 == 15)
			check(output.wait_for_bytes(expected.size()), "the worker stopped draining the queue");
	}
	journal.close();
	const auto text = output.contents();
	check(text.starts_with(expected));
	const auto tail = lines(text.substr(expected.size()));
	check(tail.size() == 1 && summary(tail[0]) && field(tail[0], "rows_dropped") == 0 && field(tail[0], "bytes_written") == expected.size());
}

namespace
{
	struct enqueue_clock
	{
		static inline std::function<void()> before_elapsed;
		static inline unsigned reads = 0;
		static auto now()
		{
			if (++reads == 2)
				before_elapsed();
			return std::chrono::nanoseconds(reads * 77);
		}
	};
}

PBD_TEST(PbdCorrectionJournal, TheLastOfferIncludesItsEnqueueTime)
{
	disk output;
	pbd::correction_journal::sink<file, 4096, enqueue_clock> journal;
	check(journal.open(&output));
	journal.start();
	check(journal.finish(2s));
	bool finished = false;
	enqueue_clock::reads = 0;
	enqueue_clock::before_elapsed = [&] { finished = journal.finish(2s); };
	const bool accepted = put(journal, kind::host_timing, timing);
	enqueue_clock::before_elapsed = {};
	check(accepted && finished && journal.finish(2s));
	journal.close();
	const auto all = lines(output.contents());
	check(!all.empty() && summary(all.back()) && field(all.back(), "owner_enqueue_max_ns") == 77);
}

PBD_TEST(PbdCorrectionJournal, SessionEndGetsTheSummaryAndALateRowGetsAFreshOne)
{
	disk output;
	pbd::correction_journal::sink<file, 4096> journal;
	check(journal.open(&output));
	journal.start();
	check(put(journal, kind::predicted_update, predicted(1)) && put(journal, kind::predicted_update, predicted(2)));
	check(journal.finish(2s), "the summary was not written");
	auto all = lines(output.contents());
	check(all.size() == 3 && summary(all[2]) && field(all[2], "rows_written") == 2);
	// A closing host_timing row can follow the end; the file still ends with a summary that counts it.
	check(put(journal, kind::host_timing, timing));
	check(journal.finish(2s));
	all = lines(output.contents());
	check(all.size() == 5 && all[3] + "\n" == timing && summary(all[4]) && field(all[4], "rows_written") == 3);
	journal.close();
	check(lines(output.contents()).size() == 5, "close repeated a summary with nothing new");
}

PBD_TEST(PbdCorrectionJournal, ShutdownIsBoundedWhileTheDiskStaysStalled)
{
	const auto storage = std::make_shared<disk>();
	auto& output = *storage;
	std::atomic<int> cancels{0};
	pbd::correction_journal::sink<file, 4096> journal;
	check(journal.open(storage));
	pbd::test::release_on_exit unblock([&]
		{
			output.stall = false;
			output.release.release();
		});
	output.stall = true;
	journal.start([&](std::thread&)
		{
			cancels++;
		});
	check(put(journal, kind::predicted_update, predicted(1)));
	check(output.entered.try_acquire_for(2s));
	check(put(journal, kind::predicted_update, predicted(2)), "the queue refused a row while the disk was stalled");
	// Teardown must return before the disk recovers. Release the worker even if teardown regresses and waits for it.
	auto shutdown = std::async(std::launch::async, [&]
		{
			const bool summarized = journal.finish(0ms);
			journal.close();
			return summarized;
		});
	const bool returned = shutdown.wait_for(5s) == std::future_status::ready;
	const bool left_behind = !output.closed.try_acquire();
	unblock.finish();
	const bool worker_ended = output.closed.try_acquire_for(5s);
	check(returned && !shutdown.get(), "teardown waited for the disk or claimed a summary it could not write");
	check(cancels == 2 && left_behind, "the stalled write was not cancelled before the writer was left behind");
	check(worker_ended, "the writer left behind never ended after the disk recovered");
	check(output.contents().find("correction_journal_end") == std::string::npos, "a cancelled journal claimed to be complete");
}

PBD_TEST(PbdCorrectionJournal, CancelledWriteClosesTheFileWithoutPublishingRows)
{
	disk output;
	pbd::correction_journal::sink<file, 4096> journal;
	check(journal.open(&output));
	output.stall = true;
	journal.start([&](std::thread&)
		{
			output.cancelled = true;
			output.stall = false;
			output.release.release();
		});
	check(put(journal, kind::predicted_update, predicted(1)));
	check(output.entered.try_acquire_for(2s));
	journal.close();
	check(output.cancelled && output.closed.try_acquire_for(5s), "the cancelled writer never closed its file");
	check(output.contents().empty());
}

PBD_TEST(PbdCorrectionJournal, AShortSummaryDoesNotAcknowledgeTheEnd)
{
	disk output;
	pbd::correction_journal::sink<file, 4096> journal;
	check(journal.open(&output) && journal.start());
	const auto row = predicted(1);
	check(put(journal, kind::predicted_update, row) && output.wait_for_bytes(row.size()));
	output.short_writes = 1;
	check(!journal.finish(2s) && output.short_writes == 0);
	const auto partial = output.contents();
	check(partial.starts_with(row) && partial.size() > row.size() && !partial.ends_with("}\n"));
	check(!journal.finish(2s), "a second caller sees the same failed summary");
	journal.close();
	check(output.contents() == partial, "no repeated write without new offers");
}

PBD_TEST(PbdCorrectionJournal, FailedWriteDropsLaterRowsAndTheSummaryStartsItsOwnLine)
{
	disk output;
	output.short_writes = 1;
	pbd::correction_journal::sink<file, 4096> journal;
	check(journal.open(&output));
	journal.start();
	check(put(journal, kind::predicted_update, predicted(1)));
	// The worker has met the short write once the summary is out; later rows are dropped, not queued behind it.
	check(journal.finish(2s));
	check(!put(journal, kind::corrected_update, corrected(2)));
	check(journal.finish(2s), "publish the intermediate summary before the next drop");
	check(!put(journal, kind::correction_end, window_end));
	journal.close();
	const auto all = lines(output.contents());
	check(all.size() >= 4 && all[0] + "\n" != predicted(1) && output.contents().ends_with("}\n"));
	std::uint64_t dropped = 0;
	for (std::size_t i = 1; i < all.size(); ++i)
	{
		const auto& row = all[i];
		check(summary(row) && field(row, "rows_written") == 0 && field(row, "rows_unwritten") == 1);
		check(row.find("\"write_failed\":true}") != std::string::npos);
		const auto current = field(row, "rows_dropped");
		check(current >= dropped && current <= 2);
		dropped = current;
	}
	check(field(all[1], "rows_dropped") == 0 && field(all[2], "rows_dropped") == 1 && dropped == 2);
	check(field(all.back(), "dropped_corrected_update") == 1 && field(all.back(), "dropped_correction_end") == 1);

	disk throwing;
	throwing.throws = true;
	pbd::correction_journal::sink<file, 4096> unavailable;
	check(unavailable.open(&throwing));
	unavailable.start();
	check(put(unavailable, kind::predicted_update, predicted(1)));
	unavailable.close();
	check(throwing.contents().empty());
}

PBD_TEST(PbdCorrectionJournal, RealFileIsCreatedExclusivelyAndKeepsEveryByte)
{
	const pbd::test::temporary_directory directory;
	const auto path = directory.path / std::filesystem::path(u8"pbd-tick-correction-é.jsonl");
	const auto name = pbd::env::to_utf8(path);
	const std::string rows = predicted(1) + restore + corrected(1) + window_end;
	{
		pbd::correction_journal::sink<> journal;
		check(journal.open(name));
		journal.start();
		check(put(journal, kind::predicted_update, predicted(1)) && put(journal, kind::correction, restore) &&
			  put(journal, kind::corrected_update, corrected(1)) && put(journal, kind::correction_end, window_end));
		// The launcher's live connection report reads the file while the game writes it.
		check(std::ifstream(path, std::ios::binary).is_open(), "the journal cannot be read while it is written");
		journal.close();
		pbd::correction_journal::sink<> duplicate;
		check(!duplicate.open(name), "an existing journal was truncated");
	}
	std::ifstream input(path, std::ios::binary);
	const std::string text{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
	check(text.starts_with(rows), "the real file lost or changed queued bytes");
	const auto tail = lines(text.substr(rows.size()));
	check(tail.size() == 1 && summary(tail[0]) && field(tail[0], "rows_written") == 4 && field(tail[0], "queue_capacity_bytes") == 1024 * 1024);
}
