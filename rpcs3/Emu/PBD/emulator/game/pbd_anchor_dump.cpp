#include "stdafx.h"
#include "pbd_anchor_dump.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "pbd_memory_dump_native.h"
#include "Emu/Memory/vm.h"
#include "Emu/PBD/core/replay/pbd_replay_switches.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Utilities/File.h"

#include <chrono>
#include <filesystem>
#include <optional>

LOG_CHANNEL(pbd_anchor_log, "PBD Anchor snapshot");

namespace pbd::anchor_dump
{
#ifdef PBD_DIAGNOSTIC_BUILD
	namespace
	{
		namespace dump = pbd::memory_dump;

		// Enough for every game of a long set written by a live run and several replays into one folder.
		constexpr u32 max_dumps_per_game = 999;

		// The game's data block, then the 0x20000000 and 0x40000000 areas, where the guest maps the memory it allocates
		// while running.
		constexpr std::array<dump::range, 3> anchor_ranges{{{supported_game::data_block.begin, supported_game::data_block.end},
			{0x20000000, 0x30000000}, {0x40000000, 0x50000000}}};

		// Pastes one range and logs what it wrote. False when the snapshot could not be read or nothing was written.
		bool paste_range(const fs::file& in, const dump::page_index& pages, dump::range wanted, u32 game, const std::string& path)
		{
			const auto plan = dump::plan(pages, wanted);
			dump::paste_stats stats;
			stats.absent = plan.absent;
			std::array<u8, dump::page_size> pasted{}, held{};
			for (const auto& piece : plan.pieces)
			{
				if (in.read_at(piece.offset, pasted.data(), piece.size) != piece.size)
				{
					pbd_anchor_log.error("Anchor paste refused: %s could not be read at offset %u", path, piece.offset);
					return false;
				}
				if (!pbd::guest_memory::access(piece.address, held.data(), piece.size, false) ||
					!pbd::guest_memory::access(piece.address, pasted.data(), piece.size, true))
				{
					stats.unwritable += piece.size;
					continue;
				}
				stats.add(piece.address, {held.data(), piece.size}, {pasted.data(), piece.size});
			}
			const auto where = stats.changed ? fmt::format(", 0x%08x to 0x%08x", stats.first_change, stats.last_change) : std::string();
			const auto text = fmt::format("game %u, 0x%08x-0x%08x from %s: %u bytes written, %u of them changed%s; "
										  "%u bytes not in the snapshot, %u not writable",
				game, wanted.begin, wanted.end, path, stats.written, stats.changed, where, stats.absent, stats.unwritable);
			if (!stats.written)
			{
				pbd_anchor_log.error("Anchor paste refused, nothing written: %s", text);
				return false;
			}
			pbd_anchor_log.notice("Anchor paste: %s", text);
			return true;
		}

		// Pastes every range `text` requests; false when the request or the snapshot cannot be read or a range wrote nothing.
		bool paste_request(pbd::env::native_string_view text, u32 game)
		{
			const auto request = dump::parse_paste(text);
			if (!request)
			{
				pbd_anchor_log.error("PBD_TEST_ANCHOR_PASTE refused: expected <snapshot file>;<begin>-<end>[,<begin>-<end>...] in hex");
				return false;
			}
			const auto path = pbd::env::to_utf8(request->file);
			const fs::file in(path, fs::read + fs::isfile);
			const auto pages = in ? dump::read_index(in) : std::nullopt;
			if (!pages)
			{
				pbd_anchor_log.error("Anchor paste refused: %s is not a readable DRMD001 snapshot", path);
				return false;
			}
			pbd_anchor_log.notice("Anchor paste into game %u: %u ranges from %s (%u pages held)", game, request->ranges.size(),
				path, pages->size());
			for (const auto& wanted : request->ranges)
				if (!paste_range(in, *pages, wanted, game, path))
					return false;
			return true;
		}

		// PBD_TEST_ANCHOR_PASTE writes guest memory; everything it does sits behind this one read.
		bool paste(u32 game)
		{
			const auto* text = pbd::configuration::current().find_native("PBD_TEST_ANCHOR_PASTE");
			return !text || !*text || paste_request(text, game);
		}
	} // namespace
#endif

	void write([[maybe_unused]] u32 game, [[maybe_unused]] const char* side) noexcept
	{
#ifdef PBD_DIAGNOSTIC_BUILD
		try
		{
			const auto* folder = pbd::configuration::current().find_native("PBD_ANCHOR_DUMP");
			if (!folder || !*folder)
				return;
			const auto room = diagnostics::file::binary_room(*diagnostics::run_budget(folder));
			if (!dump::fits(anchor_ranges, room, [](u32 at) { return vm::check_addr(at, vm::page_readable); }))
			{
				pbd_anchor_log.warning("Anchor snapshot of %s game %u skipped: mapped pages exceed %u bytes available", side, game, room);
				return;
			}
			const auto started = std::chrono::steady_clock::now();
			for (u32 index = 1; index <= max_dumps_per_game; ++index)
			{
				const auto path = pbd::env::to_utf8(std::filesystem::path(folder) / fmt::format("anchor-%u-%u.bin", game, index));
				if (fs::is_file(path))
					continue;
				std::optional<u32> pages;
				if (pbd::diagnostic_output out(path, fs::write_new + fs::isfile); out)
					pages = dump::write_file(out, anchor_ranges);
				const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started);
				if (pages)
					pbd_anchor_log.notice("Anchor snapshot of %s game %u: %u pages written to %s in %u ms", side, game, *pages, path,
						static_cast<u64>(ms.count()));
				else
					pbd_anchor_log.warning("Anchor snapshot of %s game %u failed: %s could not be written", side, game, path);
				return;
			}
			pbd_anchor_log.warning("Anchor snapshot of %s game %u skipped: the folder already holds %u of its snapshots", side, game,
				max_dumps_per_game);
		}
		catch (...)
		{
			pbd_anchor_log.warning("Anchor snapshot of %s game %u failed", side, game);
		}
#endif
	}

	bool replay_anchor(u32 game) noexcept
	{
#ifdef PBD_DIAGNOSTIC_BUILD
		try
		{
			if (!paste(game))
				return false;
		}
		catch (...)
		{
			pbd_anchor_log.error("Anchor paste into game %u failed", game);
			return false;
		}
#endif
		write(game, "replay");
		return true;
	}

	bool replay_refuses_test_switches() noexcept
	{
		const char* name = replay_switches::first_refused([](std::string_view key)
			{
				return pbd::configuration::current().find(key);
			});
		if (!name)
			return false;
		pbd_anchor_log.error("Replay refused: %s is a test switch; a test replay also sets %s=1", name,
			replay_switches::opt_in.data());
		return true;
	}
} // namespace pbd::anchor_dump
