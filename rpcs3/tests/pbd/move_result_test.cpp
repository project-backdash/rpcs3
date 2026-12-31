#include "failing_allocations.h"
#include "pbd_test.h"
#include "pbd_test_directory.h"

#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/emulator/game/pbd_move_observer.h"
#include "Utilities/File.h"
#include "Utilities/StrFmt.h"
#include "util/logs.hpp"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using pbd::test::check;

LOG_CHANNEL(pbd_test_log, "PBD_TEST");

PBD_TEST(PbdMoveResult, AReaderOfAnEarlierResultNeverSeesTheNextOneHalfWritten)
{
	const pbd::test::temporary_directory folder;
	const auto result = folder.path / "set.rows.result.json", reader = folder.path / "reader.json";
	const auto text = [](const std::filesystem::path& file)
	{
		std::ifstream in(file, std::ios::binary);
		return std::string(std::istreambuf_iterator<char>(in), {});
	};
	const auto path = pbd::env::to_utf8(result);
	const std::string first = "{\"records\":3,\"confirmed\":4,\"failed\":false,\"closed\":false}\n";
	check(pbd::move_observer::write_result(path, {3, 4, false, false}) && text(result) == first);
	// A second name for the first result: it follows every change made to that file in place.
	std::filesystem::create_hard_link(result, reader);
	check(pbd::move_observer::write_result(path, {9, 10, true, true}));
	check(text(reader) == first, "the result was written over a file that may be open for reading");
	check(text(result) == "{\"records\":9,\"confirmed\":10,\"failed\":true,\"closed\":true}\n");
	check(std::distance(std::filesystem::directory_iterator(folder.path), std::filesystem::directory_iterator{}) == 2, "a temporary file stayed behind");
}

// Optional work builds its text with the formatter. Its catch has to see a failure, or the failure ends the process.
PBD_TEST(PbdFormatter, AStringThatCannotGrowReachesTheCallersCatch)
{
	const std::string name(64, 'n');
	bool caught = false;
	try
	{
		const pbd::test::failing_allocations short_of_memory;
		caught = fmt::format("game-%s.partial.jsonl", name).empty();
	}
	catch (const std::bad_alloc&)
	{
		caught = true;
	}
	check(caught);
}

// The temporary name is formatted before the file is opened. A writer that cannot build it is told so.
PBD_TEST(PbdPendingFile, APathThatCannotBeBuiltReachesTheCallersCatch)
{
	const pbd::test::temporary_directory folder;
	const auto path = pbd::env::to_utf8(folder.path / "set.rows.result.json");
	bool caught = false;
	try
	{
		const pbd::test::failing_allocations short_of_memory;
		const fs::pending_file out(path);
		caught = !out.file;
	}
	catch (const std::bad_alloc&)
	{
		caught = true;
	}
	check(caught);
}

PBD_TEST(PbdFormatter, ALogLineThatCannotBeBuiltIsLost)
{
	const std::string name(1u << 20, 'n'); // more than the thread's log buffer has grown to
	bool escaped = false;
	try
	{
		const pbd::test::failing_allocations short_of_memory;
		pbd_test_log.error("Recording %s stopped", name);
	}
	catch (const std::bad_alloc&)
	{
		escaped = true;
	}
	check(!escaped);
}
