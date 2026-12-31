#include "pbd_test.h"
#include "Emu/PBD/platform/pbd_directory_sync.h"
#include "release_on_exit.h"
#include "pbd_test_directory.h"

#include "Emu/PBD/core/util/pbd_file_host.h"
#include "Emu/PBD/core/util/pbd_numbered_files.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <semaphore>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

using pbd::test::check;
using namespace pbd::numbered_files;

PBD_TEST(PbdNumberedFiles, AReplacementRetriesOnlyOneTransientDenial)
{
	struct outcome
	{
		bool denied;
	};
	for (const bool transient : {true, false})
	{
		unsigned calls = 0;
		auto attempt = [&]
		{
			++calls;
			return outcome{calls == 1 && transient};
		};
		const auto result = pbd::file_host::replace_file(attempt);
		check(calls == (transient ? 2u : 1u) && !result.denied);
	}
	unsigned calls = 0;
	pbd::file_host::replace_file([&]
		{
			++calls;
			return outcome{true};
		});
	check(calls == 2);
}

PBD_TEST(PbdNumberedFiles, OnlyADeniedPlayerSaveWaitsForTheReaderToClose)
{
	using namespace std::chrono_literals;
	using pbd::file_host::kept_through;
	struct outcome
	{
		bool denied;
	};
	for (const auto hold : {0ms, 1ms, 5ms, 20ms, 45ms, 100ms})
		for (const auto through : {kept_through::power_loss, kept_through::process_end})
		{
			auto elapsed = 0ms;
			unsigned attempts = 0;
			const auto result = pbd::file_host::replace_file([&]
				{
					++attempts;
					return outcome{elapsed < hold};
				},
				through, [&](auto wait)
				{
					check(wait > 0ms);
					elapsed += wait;
				},
				[&]
				{
					return elapsed;
				});
			if (through == kept_through::process_end || hold == 0ms)
				check(elapsed == 0ms && attempts == (hold == 0ms ? 1u : 2u) && result.denied == (hold != 0ms));
			else
				check(result.denied == (hold > 50ms) && elapsed >= std::min(hold, 50ms) && elapsed <= 50ms);
		}
}

PBD_TEST(PbdNumberedFiles, TimeSpentWritingAlsoCountsAgainstTheSaveRetryBudget)
{
	using namespace std::chrono_literals;
	struct outcome
	{
		bool denied, failed;
	};
	for (const auto cost : {0ms, 43ms, 51ms})
	{
		auto elapsed = 0ms;
		unsigned attempts = 0;
		const auto result = pbd::file_host::replace_file([&]
			{
				check(elapsed <= 50ms);
				++attempts;
				elapsed += cost;
				return outcome{attempts == 1, true};
			},
			pbd::file_host::kept_through::power_loss, [&](auto wait)
			{
				elapsed += wait;
				check(elapsed <= 50ms);
			},
			[&]
			{
				return elapsed;
			});
		check(result.failed && attempts == (cost > 50ms ? 1u : 2u));
	}
	auto late = 0ms;
	const auto denied = pbd::file_host::replace_file([&]
		{
			check(late == 0ms, "a late wakeup cannot start another write");
			return outcome{true, true};
		},
		pbd::file_host::kept_through::power_loss, [&](auto)
		{
			late += 60ms;
		},
		[&]
		{
			return late;
		});
	check(denied.failed && late == 60ms);
}

PBD_TEST(PbdNumberedFiles, OnlyANoReplaceMoveCanSubstituteForMissingHardLinks)
{
	for (const auto failure : {std::errc::operation_not_supported, std::errc::operation_not_permitted,
			 std::errc::file_exists, std::errc::io_error})
	{
		const bool unsupported = failure == std::errc::operation_not_supported || failure == std::errc::operation_not_permitted;
		for (const bool taken : {false, true})
		{
			auto error = std::make_error_code(failure);
			bool attempted = false;
			const bool moved = pbd::file_host::move_if_link_unsupported(error, [&]
				{
					attempted = true;
					return taken ? std::make_error_code(std::errc::file_exists) : std::error_code{};
				});
			check(attempted == unsupported && moved == (unsupported && !taken));
			check(!unsupported ? error == failure : taken ? error == std::errc::file_exists :
															!error);
		}
	}
}

