#include "pbd_test.h"
#include "pbd_test_directory.h"

#include "Emu/PBD/core/util/pbd_numbered_files.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

using pbd::test::check;
using namespace pbd::numbered_files;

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
		check(reader.poll(1).error == "unavailable");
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
	for (unsigned pause = 0; pause < 3; ++pause)
	{
		std::vector<std::uint64_t> published;
		{
			background_writer<4> writer([&](std::uint64_t serial, const std::string&)
				{
					published.push_back(serial);
					return publication_result{true, false, nullptr};
				});
			for (std::uint64_t serial = 1; serial <= 20; ++serial)
			{
				check(writer.submit(serial, "row") && writer.flush(serial));
				if (serial % 5 == 0)
					std::this_thread::sleep_for(std::chrono::milliseconds(pause));
			}
			check(published.size() == 20 && writer.submit(21, "last"));
		}
		check(published.size() == 21 && published.back() == 21, "the end publishes what is still queued");
	}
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

PBD_TEST(PbdNumberedFiles, TransientPublicationKeepsTheAppliedCommand)
{
	auto now = std::chrono::steady_clock::time_point{};
	unsigned attempts = 0, published = 0;
	const std::string pending = "same command_applied serial and payload";
	std::vector<std::string> writes;
	const auto result = retry_publication([&]() -> publication_result
		{
			++attempts;
			writes.push_back(pending);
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
	check(writes.size() == 2 && writes[0] == writes[1]);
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
			auto text = received.next(std::chrono::steady_clock::now());
			while (text.error == "unavailable" && std::chrono::steady_clock::now() < until)
			{
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
				text = received.next(std::chrono::steady_clock::now());
			}
			return text;
		};
		check(received.next(std::chrono::steady_clock::now()).error == "unavailable" && received.taken() == 0);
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

PBD_TEST(PbdNumberedFiles, AFileIsDeniedForASecondBeforeItCountsAsUnreadable)
{
	const pbd::test::temporary_directory folder;
	incoming_series received({folder.path, "note"}, false, 4);
	const std::chrono::steady_clock::time_point start{};
	// A folder under the file's name is denied to the reader on every system.
	check(std::filesystem::create_directory(folder.path / "note-1.json"));
	check(received.next(start).error == "unavailable" && received.next(start + std::chrono::milliseconds(999)).error == "unavailable");
	check(received.next(start + std::chrono::seconds(1)).error == "read_failed");
	check(std::filesystem::remove(folder.path / "note-1.json"));
	std::ofstream(folder.path / "note-1.json") << "five5";
	check(received.next(start + std::chrono::seconds(1)).error == "file_too_large");
	std::ofstream(folder.path / "note-1.json") << "four";
	check(received.next(start + std::chrono::seconds(1)).value == "four");
	received.take();
	check(std::filesystem::create_directory(folder.path / "note-2.json"));
	check(received.next(start + std::chrono::seconds(5)).error == "unavailable", "the next file has a second of its own");
}
