#include "util/types.hpp"
#include "util/endian.hpp"
#include "Utilities/File.h"
#include "../../Emu/System.h"
#include "../../Emu/savestate_utils.hpp"
#include "Emu/PBD/core/rollback/pbd_checkpoint_compatibility.h"
#include "Emu/PBD/emulator/game/pbd_spu_join.h"
#include "Emu/PBD/emulator/input/pbd_first_run_report.h"
#include "pbd_test.h"
#include "pbd_test_directory.h"
#include "Emu/PBD/core/util/pbd_env.h"

#include <array>
#include <span>
#include <vector>

namespace pbd::test
{
	// A save's header is written once the game has stopped. Other tests leave the emulator marked as running.
	struct stopped_emulator
	{
		const system_state before = Emu.m_state.exchange(system_state::stopped);

		stopped_emulator() = default;
		stopped_emulator(const stopped_emulator&) = delete;
		stopped_emulator& operator=(const stopped_emulator&) = delete;
		~stopped_emulator()
		{
			Emu.m_state = before;
		}
	};
} // namespace pbd::test

using pbd::checkpoint_compatibility::captured_version;
using pbd::test::check;

namespace
{
	bool loads(std::span<const captured_version> versions)
	{
		std::vector<version_entry> data;
		for (const auto& v : versions)
			data.push_back(version_entry{v.type, v.version});
		return is_savestate_version_compatible(data, false);
	}
} // namespace

// Setup redoes its captures only when the key changes, so a build that refuses the captures its key promises would leave
// every updated install unable to start the game.
PBD_TEST(PbdCheckpointVersions, BuildLoadsTheVersionsItsKeyPromises)
{
	check(loads(pbd::checkpoint_compatibility::captured_versions));
}

// Captures under the first key (made by the 0.62 builds on the older RPCS3 base) recorded these versions; this build
// refuses them, so it must not accept that key.
PBD_TEST(PbdCheckpointVersions, OlderBaseCapturesNeedANewKey)
{
	const captured_version first_key[] = {{0, 22}, {7, 1}, {8, 1}, {10, 3}, {13, 1}};
	check(!loads(first_key));
	check(!pbd::checkpoint_compatibility::accepts(
		"PBD_CHECKPOINT_COMPAT_V1_0000000000000000000000000000000000000000000000000000000000000001"));
}

// Captures under the second key were saved from a pad poll, wherever the main thread happened to be. Some hold it past
// the frame boundary, and a game started from one fails at its first frame. They cannot be told apart from the sound
// ones, so this build accepts none of them and setup makes every install's capture again, at the boundary.
PBD_TEST(PbdCheckpointVersions, CapturesSavedFromAPadPollNeedANewKey)
{
	check(!pbd::checkpoint_compatibility::accepts(
		"PBD_CHECKPOINT_COMPAT_V1_0000000000000000000000000000000000000000000000000000000000000002"));
	check(pbd::checkpoint_compatibility::accepts(pbd::checkpoint_compatibility::key));
}

// The same setup key covers existing installs and fresh captures that include pending SPU joins.
PBD_TEST(PbdCheckpointVersions, BothSpuGroupLayoutsLoadUnderTheCurrentKey)
{
	auto versions = std::to_array(pbd::checkpoint_compatibility::captured_versions);
	check(versions[2].type == 2 && versions[2].version == 1);
	check(loads(versions));
	versions[2].version = 2;
	check(loads(versions));
	versions[2].version = 0xffff;
	check(!loads(versions));
}

// The header is made in a separate pass. It must advertise the layout the group writer will actually use.
PBD_TEST(PbdCheckpointVersions, ANewSaveAdvertisesTheJoinField)
{
	const pbd::test::stopped_emulator stopped;
	read_used_savestate_versions(); // forgets what other tests used
	USING_SERIALIZATION_VERSION(spu);
	const auto written = read_used_savestate_versions();
	check(written.size() == 1 && written.front().type == 2 && written.front().version == 2);
	check(is_savestate_version_compatible(written, false));
}