PBD_TEST(PbdNumberedFiles, SlowReadsNeverHoldTheGameOrReturnAnotherSerial)
{
	std::atomic<bool> entered{false}, release{false}, allow_second{false};
	std::array<std::atomic<unsigned>, 3> attempts{};
	background_reader reader([&](std::uint64_t serial) -> result<std::string>
		{
			++attempts.at(serial - 1);
			if (serial == 1)
			{
				entered.store(true);
				while (!release.load())
					std::this_thread::yield();
				return {"first command", {}};
			}
			if (serial == 2)
				return !allow_second.load() ? result<std::string>{{}, "read_failed"} : result<std::string>{"second command", {}};
			return {{}, "file_too_large"};
		});
	struct unblock
	{
		std::atomic<bool>& value;
		~unblock()
		{
			value.store(true);
		}
	} cleanup{release};
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while (!entered.load() && std::chrono::steady_clock::now() < deadline)
		std::this_thread::yield();
	check(entered.load());
	// The filesystem reader stays blocked throughout these production polls.
	for (unsigned i = 0; i < 10000; ++i)
		check(reader.poll(1).error == "pending");
	release.store(true);
	const auto await = [&](std::uint64_t serial, std::string_view error = {})
	{
		result<std::string> value;
		const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
		do
		{
			value = reader.poll(serial);
			if (value.value || (!error.empty() && value.error == error))
				return value;
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		} while (std::chrono::steady_clock::now() < until);
		return value;
	};
	check(await(1).value == "first command" && attempts[0].load() == 1);
	check(reader.poll(1).value == "first command" && attempts[1].load() == 0);
	check(!reader.poll(2).value);
	check(await(2, "read_failed").error == "read_failed");
	allow_second.store(true);
	check(await(2).value == "second command" && attempts[1].load() >= 2);
	check(await(3, "file_too_large").error == "file_too_large");
	check(reader.poll(3).error == "file_too_large" && attempts[2].load() == 1);
}

PBD_TEST(PbdNumberedFiles, SlowPublicationNeverHoldsTheProducerOrOvertakesASerial)
{
	std::atomic<bool> entered{false}, release{false};
	std::vector<std::pair<std::uint64_t, std::string>> published;
	background_writer<4> writer([&](std::uint64_t serial, const std::string& text)
		{
			entered.store(true);
			while (!release.load())
				std::this_thread::yield();
			published.emplace_back(serial, text);
			return publication_result{true, false, nullptr};
		});
	struct unblock
	{
		std::atomic<bool>& value;
		~unblock()
		{
			value.store(true);
		}
	} cleanup{release};
	check(writer.submit(1, "input-1"));
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
	while (!entered.load() && std::chrono::steady_clock::now() < deadline)
		std::this_thread::yield();
	check(entered.load());
	// The real consumer is inside a stalled filesystem operation. Submitting and filling the bounded queue still returns.
	// A row that may be left out leaves those places to the rows that must follow.
	check(writer.submit(2, "input-2", 2) && !writer.submit(3, "input-3", 2));
	check(writer.submit(3, "game_result") && writer.submit(4, "command_applied"));
	check(!writer.submit(5, "must not overwrite serial 1"));
	release.store(true);
	check(writer.flush(4));
	check((published == std::vector<std::pair<std::uint64_t, std::string>>{{1, "input-1"}, {2, "input-2"}, {3, "game_result"}, {4, "command_applied"}}));
	check(writer.submit(5, "next_set") && writer.flush(5));
	check(published.back() == std::pair<std::uint64_t, std::string>{5, "next_set"});
}

PBD_TEST(PbdNumberedFiles, AnIdleWriterWakesForEveryRowAndForItsEnd)
{
	// The writer waits without a time limit, so a row or an end that did not wake it would never be seen.
	std::vector<std::uint64_t> published;
	{
		background_writer<4> writer([&](std::uint64_t serial, const std::string&)
			{
				published.push_back(serial);
				return publication_result{true, false, nullptr};
			});
		for (std::uint64_t serial = 1; serial <= 60; ++serial)
		{
			check(writer.submit(serial, "row") && writer.flush(serial));
			check(published.size() == serial && published.back() == serial);
		}
		check(writer.submit(61, "last"));
	}
	check(published.size() == 61 && published.back() == 61, "the end publishes what is still queued");
	background_writer<> unused([](std::uint64_t, const std::string&)
		{
			return publication_result{true, false, nullptr};
		});
}

PBD_TEST(PbdNumberedFiles, FailedBackgroundPublicationCannotPublishALaterResult)
{
	std::vector<std::uint64_t> attempted;
	background_writer<> writer([&](std::uint64_t serial, const std::string&)
		{
			attempted.push_back(serial);
			return serial == 2 ? publication_result{false, false, "event_write_failed"} : publication_result{true, false, nullptr};
		});
	check(writer.submit(1, "first input"));
	// A consumer failure may race submission; neither schedule may let the terminal result pass serial 2.
	writer.submit(2, "second input");
	writer.submit(3, "game_result");
	check(!writer.flush(3) && std::string_view(writer.error()) == "event_write_failed");
	check((attempted == std::vector<std::uint64_t>{1, 2}));
	check(!writer.submit(4, "next result"));
}

