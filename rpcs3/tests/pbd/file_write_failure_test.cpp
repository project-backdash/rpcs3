#include "pbd_test.h"
#include "Utilities/File.h"

#include <chrono>
#include <filesystem>
#include <fstream>

using pbd::test::check;

PBD_TEST(PbdFile, FailedDiagnosticWriteReturnsWithoutEndingTheSession)
{
	const auto root = std::filesystem::temp_directory_path() / ("pbd-write-failure-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	std::filesystem::create_directory(root);
	const auto path = (root / "record.txt").string();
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
	std::filesystem::remove_all(root);
}
