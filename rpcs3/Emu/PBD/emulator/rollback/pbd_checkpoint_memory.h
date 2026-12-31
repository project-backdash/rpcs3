#pragma once

#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/rollback/pbd_checkpoint_write_plan.h"
#include "Emu/PBD/core/rollback/pbd_undo_restore.h"

#include <span>
#include <string>
#include <utility>
#include <vector>

class ppu_thread;

namespace pbd::session_runtime
{
	// Copies these pages of the game into `out`, one after the other. False when one cannot be read.
	bool read_pages(const std::vector<u32>& pages, std::vector<u8>& out) noexcept;

	class checkpoint_memory_writer
	{
		pbd::checkpoint_memory::write_plan policy;
		static bool write_guest(u32 address, std::span<const u8> bytes) noexcept
		{
			return pbd::guest_memory::access(address, const_cast<u8*>(bytes.data()), static_cast<u32>(bytes.size()), true);
		}

	public:
		void build(const std::vector<u32>& pages, std::vector<std::pair<u64, u64>> exclusions = {})
		{
			policy.build(pages, std::move(exclusions));
		}
		bool write_pages_except(const std::vector<u32>& pages, std::vector<u8>& image, u64& written) noexcept
		{
			return policy.write_pages_except(pages, image, written, write_guest);
		}
		bool write_page_except_ranges(u32 page, const u8* image, u64& excluded) noexcept
		{
			return policy.write_page_except_ranges(page, image, excluded, write_guest);
		}

		// The diagnostic identity restore also writes the voice page; it uses the same lease as live correction.
		bool write_pages_voice_guarded(ppu_thread& ppu, const std::vector<u32>& pages, std::vector<u8>& image, u64& written) noexcept;

		// Non-excluded differing bytes; first 4,096 spans as [address,length].
		std::string byte_differences(const std::vector<u32>& pages, const std::vector<u8>& a, const std::vector<u8>& b, u64& count, u64& excluded_count, bool list = true) noexcept;
	};

	// A restore first waits until the game's lightweight mutexes (game_address::lwmutexes) and this kernel mutex are free, so
	// that no other thread is halfway through a change of the data they guard. The kernel mutex belongs to the condition
	// variable with which the main thread wakes the draw thread. Its id follows from the order in which the game creates its
	// objects, which is the same at every start.
	inline constexpr u32 draw_signal_mutex_id = 0x85006d00;

	// The snapshot has room for each lightweight mutex and the one kernel mutex.
	using restore_locks = pbd::undo_restore::lock_wait<game_address::lwmutexes.size() + 1>;

	// Which of these locks are busy: address or id, owner, waiter. A lock that cannot be read has neither owner nor waiter.
	// lwmutex blocks are never restored, so their words are the truth.
	restore_locks::sample busy_guest_locks() noexcept;
	inline bool guest_locks_free() noexcept
	{
		return !busy_guest_locks().count;
	}
} // namespace pbd::session_runtime