PBD_TEST(PbdNumberedFiles, ASharingDenialRetriesTheInputsBeforeEndingTheStream)
{
	std::vector<std::string> attempts;
	background_writer<> writer([&](std::uint64_t, const std::string& text)
		{
			attempts.push_back(text);
			return attempts.size() == 1 ? publication_result{false, true} : publication_result{true, false, nullptr};
		});
	check(writer.submit(1, "inputs", 0, "stream end") && writer.flush(1));
	check((attempts == std::vector<std::string>{"inputs", "inputs"}));
}

PBD_TEST(PbdNumberedFiles, AFileThatMayBeLostLeavesItsSerialToItsStandIn)
{
	std::vector<std::pair<std::uint64_t, std::string>> published;
	background_writer<> writer([&](std::uint64_t serial, const std::string& text)
		{
			if (text == "spectator inputs")
				return publication_result{false, false, "event_write_failed"};
			published.emplace_back(serial, text);
			return publication_result{true, false, nullptr};
		});
	check(writer.submit(1, "spectator inputs", 0, "stream end") && writer.submit(2, "game_result"));
	check(writer.flush(2) && !writer.error());
	check((published == std::vector<std::pair<std::uint64_t, std::string>>{{1, "stream end"}, {2, "game_result"}}));
	// The stand-in belonged to that row alone.
	writer.submit(3, "spectator inputs");
	check(!writer.flush(3) && std::string_view(writer.error()) == "event_write_failed" && published.size() == 2);
}

namespace
{
	struct drain_clock
	{
		static inline std::atomic<bool> flushing{false};
		static inline std::chrono::steady_clock::time_point time{};
		static auto now()
		{
			return time;
		}
		static void pause(std::chrono::milliseconds delay)
		{
			if (delay == std::chrono::milliseconds(1))
			{
				flushing.store(true);
				flushing.notify_one();
			}
			else
				time += delay;
		}
	};
} // namespace

PBD_TEST(PbdNumberedFiles, ASetKeepsTheExactBlockedSerialPastPatienceAndTheFinalDrain)
{
	using namespace std::chrono_literals;
	for (const bool during_exit : {false, true})
	{
		drain_clock::time = {};
		std::vector<std::pair<std::uint64_t, std::string>> written;
		bool open = false;
		{
			background_writer<2, std::string, drain_clock> writer([&](std::uint64_t serial, const std::string& text)
				{
					if (!open)
						return publication_result{false, false};
					written.emplace_back(serial, text);
					return publication_result{true};
				},
				until_stop, false);
			check(writer.submit(4, "result"));
			drain_clock::time += 24h;
			writer.poll();
			check(!writer.flush(4) && writer.retrying() && !writer.error() && written.empty());
			check(writer.submit(5, "ready") && !writer.published(4));
			open = true;
			if (!during_exit)
			{
				writer.poll();
				check(writer.published(4) && !writer.published(5));
				check(writer.flush(5) && writer.flush(5));
			}
		}
		check((written == decltype(written){{4, "result"}, {5, "ready"}}));
	}
}

PBD_TEST(PbdNumberedFiles, AnOwnerPollCannotRestartTheHeadSerialDeadline)
{
	using namespace std::chrono_literals;
	drain_clock::time = {};
	unsigned attempts = 0;
	background_writer<2, std::string, drain_clock> writer([&](std::uint64_t serial, const std::string& text)
		{
			++attempts;
			check(serial == 1 && text == "receipt");
			return publication_result{false, true, "denied"};
		},
		60s, false);
	check(writer.submit(1, "receipt") && writer.submit(2, "consumed"));
	check(attempts == 1 && !writer.error());
	drain_clock::time += 59s;
	writer.poll();
	check(attempts == 2 && !writer.error());
	drain_clock::time += 1s;
	writer.poll();
	check(writer.error() && std::string_view(writer.error()) == "denied" && attempts == 3);
	check(!writer.flush(2));
}

