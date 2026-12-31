#include "pbd_test_directory.h"
#include "Crypto/package_install.h"
#include "Utilities/File.h"
#include "Emu/RSX/rsx_cache_file.h"
#include "Emu/VFS.h"
#include "Emu/Cell/Modules/cellSaveData.h"
#include "util/serialization_ext.hpp"
#include "rpcs3qt/pbd_screenshot.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/emulator/game/pbd_savedata.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>

using pbd::test::check;

PBD_TEST(PbdFile, FailedDiagnosticWriteReturnsWithoutEndingTheSession)
{
	const pbd::test::temporary_directory directory;
	const auto path = directory.path / u8"récord.txt";
	{
		std::ofstream out(path);
		out << "retained";
	}
	{
		fs::file readonly(pbd::env::to_utf8(path), fs::read);
		check(readonly);
		const std::uint8_t picture[]{1, 2};
		check(!pbd::screenshot::write(readonly, picture));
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

PBD_TEST(PbdFile, AFailedCheckedReadIsDistinctFromEndOfFile)
{
	const pbd::test::temporary_directory directory;
	const auto path = pbd::env::to_utf8(directory.path / "one-byte");
	char byte = 'x';
	{
		fs::file output(path, fs::write + fs::create + fs::excl);
		check(output && output.write_checked(&byte, 1) == 1);
		check(output.read_checked(&byte, 1) == umax, "read denied on a write-only handle");
	}
	fs::file input(path, fs::read);
	check(input && input.size_checked() == 1);
	check(input.read_checked(&byte, 1) == 1 && byte == 'x');
	check(input.read_checked(&byte, 1) == 0);
	check(fs::file{}.size_checked() == umax);
}

PBD_TEST(PbdFile, OnlyACompleteScreenshotReportsSuccess)
{
	struct disk
	{
		std::size_t available;
		bool closed = true;
		bool close_checked() const { return closed; }
		std::size_t write_checked(const void*, std::size_t size) const
		{
			return std::min(available, size);
		}
	} file{1};
	const std::uint8_t picture[]{1, 2};
	check(!pbd::screenshot::write(file, picture));
	file.available = 2;
	check(pbd::screenshot::write(file, picture));
	file.closed = false;
	check(!pbd::screenshot::write(file, picture));
	check(!pbd::screenshot::write(file, {}));
}

// A name that starts with U+FF04 is the emulator's own, not the game's; Loader/TAR.cpp leaves those files out of a savestate.
PBD_TEST(PbdFile, PendingFileNameHasTheHostMark)
{
	const std::string mark = "\xEF\xBC\x84";
	check(fs::generate_neighboring_path("data/config.yml", 0).starts_with("data/" + mark + "config.yml."));
}

namespace
{
	using pbd::savedata::result;

	struct game_save
	{
		pbd::test::temporary_directory root;
		const std::string base = pbd::env::to_utf8(root.path) + "/";
		const std::string live = base + "slot/";
		const std::string work = base + ".working_slot/";
		const std::string backup = base + ".backup_slot/";

		game_save()
		{
			check(pbd::savedata::create_slot(live, work, backup, fs::is_dir));
			check(stage(1));
		}

		bool stage(unsigned char generation, bool fail_second = false) const
		{
			const auto& path = generation == 1 ? live : work;
			for (const char* name : {"A", "B"})
			{
				fs::file out(path + name, fs::write_new);
				const unsigned char bytes[]{generation};
				if (fail_second && *name == 'B')
				{
					out.close();
					out = fs::file(path + name, fs::read);
				}
				if (!pbd::savedata::write(out, bytes))
					return false;
				check(!out);
			}
			return true;
		}

		void verify(const std::string& path, unsigned char generation) const
		{
			for (const char* name : {"A", "B"})
			{
				fs::file in(path + name);
				check(in && in.size() == 1);
				unsigned char byte = 0;
				check(in.read(&byte, 1) == 1 && byte == generation);
			}
		}

		static bool move(const std::string& from, const std::string& to)
		{
			return fs::rename(from, to, false);
		}
	};
} // namespace

PBD_TEST(PbdFile, SecondCallbackFailureDiscardsTheFirstChange)
{
	const game_save save;
	bool staged = false;
	const auto outcome = pbd::savedata::publish(false, save.live, save.work, save.backup, [&]
		{
			staged = true;
			fs::file first(save.work + "A", fs::write_new);
			const unsigned char bytes[]{2};
			return pbd::savedata::write(first, bytes);
		},
		save.move);
	save.verify(save.live, 1);
	check(outcome == result::unchanged && !staged);
}

PBD_TEST(PbdFile, FailedSecondWriteKeepsBothOriginalFilesAndAllowsTheNextSave)
{
	const game_save save;
	for (bool fail : {true, false})
	{
		const auto outcome = pbd::savedata::publish(true, save.live, save.work, save.backup, [&]
			{
				return save.stage(2, fail);
			},
			save.move);
		check(outcome == (fail ? result::failed : result::saved));
		save.verify(save.live, fail ? 1 : 2);
		check(!fs::is_dir(save.backup) && !fs::is_dir(save.work));
	}
}

PBD_TEST(PbdFile, AFailedDirectorySwitchRestoresThePreviousGeneration)
{
	const game_save save;
	const auto outcome = pbd::savedata::publish(true, save.live, save.work, save.backup, [&]
		{
			return save.stage(2);
		},
		[&](const auto& from, const auto& to)
		{
			return from != save.work && save.move(from, to);
		});
	save.verify(save.live, 1);
	check(outcome == result::failed && !fs::is_dir(save.backup));
}

PBD_TEST(PbdFile, AShortWriteOrLateDiskErrorCannotPublishAGameFile)
{
	struct disk
	{
		int failure;
		explicit operator bool() const
		{
			return true;
		}
		std::size_t write_checked(const void*, std::size_t size) const
		{
			return failure == 1 ? size - 1 : size;
		}
		bool sync_checked() const
		{
			return failure != 2;
		}
		bool close_checked() const
		{
			return failure != 3;
		}
	};
	const unsigned char data[]{1, 2};
	for (int failure : {0, 1, 2, 3})
	{
		disk file{failure};
		check(pbd::savedata::write(file, data) == (failure == 0));
	}
}

PBD_TEST(PbdFile, AFailedRestoreLeavesBothCompleteGenerationsForStartup)
{
	const game_save save;
	const auto stage = [&]
	{
		return save.stage(2);
	};
	const auto outcome = pbd::savedata::publish(true, save.live, save.work, save.backup, stage, [&](const auto& from, const auto& to)
		{
			return from == save.live && save.move(from, to);
		});
	check(outcome == result::backup);
	check(!pbd::savedata::create_slot(save.live, save.work, save.backup, fs::is_dir));
	check(!fs::is_dir(save.live));
	check(pbd::savedata::publish(true, save.live, save.work, save.backup, stage, save.move) == result::backup);
	save.verify(save.backup, 1);
	save.verify(save.work, 2);
	const auto unavailable = [](const std::string&)
	{
		fs::g_tls_error = fs::error::acces;
		return false;
	};
	check(!pbd::savedata::recover(save.live, save.work, unavailable));
	check(!pbd::savedata::create_slot(save.live, save.work, save.backup, unavailable));
	save.verify(save.backup, 1);
	save.verify(save.work, 2);
	check(pbd::savedata::recover(save.live, save.work, fs::is_dir));
	save.verify(save.live, 2);
	check(pbd::savedata::recover(save.live, save.work, fs::is_dir));
}

PBD_TEST(PbdFile, AnIncompletePreloadDoesNotReplaceTheSlot)
{
	const game_save save;
	save.verify(save.live, 1);
	struct listing final : fs::dir_base
	{
		bool first = true;
		std::string name = "A";
		u64 size = 1;
		bool read(fs::dir_entry& entry) override
		{
			if (!first)
			{
				incomplete = true;
				return false;
			}
			first = false;
			entry.name = name;
			entry.size = size;
			return true;
		}
		void rewind() override { first = true; }
	};
	unsigned loaded = 0;
	const auto load = [&](const fs::dir& entries)
	{
		return pbd::savedata::preload(save.live, entries, [](const auto&) { return true; },
			[&](const auto&, const auto& data) { check(data.size() == 1 && data[0] == 1); ++loaded; });
	};
	check(load(fs::dir(save.live)) && loaded == 2);
	check(!load(fs::dir{}));
	fs::dir partial;
	partial.reset(std::make_unique<listing>());
	const auto result = pbd::savedata::publish(load(partial), save.live, save.work, save.backup,
		[&] { return save.stage(2); }, save.move);
	check(result == pbd::savedata::result::unchanged && loaded == 3);
	for (const bool missing : {true, false})
	{
		auto entry = std::make_unique<listing>();
		entry->name = missing ? "gone" : "B";
		entry->size = 2;
		partial.reset(std::move(entry));
		check(!load(partial) && loaded == 3);
	}
	save.verify(save.live, 1);
}

#ifndef _WIN32
PBD_TEST(PbdFile, AnEntryMissedWhileClearingAFolderIsReported)
{
	const pbd::test::temporary_directory folder;
	const auto kept = folder.path / "gone";
	std::filesystem::create_symlink(folder.path / "nowhere", kept);
	// The listing cannot read what the link points to, so the entry stays behind.
	check(!fs::remove_all(folder.path.string(), false));
	std::filesystem::remove(kept);
	check(fs::remove_all(folder.path.string(), false));
}
#endif

PBD_TEST(PbdFile, CompressedSaveDrainsPastARefusedWrite)
{
	const game_save save;
	fs::file readonly(save.live + "A", fs::read);
	check(readonly);
	bool refused = false;
	// The compression pipeline uses thread_ctrl waits on the capture thread.
	named_thread capture("Save capture", [&]
	{
		utils::serial ar;
		ar.m_file_handler = make_compressed_zstd_serialization_file_handler(readonly);
		for (unsigned i = 0; i < 3; ++i)
		{
			ar.data.assign(4096, static_cast<u8>(i));
			ar.seek_end();
			ar.breathe(true);
		}
		ar.m_file_handler->finalize(ar);
		refused = !ar.m_file_handler->is_valid();
	});
	capture();
	check(refused);
	save.verify(save.live, 1);
}

PBD_TEST(PbdFile, ReadingOnlyAGzipHeaderReleasesTheStream)
{
	// One gzip member containing "hello". The version probe destroys its reader without finalizing.
	const u8 member[]{31,139,8,0,0,0,0,0,0,3,203,72,205,201,201,7,0,134,166,16,54,5,0,0,0};
	for (int i = 0; i < 3; ++i)
	{
		utils::serial ar;
		ar.set_reading_state();
		ar.m_file_handler = make_compressed_serialization_file_handler(fs::make_stream(std::vector<u8>(std::begin(member), std::end(member))));
		check(ar.try_read<u8>().second == 'h');
	}
}

PBD_TEST(PbdFile, MissingAndFailedDeletesKeepTheSlotList)
{
	std::vector<int> slots{1, 2};
	for (int index : {-1, 0, 1})
	{
		int calls = 0;
		check(!pbd::savedata::remove_selected(slots, index, [&](int) { ++calls; return false; }));
		check(calls == (index < 0 ? 0 : 1) && slots == std::vector<int>{1, 2});
	}
	check(pbd::savedata::remove_selected(slots, 0, [](int) { return true; }));
	check(slots == std::vector<int>{2});
}

PBD_TEST(PbdFile, SurrogateBytesRemainDistinctThroughNativeNames)
{
	for (const std::string name : {"\xed\x9f\xbf", "\xed\xa0\x80", "\xed\xbf\xbf", "\xee\x80\x80"})
	{
		const auto escaped = vfs::escape(name);
		const bool invalid = name == "\xed\xa0\x80" || name == "\xed\xbf\xbf";
		check((escaped != name) == invalid);
		check(vfs::unescape(pbd::env::to_utf8(pbd::env::from_utf8(escaped))) == name);
	}
}

PBD_TEST(PbdFile, AReadOnlyLoadCannotTurnIntoASave)
{
	using savedata_callback::blocked;
	check(!blocked(true, false, CELL_SAVEDATA_FILEOP_READ));
	check(blocked(true, true, CELL_SAVEDATA_FILEOP_READ));
	for (u32 op : {CELL_SAVEDATA_FILEOP_WRITE, CELL_SAVEDATA_FILEOP_WRITE_NOTRUNC, CELL_SAVEDATA_FILEOP_DELETE})
	{
		check(blocked(true, false, op));
		check(!blocked(false, false, op));
	}
}

PBD_TEST(PbdFile, DeletionReportsAccessErrorsAndAllowsAnotherAttempt)
{
	unsigned attempts = 0;
	const auto remove = [&] { return ++attempts == 2; };
	using savedata_callback::delete_result;
	check(delete_result(false, true, remove) == CELL_SAVEDATA_ERROR_NODATA);
	check(delete_result(false, false, remove) == CELL_SAVEDATA_ERROR_ACCESS_ERROR);
	check(!attempts);
	check(delete_result(true, false, remove) == CELL_SAVEDATA_ERROR_ACCESS_ERROR);
	check(delete_result(true, false, remove) == 0 && attempts == 2);
}

PBD_TEST(PbdFile, TwoPendingAlbumCopiesClaimDifferentNames)
{
	const pbd::test::temporary_directory directory;
	auto first = pbd::env::to_utf8(directory.path / "album.png");
	auto second = first;
	auto a = pbd::screenshot::open_png(first);
	auto b = pbd::screenshot::open_png(second);
	check(a && b && first != second);
	const std::uint8_t png[]{1, 2};
	check(pbd::screenshot::write(a, png) && pbd::screenshot::write(b, png));
}

PBD_TEST(PbdFile, ACacheWriteErrorDoesNotPublishThePartialEntry)
{
	const pbd::test::temporary_directory directory;
	const auto target = pbd::env::to_utf8(directory.path / "shader.bin");
	check(rsx::cache_file::store(target, "linked", 6));
	const auto temporary = fs::generate_neighboring_path(target, 0);
	fs::file readonly(temporary, fs::create + fs::read + fs::excl);
	check(readonly);
	check(!rsx::cache_file::publish(readonly, temporary, target, "replacement", 11));
	check(!fs::exists(temporary));
	check(fs::file(target).to_string() == "linked");
}

PBD_TEST(PbdFile, AColdReadOrShortProgramSkipsOneCacheEntry)
{
	const pbd::test::temporary_directory directory;
	const auto path = pbd::env::to_utf8(directory.path / "cached.vp");
	char program[16]{};
	check(rsx::cache_file::store(path, program, 15));
	check(!rsx::cache_file::program_size(path));
	check(!rsx::cache_file::read(fs::file(path), program, 16));
	check(rsx::cache_file::store(path, program, 16));
	check(rsx::cache_file::program_size(path) == 16);
	check(!rsx::cache_file::read(fs::file(path, fs::write), program, 16));
	check(rsx::cache_file::read(fs::file(path), program, 16));
}

PBD_TEST(PbdFile, ACacheEntryIsReadWithoutAskingTheOpenFileForItsSize)
{
	static bool size_asked;
	struct entry : fs::file_base
	{
		u64 left;
		explicit entry(u64 bytes) : left(bytes) {}
		bool trunc(u64) override
		{
			return false;
		}
		u64 read(void*, u64) override
		{
			return 0;
		}
		u64 read_at(u64, void*, u64) override
		{
			return 0;
		}
		u64 write(const void*, u64) override
		{
			return 0;
		}
		u64 seek(s64, fs::seek_mode) override
		{
			return 0;
		}
		u64 read_checked(void* bytes, u64 count) override
		{
			const auto take = std::min(count, left);
			std::memset(bytes, 7, take);
			left -= take;
			return take;
		}
		u64 size() override
		{
			size_asked = true;
			return 0;
		}
	};
	size_asked = false;
	char record[16]{};
	check(rsx::cache_file::read(fs::file(std::make_unique<entry>(16)), record, 16) && record[15] == 7);
	check(!rsx::cache_file::read(fs::file(std::make_unique<entry>(15)), record, 16), "a short record is skipped");
	check(!size_asked);
}

PBD_TEST(PbdFile, AFolderThatStopsAnsweringLeavesDiscoveryOpen)
{
	struct folder : fs::dir_base
	{
		unsigned left = 2;
		bool fails;
		explicit folder(bool fail) : fails(fail) {}
		bool read(fs::dir_entry& out) override
		{
			if (!left)
			{
				incomplete = fails;
				return false;
			}
			out.name = "PKG0" + std::to_string(left--);
			return true;
		}
		void rewind() override {}
	};
	for (const bool fails : {false, true})
	{
		fs::dir entries;
		entries.reset(std::make_unique<folder>(fails));
		pkg_install::discovery scan;
		unsigned found = 0;
		for (auto&& entry : entries)
			found += entry.name.starts_with("PKG");
		scan.listed(entries);
		pbd::test::check(found == 2 && scan.complete == !fails);
	}
	pkg_install::discovery unopened;
	unopened.listed(fs::dir{});
	pbd::test::check(!unopened.complete);
}
