#pragma once

#include "Emu/PBD/core/rollback/pbd_undo_restore.h"

#include "Emu/PBD/emulator/rollback/pbd_callback_presence.h"
#include "Emu/PBD/emulator/rollback/pbd_tick_history.h"
#include "Emu/PBD/emulator/session/pbd_diagnostic_output.h"
#include "Emu/PBD/core/peer/pbd_peer_recovery.h"
#include "Emu/PBD/core/session/pbd_foreign_writes.h"
#include "Emu/PBD/core/session/pbd_freeze_probe.h"
#include "Emu/PBD/core/session/pbd_session_health.h"
#include "Emu/PBD/core/session/pbd_stop_request.h"
#include "Emu/PBD/core/session/pbd_diagnostic_slot.h"
#include "Emu/PBD/core/rollback/pbd_update_script.h"
#include "Emu/PBD/core/replay/pbd_replay_pacing.h"

#include <functional>
#include <thread>
#include <vector>

namespace pbd::session_runtime
{
	// The writer thread: it writes the published rows, the health rows and, when the game stops, the freeze record.
	struct record_writer
	{
		// What the writer thread may read of the session, grouped by when each value may be read. Nothing here lets it change a
		// checkpoint, the transport, Practice or the replay controls.
		struct source
		{
			// Copied when the writer starts; the setup fixed them before that.
			struct settings_copy
			{
				bool session_enabled = false, quiet = false, tick = false, optional_trace = false, trace_missing = false;
				u32 menu_hash_mask = 0;
				u32 end_index = 0; // the boundary a replay ends at; 0 = none
				const std::filesystem::path& directory; // Fixed by the engine until this writer has joined.
				session_clock::time_point origin;
			} settings;
			// Shared with running threads, and readable at any time: atomics, and types with a lock or a queue of their own.
			struct shared_view
			{
				std::atomic<u32>& written_through;
				std::atomic<u32>& reason;
				const callback_presence& callback;
				const std::atomic<u64>& peer_heard_us; // the fail-stop receiver's last valid input from the other PC; 0 while it watches none
				pbd::stop_request::session_file& stop_file;
				const pbd::foreign_writes::counter& foreign_writes;
				const pbd::peer_recovery::state& network;
				pbd::diagnostic_slot<pbd::session_runtime::boundary_diagnostic>& diagnostic;
				const pbd::replay_pacing::channel& pacing;
				pbd::session_runtime::trace_buffer* trace;
			} shared;
			// The owner thread's rows. They are read when used, not copied at startup: a held replay game bound to a live set makes
			// its history continuous and rolling at its first boundary, after the writer starts and before any row is published.
			// The inputs do not change after the setup.
			const tick_rows& rows;
			// A restore that takes published rows back. The owner fills the plain values and the history's Practice prefix, raises
			// `request` and waits, so they may be read from a new `request` until `ack` names it.
			struct rewind_view
			{
				pbd::undo_restore::writer_pause& pause;
				const std::atomic<u32>& request;
				std::atomic<u32>& ack;
				const u32& to;
				const u32& from;
				const u32& pass;
				const u64& ns;
				const u32& pages;
				const rewind_action_name& action;
			} rewind;
			// Plain owner state, readable only at the end, like the row the owner did not finish: `reason` is set and the owner
			// has left its callback.
			struct ending_view
			{
				const bool& update_active;
				const bool& taken;
			} ending;
			// The writer's own files. The setup opened them and wrote their headers; no other thread uses them after that.
			struct output_files
			{
				pbd::diagnostic_output& updates;
				pbd::diagnostic_output& ticks;
			} files;

			// The owner copies the battle flag at publication. A rolling history can reuse the slot during this read.
			bool published_battle() const noexcept
			{
				return settings.session_enabled && rows.published_battle.load(std::memory_order_acquire);
			}
			u64 now_ns() const noexcept
			{
				return static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(session_clock::now() - settings.origin).count());
			}
		} data;
		std::function<void()> fail_output;
		// Only a final drain may read the owner's unfinished match.
		std::function<void(bool ending)> drain_summaries;
		// Tells the other PC. It comes before every record of the end: the host may end the process once it reads one.
		std::function<void(u32)> announce_end;
		std::function<void(u32)> publish_end;
		// Asks the host to end a stalled game (game_stall_timeout); true once a stop record exists, whichever watch wrote it.
		std::function<bool(u64, const std::function<bool()>&)> stall_stop;
		std::function<std::optional<pbd::peer_recovery::status>(const pbd::peer_recovery::state&)> capture_health = &pbd::peer_recovery::state::try_get;
		u32 written = 0;
		u64 completed = 0, injected_total = 0;
		pbd::diagnostic_output health;
		pbd::diagnostic_output health_snapshot;
		u64 health_sequence = 0, health_next_ns = 0;
		u64 health_network_sequence = ~u64{0};
		pbd::session_health::activity health_activity;
		pbd::session_health::quiet_clock freeze_quiet, stall_quiet;
		pbd::freeze_probe::stall_records freeze_stalls;
		// freeze-probe.txt: the first stall creates it and each later stall appends its own record.
		pbd::diagnostics::file freeze_file;
		bool output_bad = false, tick_failed = false, stall_stopped = false;
		bool health_network_lock_busy = false;
		pbd::session_runtime::boundary_diagnostic last_diagnostic{};
		u64 diagnostic_next_ns = 0, stop_next_ns = 0;

		// The launcher ends the process 2 s after it wrote the file, so the session must learn of it long before that.
		void look_for_stop() noexcept;
		// What the stall watch judges, read now; the caller supplies both clocks.
		pbd::session_health::stall_facts look_at_stall(u64 now_ns, u64 now_us);
		// Ends a game stalled at this time.
		void check_stall(u64 now_ns, u64 now_us);
		using watch_launcher = std::function<std::jthread(std::function<void(std::stop_token)>)>;
		void run(const std::function<void()>& wait_for_watch = []
				 {
					 std::this_thread::sleep_for(std::chrono::milliseconds(5));
				 },
			const watch_launcher& launch = {});
		bool write_row(u32 index, const char* partial_reason, const pbd::session_runtime::trace_snapshot* captured = nullptr);

	private:
		void refresh_diagnostic();
		bool observe_quiet(pbd::session_health::quiet_clock& clock, u64 now_ns) const;
		void watch_step();
		bool disposable() const noexcept;
		bool allow_tick_failure();
		bool write_tick_row(u32 index, const update_sample& row, const char* partial_reason, bool battle, const tick_sample* captured = nullptr);
		bool rewind_rows(u32 rewind_request);
		bool write_end(u32 reason);
		// observe_health() writes the health rows and, after a stall, the freeze record.
		void observe_health(bool opening = false) noexcept;
		// A steady clock stamp on the session's axis (data.now_ns); 0 for none or before the session began.
		u64 session_ns(u64 steady_ns) const;
		void dump_freeze(u64 now_ns, u64 last);
	};
} // namespace pbd::session_runtime
