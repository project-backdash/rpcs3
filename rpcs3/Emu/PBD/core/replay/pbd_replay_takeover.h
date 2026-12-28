#pragma once

#include <cstdint>

namespace pbd::replay_takeover
{
	enum class phase : std::uint32_t
	{
		watching = 0,
		armed = 1,
		controlling = 2,
		end_prompt = 3
	};

	// Who goes on from a restored moment. The records write the number as "side".
	enum class owner : std::uint32_t
	{
		recording = 0,
		left = 1,  // the player, as the left fighter
		right = 2, // the player, as the right fighter
		practice = 3
	};

	// What a restore of a moment held in memory is for.
	enum class action
	{
		again,            // Retry: the take starts over
		back,             // the take ends and the recording plays on from where it began
		rewind,           // an earlier moment of the replay
		practice_restart, // Practice's remembered moment
	};

	constexpr const char* name(action what) noexcept
	{
		switch (what)
		{
		case action::again: return "again";
		case action::back: return "return";
		case action::rewind: return "rewind";
		case action::practice_restart: return "practice_restart";
		}
		return "";
	}

	// Why a moment was not captured or not restored.
	enum class refusal
	{
		none,
		anchor_allocation_failed,
		anchor_read_failed,
		checkpoint_decode_failed,
		rolling_anchor_metadata_unavailable,
		anchor_missing,
		direct_replay_cursor_unavailable,
		scene_unreadable,
		session_changed,
		battle_clock_changed,
		mapping_changed,
		lifecycle_syscall,
		generator_epoch_changed,
		journal_full,
		journal_page_unmapped,
		journal_plan_allocation_failed,
		writer_busy,
		render_busy,
		guest_locks_busy,
		voice_restore_refused,
		voice_history_changed,
		restore_write_failed,
		static_readback_failed,
		direct_replay_cursor_restore_failed,
		frame_start_write_failed,
		writer_rewind_timeout,
		rolling_branch_refused,
	};

	// The name the records and the end of a run give it.
	constexpr const char* name(refusal why) noexcept
	{
		switch (why)
		{
		case refusal::none: return "";
		case refusal::anchor_allocation_failed: return "anchor_allocation_failed";
		case refusal::anchor_read_failed: return "anchor_read_failed";
		case refusal::checkpoint_decode_failed: return "checkpoint_decode_failed";
		case refusal::rolling_anchor_metadata_unavailable: return "rolling_anchor_metadata_unavailable";
		case refusal::anchor_missing: return "anchor_missing";
		case refusal::direct_replay_cursor_unavailable: return "direct_replay_cursor_unavailable";
		case refusal::scene_unreadable: return "scene_unreadable";
		case refusal::session_changed: return "session_changed";
		case refusal::battle_clock_changed: return "battle_clock_changed";
		case refusal::mapping_changed: return "mapping_changed";
		case refusal::lifecycle_syscall: return "lifecycle_syscall";
		case refusal::generator_epoch_changed: return "generator_epoch_changed";
		case refusal::journal_full: return "journal_full";
		case refusal::journal_page_unmapped: return "journal_page_unmapped";
		case refusal::journal_plan_allocation_failed: return "journal_plan_allocation_failed";
		case refusal::writer_busy: return "writer_busy";
		case refusal::render_busy: return "render_busy";
		case refusal::guest_locks_busy: return "guest_locks_busy";
		case refusal::voice_restore_refused: return "voice_restore_refused";
		case refusal::voice_history_changed: return "voice_history_changed";
		case refusal::restore_write_failed: return "restore_write_failed";
		case refusal::static_readback_failed: return "static_readback_failed";
		case refusal::direct_replay_cursor_restore_failed: return "direct_replay_cursor_restore_failed";
		case refusal::frame_start_write_failed: return "frame_start_write_failed";
		case refusal::writer_rewind_timeout: return "writer_rewind_timeout";
		case refusal::rolling_branch_refused: return "rolling_branch_refused";
		}
		return "";
	}

	// Whether this PC only took too long to come to rest, or was short of memory for the plan, before anything was touched:
	// the same restore can work a moment later.
	constexpr bool may_pass(refusal why) noexcept
	{
		return why == refusal::writer_busy || why == refusal::render_busy || why == refusal::guest_locks_busy ||
		       why == refusal::journal_plan_allocation_failed;
	}

	// Whether the refusal lies in the checkpoint itself, before the game was touched: something the restore cannot take back
	// has happened since the checkpoint, or its journal is incomplete. A later checkpoint can still be good.
	constexpr bool later_checkpoint_may_do(refusal why) noexcept
	{
		switch (why)
		{
		case refusal::session_changed:
		case refusal::battle_clock_changed:
		case refusal::mapping_changed:
		case refusal::lifecycle_syscall:
		case refusal::generator_epoch_changed:
		case refusal::journal_full:
		case refusal::journal_page_unmapped:
		case refusal::direct_replay_cursor_unavailable:
		case refusal::voice_history_changed:
			return true;
		default:
			return false;
		}
	}
} // namespace pbd::replay_takeover
