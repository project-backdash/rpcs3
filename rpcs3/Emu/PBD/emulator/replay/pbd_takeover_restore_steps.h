#pragma once

#include "Emu/PBD/emulator/replay/pbd_replay_session.h"
#include "Emu/PBD/emulator/rollback/pbd_checkpoint_restore.h"

#include <span>
#include <utility>
#include <vector>

namespace pbd::session_runtime
{
	struct takeover_restore_steps : replay_session
	{
		takeover_anchor& a;
		using refusal = pbd::replay_takeover::refusal;
		std::span<takeover_anchor* const> journals;
		pbd::replay_takeover::action action;
		pbd::replay_takeover::owner next;
		u32 from;
		ring_entry& entry;
		u64 requested_ns = 0, journal_bytes = 0, excluded = 0, restore_core_ns = 0;
		std::vector<std::pair<const takeover_anchor*, usz>> plan;
		checkpoint_restore_result restored{};
		session_clock::time_point restore_begin{};
		takeover_restore_steps(replay_session call, takeover_anchor& anchor, std::span<takeover_anchor* const> history,
			pbd::replay_takeover::action operation, pbd::replay_takeover::owner after, u32 at)
			: replay_session(call), a(anchor), journals(history), action(operation), next(after), from(at), entry(anchor.checkpoint) {}

		bool run();
		bool refuse(refusal reason);

		// The steps of undo_restore::restore_anchor, in its order.
		bool check_anchor();
		bool plan_journal();
		bool wait_restore_ready();
		bool restore_memory();
		bool restore_host_state();
		bool rewind_record_writer();
		bool discard_future_history();
		void resume_input_capture();
		void start_restore_bridge();
		// Leaves the reason to boundary::end_failed_restore, which ends the run.
		void stop_failed_restore();

	private:
		bool wait_until(const auto& predicate);
		bool apply_journal();
	};
} // namespace pbd::session_runtime
