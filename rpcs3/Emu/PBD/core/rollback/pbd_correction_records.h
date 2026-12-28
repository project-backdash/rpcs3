#pragma once

#include "Emu/PBD/core/rollback/pbd_correction_buffer.h"

#include <array>
#include <charconv>
#include <cstdint>
#include <span>
#include <string>

namespace pbd::correction_journal
{
	// A correction ends at the first live boundary after replay. The next window can reuse the marker slot as soon as the
	// game has copied these values.
	struct window_record
	{
		std::uint32_t boundary;
		bool replay_vblank, replay_skip_draws, withhold_exact;
		std::uint64_t wall_ns, granted, posted, skipped, hook_ns;
		std::uint32_t pending, flagged, estimated;
		std::array<std::array<std::uint64_t, 3>, 8> hooks;
		std::uint32_t absorbed, redelivered, dropped, resets;
		std::uint64_t underruns_begin, underruns, advances_begin, advances, silence_begin, silence;
		std::uint32_t cid;
		std::int32_t marker;
		bool marker_hit;
		std::uint32_t lag_frames, hit_replayed;
		std::int32_t hit_after_us;
		std::uint64_t ended, skipped_end, waits, passed, at_risk, expired;
		std::uint32_t parked, foreign, endpoint_changes;
	};

	template <typename T, std::size_t N>
	void append_row(std::string& text, const std::array<T, N>& numbers)
	{
		if (text.size() > 1)
			text += ',';
		text += '[';
		for (const auto value : numbers)
		{
			if (text.back() != '[')
				text += ',';
			char digits[24];
			text.append(digits, std::to_chars(digits, digits + sizeof(digits), value).ptr);
		}
		text += ']';
	}

	std::string window_line(const window_record& row);

	// Every page a session protected at once, by index (address / 4096) in rising order: their number, and how many of them lie
	// in each MiB as [address, pages].
	std::string arm_line(std::span<const std::uint32_t> pages);

	// A change of the guest's mappings while write faults are captured. It lifts the protection of the pages, and `armed`
	// of them are protected again.
	struct remap_record
	{
		std::uint32_t tick, address, size, armed;
		bool writable;
	};

	std::string remap_line(const remap_record& row);

	struct restore_record
	{
		std::uint32_t at, depth, predicted;
		bool locks_free, locks_forced;
		std::uint64_t locks_wait_ns, suspend_ns, written;
		bool readback_ok;
		std::uint64_t differing, excluded, restore_ns, rewind_ns, readback_ns, rearm_ns;
		bool checked;
		std::uint32_t exclusion_ranges;
		std::uint64_t applied, available, duplicates, undo_excluded, saves, overflows;
		std::uint32_t published;
		std::uint64_t captures, foreign, foreign_pages, shared, armed, capture_ns, arm_ns, arm_calls, remaps;
		bool remapped; // the memory map changed after the checkpoint this correction goes back to
		std::uint32_t cid;
		std::int32_t marker;
		std::uint64_t ended, skipped;
		std::uint32_t parked, get, put;
	};

	// The lists a restore record carries. A restore can cover thousands of pages, so only the entries it has are copied.
	struct restore_details
	{
		const char* reason;
		const char* suspend_skipped;
		std::span<const std::array<std::uint32_t, 3>> busy;
		std::string_view spans;
		std::span<const std::array<std::uint32_t, 4>> undo;
		std::span<const std::array<std::uint32_t, 2>> foreign;
	};

	template <std::size_t N>
	std::string_view row_bytes(std::span<const std::array<std::uint32_t, N>> rows) noexcept
	{
		if (rows.empty())
			return {};
		return {reinterpret_cast<const char*>(rows.data()), rows.size_bytes()};
	}

	struct restore_lengths
	{
		bool has_reason, skipped;
		std::size_t reason, suspend, busy, spans, undo, foreign;
	};

	// Reads the parts in the order sink::write() queued them.
	std::string restore_line(record_view record);
} // namespace pbd::correction_journal