PBD_TEST(PbdNumberedFiles, FinalDeliverySharesOneGraceAcrossReceiptsLeaveAndClose)
{
	using namespace std::chrono_literals;
	for (const bool lasting : {false, true})
	{
		drain_clock::flushing = false;
		drain_clock::time = {};
		std::vector<std::string> written;
		background_writer<2, std::string, drain_clock> writer([&](std::uint64_t serial, const std::string& text)
			{
				drain_clock::flushing.wait(false);
				const auto elapsed = drain_clock::now().time_since_epoch();
				if (elapsed < (serial == 1 ? 50ms : 100ms) || (serial == 2 && lasting))
					return publication_result{false, true};
				written.push_back(text);
				return publication_result{true};
			},
			60s);
		pbd::test::release_on_exit unblock([]
			{
				drain_clock::flushing.store(true);
				drain_clock::flushing.notify_all();
			});
		check(writer.submit(1, "received") && writer.submit(2, lasting ? "leave" : "stopped"));
		check(writer.flush(2) == !lasting);
		check(written.size() == (lasting ? 1u : 2u) && written.front() == "received");
		check(drain_clock::now().time_since_epoch() == (lasting ? final_grace : 100ms));
	}
}

PBD_TEST(PbdNumberedFiles, ABlockedRetryKeepsItsSerialWhileTheNextRowQueues)
{
	using namespace std::chrono_literals;
	using row = std::pair<std::uint64_t, std::string>;
	std::vector<row> attempts;
	std::binary_semaphore retrying{0}, resume{0};
	background_writer<2> writer([&](std::uint64_t serial, const std::string& text)
		{
			attempts.emplace_back(serial, text);
			if (attempts.size() == 1)
				return publication_result{false, false, "event_publish_failed"};
			if (attempts.size() == 2)
			{
				retrying.release();
				resume.acquire();
			}
			return publication_result{true, false, nullptr};
		},
		60s);
	check(writer.submit(1, "received"));
	const bool tried_again = retrying.try_acquire_for(5s);
	const bool queued = writer.submit(2, "consumed");
	resume.release();
	check(tried_again && queued && writer.flush(2));
	check((attempts == std::vector<row>{{1, "received"}, {1, "received"}, {2, "consumed"}}));
}

PBD_TEST(PbdNumberedFiles, TransientPublicationKeepsTheAppliedCommand)
{
	auto now = std::chrono::steady_clock::time_point{};
	unsigned attempts = 0, published = 0;
	const auto result = retry_publication([&]() -> publication_result
		{
			++attempts;
			if (attempts == 1)
				return {false, true, "event_publish_failed"};
			++published;
			return {true, false, nullptr};
		},
		[&]
		{
			now += std::chrono::milliseconds(1);
		},
		[&]
		{
			return now;
		});
	check(result.published && attempts == 2 && published == 1);
	attempts = 0;
	const auto failed = retry_publication([&]() -> publication_result
		{
			++attempts;
			return {false, true, "event_open_failed"};
		},
		[&]
		{
			now += std::chrono::milliseconds(1);
		},
		[&]
		{
			return now;
		});
	check(!failed.published && attempts == 17 && std::string_view(failed.error) == "event_open_failed");
	attempts = 0;
	const auto collision = retry_publication([&]() -> publication_result
		{
			++attempts;
			return {false, false, "event_publish_failed"};
		},
		[] {}, [&]
		{
			return now;
		});
	check(!collision.published && attempts == 1);
}

PBD_TEST(PbdNumberedFiles, ASeriesIsReadInTheOrderItWasWritten)
{
	for (const bool background : {false, true})
	{
		const pbd::test::temporary_directory folder;
		outgoing_series sent({folder.path, "note", ".txt"}, background);
		incoming_series received({folder.path, "note", ".txt"}, background);
		const auto next = [&]
		{
			const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
			auto text = received.next();
			while (text.error == "unavailable" && std::chrono::steady_clock::now() < until)
			{
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
				text = received.next();
			}
			return text;
		};
		check(received.next().error == "unavailable" && received.taken() == 0);
		check(!sent.send("one") && !sent.send("two") && sent.sent() == 2 && sent.flush() && !sent.error());
		check(std::filesystem::is_regular_file(folder.path / "note-2.txt"));
		check(next().value == "one" && next().value == "one", "a file is returned until it is taken");
		received.take();
		check(next().value == "two" && received.taken() == 1);
	}
}

PBD_TEST(PbdNumberedFiles, AFileThatIsThereAlreadyIsKeptAndItsNumberIsNotUsed)
{
	const pbd::test::temporary_directory folder;
	std::ofstream(folder.path / "note-1.json") << "first";
	const series files(folder.path, "note");
	outgoing_series sent(files);
	const char* refused = sent.send("second");
	check(refused && std::string_view(refused) == "event_publish_failed" && sent.sent() == 0);
	check(files.read(1, 16).value == "first");
	std::size_t left = 0;
	for ([[maybe_unused]] const auto& entry : std::filesystem::directory_iterator(folder.path))
		++left;
	check(left == 1, "the unpublished text is not left behind");
}