// In version 1 the first thread flag follows exit_status immediately. Never consume that byte as a join.
PBD_TEST(PbdCheckpointVersions, AReleasedGroupHasNoJoinField)
{
	utils::serial ar;
	ar(u8{1}, u32{0x12345678});
	ar.set_reading_state();
	atomic_t<u32> cause{4};
	pbd::serialize_spu_join(ar, cause, 1);
	check(cause.load() == 0);
	check(ar.pop<u8>() == 1 && ar.pop<u32>() == 0x12345678);
}

PBD_TEST(PbdCheckpointVersions, PendingAndConsumedJoinsStayDistinctWithTheSameExitStatus)
{
	for (u32 cause : {1u, 2u, 4u, 0u})
	{
		utils::serial ar;
		atomic_t<u32> signal{cause};
		ar(s32{-7});
		pbd::serialize_spu_join(ar, signal, 2);
		ar(u8{1});

		ar.set_reading_state();
		check(ar.pop<s32>() == -7);
		atomic_t<u32> restored{0};
		pbd::serialize_spu_join(ar, restored, 2);
		check(restored.load() == cause);
		check(ar.pop<u8>() == 1 && ar.pos == ar.data.size());
	}
}

PBD_TEST(PbdCheckpointVersions, OnlyTheLoadedFileCanBeMarkedUsed)
{
	const pbd::test::temporary_directory directory;
	const auto folder = pbd::env::to_utf8(directory.path) + "/";
	const auto copy = folder + "copy.savestat";
	{
		fs::file state(copy, fs::write_new);
		check(state && state.write_checked("RPCS3SAV", 8) == 8);
	}
	check(used_savestate_path(folder).empty());
	check(used_savestate_path(copy) == folder + "used_copy.savestat");
	check(make_savestate_reader(copy));
	check(!is_savestate_compatible(copy));
}

PBD_TEST(PbdCheckpointVersions, AnExitedThreadKeepsItsNonzeroJoinStatus)
{
	struct channel
	{
		bool try_read(u32& status) const { status = 7; return true; }
	};
	atomic_t<u32> last{0};
	pbd::restore_spu_exit(channel{}, last);
	check(last.load() == 7);
}

PBD_TEST(PbdCheckpointVersions, ReaderUsesTheIdentifiedFileAcrossAReplacement)
{
	const pbd::test::temporary_directory directory;
	const auto path = pbd::env::to_utf8(directory.path / "select.savestat");
	const auto replace = [&](const char* bytes)
	{
		fs::pending_file next(path);
		check(next.file);
		check(next.file.write_checked(bytes, 8) == 8);
		check(next.commit(false, true));
	};
	replace("RPCS3SAV");
	fs::file identified(path, fs::read + fs::isfile);
	char header[8]{};
	check(identified && identified.read(header, 8) == 8);
	// Windows allows a shared-delete file to be renamed while open, but can refuse replacing it in place.
	check(fs::rename(path, path + ".previous", false));
	replace("replaced");
	check(!make_savestate_reader(path));
	check(make_savestate_reader(path, std::move(identified)));
}

PBD_TEST(PbdCheckpointVersions, SavedDiscDirectoriesUseTheGuestNameRules)
{
	check(valid_savestate_game_directory("BLUS12345"));
	check(!valid_savestate_game_directory("../"));
	check(!valid_savestate_game_directory(std::string("ABC\0XYZ", 7)));
	check(!valid_savestate_game_directory(std::string(33, 'A')));
}

PBD_TEST(PbdSetupCapture, RequiredReportMustCommitBeforeAValidCaptureMaySave)
{
	const pbd::test::temporary_directory directory;
	const auto path = directory.path / "verification.json";
	using pbd::first_run_report::publish;
	check(publish(path.c_str(), "{}", 1, true));
	check(!publish(path.c_str(), "{}", 2, false));
	const auto blocked = directory.path / "blocked";
	check(std::filesystem::create_directory(blocked));
	check(!publish(blocked.c_str(), "{}", 3, true), "the temporary file can open but cannot replace a directory");
	check(std::filesystem::is_directory(blocked));
}
