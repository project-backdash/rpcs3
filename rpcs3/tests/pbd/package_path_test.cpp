#include "pbd_test.h"
#include "Crypto/package_path.h"
#include "Emu/Cell/lv2/split_filename.h"
#include "Crypto/package_install.h"

PBD_TEST(PbdPackagePath, APackagesFilesStayInItsFolder)
{
	using pbd::test::check;
	const std::string base = "parent/\xd8\xaa\xd8\xac\xd8\xb1\xd8\xa8\xd8\xa9\xe4\xb8\xad\xe6\x96\x87/game/";
	const auto directory = pkg_path::from_utf8(base).lexically_normal();
	const auto child = pkg_path::from_utf8(base + "USRDIR/EBOOT.BIN").lexically_normal();
	check(pkg_path::from_utf8(pkg_path::to_utf8(child)) == child, "Unicode path round trips");
	check(pkg_path::inside(directory, child), "ordinary entry remains inside");
	check(!pkg_path::inside(directory, pkg_path::from_utf8(base + "../other/file").lexically_normal()), "parent escape is rejected");
	check(!pkg_path::inside(directory, pkg_path::from_utf8(base + "../../games/file").lexically_normal()), "sibling prefix is rejected");
}

PBD_TEST(PbdPackagePath, AnInstallerCanFinishBeforeTheFirstProgressUpdate)
{
	struct disk
	{
		std::size_t space;
		std::size_t write_checked(const void*, std::size_t bytes) const
		{
			return std::min(bytes, space);
		}
	};
	disk output{0};
	pbd::test::check(!pkg_install::write_chunk(output, "data", 4), "first write failed");
	output.space = 3;
	pbd::test::check(!pkg_install::write_chunk(output, "data", 4), "short write failed");
	output.space = 4;
	pbd::test::check(pkg_install::write_chunk(output, "data", 4));
	pbd::test::check(!pkg_install::stop_polling(0, 2, false));
	pbd::test::check(pkg_install::stop_polling(0, 2, true), "failure or refusal before progress");
	pbd::test::check(pkg_install::stop_polling(2, 2, false), "join after last progress update");
}

PBD_TEST(PbdPackagePath, OnlyTheExactOutputLengthCanPublishAnEntry)
{
	for (const bool complete : {false, true})
	{
		unsigned chunks = complete ? 2 : 1;
		const auto read = [&] { return chunks ? (--chunks, 3u) : 0u; };
		pbd::test::check(pkg_install::copy_entry(6, read, [](auto)
							 {
								 return true;
							 }) == complete);
	}
}

PBD_TEST(PbdPackagePath, SplitEntriesKeepTheNameThatOpenAccepts)
{
	const auto missing = [](const auto&) { return false; };
	std::string name = "stage.66600.66600";
	pbd::test::check(split_file::listed_name(name, missing) && name == "stage.66600");
	name = "stage.66601";
	pbd::test::check(split_file::listed_name(name, missing) && name == "stage.66601");
	pbd::test::check(!split_file::listed_name(name, [](const auto& first) { return first == "stage.66600"; }));
}

PBD_TEST(PbdPackagePath, AnUnreadablePackageLeavesDiscoveryOpen)
{
	pkg_install::discovery scan;
	pbd::test::check(!scan.found(false, true) && scan.complete);
	pbd::test::check(!scan.found(false, false) && !scan.complete);
	pbd::test::check(scan.found(true, false) && !scan.complete);
}

PBD_TEST(PbdPackagePath, OnlyACompleteCheckedEntryCanReplaceAnInstalledFile)
{
	struct pending
	{
		bool installed, close_ok = false;
		unsigned commits = 0;
		bool commit(bool overwrite, bool checked)
		{
			++commits;
			pbd::test::check(overwrite == installed && checked);
			return close_ok;
		}
	};
	for (bool existing : {false, true})
	{
		pending output{existing};
		pbd::test::check(!pkg_install::publish(output, false, existing) && !output.commits);
		pbd::test::check(!pkg_install::publish(output, true, existing));
		output.close_ok = true;
		pbd::test::check(pkg_install::publish(output, true, existing) && output.commits == 2);
	}
}
