#pragma once

#include "Emu/PBD/core/rollback/pbd_correction_journal.h"
#include "Emu/PBD/core/rollback/pbd_correction_window.h"
#include "Emu/PBD/core/rollback/pbd_undo_restore.h"
#include "Emu/PBD/emulator/rollback/pbd_checkpoint_memory.h"
#include "Emu/PBD/emulator/session/pbd_session_samples.h"

#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

namespace pbd::session_runtime
{
	// Which restores re-read the restored pages and compare them with the checkpoint: a peer session checks none unless the
	// launcher asks for the first four; every other correction checks each one.
	enum class restore_check : u8
	{
		every,
		first_four,
		none,
	};

	// The time spent inside the session's callback while a correction's window is open, so that the window's wall time
	// splits into restore, session work and guest execution. Every callback of a replayed frame counts here, so the bodies stay
	// in the header.
	class callback_time
	{
	public:
		void enter() noexcept
		{
			m_from = session_clock::now();
		}
		// A restore starts inside a callback: the window's time counts from here.
		void restart(session_clock::time_point at) noexcept
		{
			*this = {};
			m_from = at;
		}
		void leave(u32 pc) noexcept
		{
			const u64 ns = since_entry();
			m_total_ns += ns;
			for (auto& e : m_by_address)
				if (e[0] == pc || !e[0])
				{
					e[0] = pc;
					e[1] += ns;
					e[2]++;
					break;
				}
		}
		// With the callback that is still running.
		u64 total_ns() const noexcept
		{
			return m_total_ns + since_entry();
		}
		// Of the callbacks that have ended: the address, its nanoseconds and its calls.
		const std::array<std::array<u64, 3>, 8>& by_address() const noexcept
		{
			return m_by_address;
		}

	private:
		u64 since_entry() const noexcept
		{
			return static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - m_from).count());
		}
		session_clock::time_point m_from{};
		u64 m_total_ns = 0;
		std::array<std::array<u64, 3>, 8> m_by_address{};
	};

	// What becomes of the picture of a frame that a correction runs again.
	enum class replayed_frames : u8
	{
		drawn,    // Like any other frame. Diagnostic builds.
		skipped,  // Flipped without its draw calls. Diagnostic builds.
		withheld, // Not shown: the restore marks for the renderer where these frames start (see pbd_replay_pacing.h).
	};

	// The undo journals that a correction walks back through and what it wrote from them. The storage stays from one
	// correction to the next, so a restore allocates nothing.
	struct undo_walk
	{
		pbd::undo_restore::plan plan;
		// Each page written back, the code address and link register of its first write, and the tick that saved it.
		std::vector<std::array<u32, 4>> written;
		// Each page that another thread wrote first, and the tick.
		std::vector<std::array<u32, 2>> foreign;
		u64 excluded = 0; // bytes that the declared exclusions left alone

		void reserve(usz pages)
		{
			plan.reserve(pages);
			written.reserve(pages);
			foreign.reserve(pages);
		}
		void clear() noexcept
		{
			plan.clear();
			written.clear();
			foreign.clear();
			excluded = 0;
		}
	};

	// In-place corrections: their window, their settings, and what the restore and the boundary that ends the window share.
	struct correction_state
	{
		// Corrections can happen in this run, so every tick keeps its checkpoint and undo journal.
		bool enabled = false;
		pbd::rollback::correction_window window;
		undo_walk undo;
		pbd::correction_journal::sink<> file;
		// Frame traces and host timing reuse the same text buffer.
		std::string row_text;
		// Creates tick-correction.jsonl (never over an existing one) and starts its writer.
		bool open_journal(const std::filesystem::path& directory);
		// The parked owner and the record writer can both ask for the final summary.
		std::atomic_flag summary_warned{};
		void finish_journal() noexcept;
		// What becomes of the frames that a correction runs again, and how many the renderer was told to withhold.
		replayed_frames frames = replayed_frames::drawn;
		u32 withhold_flagged = 0;
		restore_check check = restore_check::every;
		session_clock::time_point begin{}; // Restore start of the latest correction (for correction_wall_ns).
		u64 restore_ns = 0;                // This window's restore, paired with its elapsed time only when replay finishes.
		u64 audio_begin[3]{};              // cellAudio underruns / time advances / silence blocks at the restore start (cumulative).
		restore_locks locks;
		callback_time callbacks;
		// The marker of the latest restore, so that the window's end can tell when the renderer reached it.
		struct render_marker
		{
			u64 restore_steady_ns = 0;
			u32 slot = 0;
			bool published = false;
		} marker;
	};
} // namespace pbd::session_runtime
