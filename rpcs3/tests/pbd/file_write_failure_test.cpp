#include "pbd_test_directory.h"
#include "Utilities/File.h"

#include <fstream>

using pbd::test::check;

PBD_TEST(PbdFile, FailedDiagnosticWriteReturnsWithoutEndingTheSession)
{
	const pbd::test::temporary_directory directory;
	const auto path = (directory.path / "record.txt").string();
	{
		std::ofstream out(path);
		out << "retained";
	}
	{
		fs::file readonly(path, fs::read);
		check(readonly);
		// Access denied exercises the same failed WriteFile branch as a full volume without filling a drive.
		check(readonly.write_checked("lost", 4) == 0);
		fs::file missing;
		check(missing.write_checked("lost", 4) == 0);
		check(!missing.sync_checked());
	}
	std::ifstream input(path);
	std::string text;
	input >> text;
	input.close();
	check(text == "retained");
}

// A name that starts with U+FF04 is the emulator's own, not the game's; Loader/TAR.cpp leaves those files out of a savestate.
PBD_TEST(PbdFile, PendingFileNameHasTheHostMark)
{
	const std::string mark = "\xEF\xBC\x84";
	check(fs::generate_neighboring_path("data/config.yml", 0).starts_with("data/" + mark + "config.yml."));
}