PBD_TEST(PbdNumberedFiles, AFileAnotherProgramHoldsIsNotThereYet)
{
	const pbd::test::temporary_directory folder;
	incoming_series received({folder.path, "note"}, false, 4);
	// A folder under the file's name is denied to the reader on every system.
	check(std::filesystem::create_directory(folder.path / "note-1.json"));
	check(received.next().error == "unavailable" && received.next().error == "unavailable");
	check(std::filesystem::remove(folder.path / "note-1.json"));
	std::ofstream(folder.path / "note-1.json") << "five5";
	check(received.next().error == "file_too_large");
	std::ofstream(folder.path / "note-1.json") << "four";
	check(received.next().value == "four");
	received.take();
	check(std::filesystem::create_directory(folder.path / "note-2.json"));
	check(received.next().error == "unavailable");
}

PBD_TEST(PbdNumberedFiles, OnlyBackgroundSavesNeedADurableDirectoryEntry)
{
	using namespace pbd::file_host;
	unsigned calls = 0;
	const auto sync = [&]
	{
		return ++calls == 2;
	};
	check(directory_saved(kept_through::process_end, sync) && calls == 0);
	check(!directory_saved(kept_through::power_loss, sync) && calls == 1);
	check(directory_saved(kept_through::power_loss, sync) && calls == 2);
}

PBD_TEST(PbdNumberedFiles, AStalePortraitTemporaryDoesNotClaimTheFinalName)
{
	using namespace pbd::file_host;
	const pbd::test::temporary_directory directory;
	check(publish_serial(directory.path / "missing" / "event.pbd", "data") == serial_publication::failed);
	const auto target = directory.path / "costume-77.jpg";
	const auto stale = directory.path / "costume-77.jpg.tmp";
	std::ofstream(stale) << "unfinished";
	check(publish_serial(target, "first") == serial_publication::published);
	check(publish_serial(target, "second") != serial_publication::published);
	std::string text;
	check((std::ifstream(target) >> text) && text == "first");
	check((std::ifstream(stale) >> text) && text == "unfinished");
	std::ofstream(directory.path / "event.pbd.tmp") << "pending";
	check(publish_serial(directory.path / "event.pbd", "later") == serial_publication::next_serial);
}

namespace
{
	// How many files the launcher finds, and whether the inputs were among them, when the first `denied` writes are refused
	// because another program holds the file. One write already repeats for 16 ms by itself (retry_publication).
	std::vector<std::string> published_after(unsigned denied)
	{
		std::vector<std::string> out;
		unsigned attempts = 0;
		background_writer<> writer([&](std::uint64_t, const std::string& text)
			{
				if (++attempts <= denied)
					return publication_result{false, true, "event_publish_failed"};
				out.push_back(text);
				return publication_result{true, false, nullptr};
			},
			std::chrono::seconds(60));
		check(writer.submit(1, "inputs", 0, "stream end") && writer.submit(2, "game_result"));
		// Not flush(): that is the end of a game, which cuts the patience short.
		while (writer.available() != 256 && !writer.error())
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		check(!writer.error());
		return out;
	}
} // namespace

PBD_TEST(PbdNumberedFiles, AFileHeldForAMomentNeverEndsTheWatchersStream)
{
	// Held longer (three refusals and more) the inputs already arrive. Two refusals must not cost what three do not.
	for (const unsigned denied : {0u, 1u, 2u, 3u, 4u})
		check(published_after(denied) == std::vector<std::string>{"inputs", "game_result"}, "the inputs reach the watchers");
}

PBD_TEST(PbdNumberedFiles, AHardFailureAfterADenialStillAllowsTheStreamEnd)
{
	using namespace std::chrono_literals;
	for (const bool sharing : {false, true})
	{
		drain_clock::time = {};
		std::vector<std::pair<std::uint64_t, std::string>> written;
		unsigned attempts = 0;
		background_writer<2, std::string, drain_clock> writer([&](std::uint64_t serial, const std::string& text)
			{
				if (++attempts <= 2)
					return publication_result{false, sharing};
				if (text == "inputs")
					return publication_result{false, false, "event_write_failed"};
				written.emplace_back(serial, text);
				return publication_result{true};
			},
			60s, false);
		check(writer.submit(1, "inputs", 0, "stream end") && writer.submit(2, "game_result"));
		check(written.empty() && attempts == 2);
		drain_clock::time += 10ms;
		check(writer.flush(2) && !writer.error());
		check((written == std::vector<std::pair<std::uint64_t, std::string>>{{1, "stream end"}, {2, "game_result"}}));
	}
}
