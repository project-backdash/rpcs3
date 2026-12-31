#include "Emu/PBD/core/rollback/pbd_correction_journal.h"

#include <cstdio>

namespace pbd::correction_journal
{
	namespace
	{
		constexpr std::array<const char*, 5> slow_write_names{"1", "5", "16.7", "50", "100"};
	} // namespace

	std::size_t format_summary_row(const totals& t, std::span<char, summary_row_capacity> out) noexcept
	{
		const auto n = [](std::uint64_t value)
		{
			return static_cast<unsigned long long>(value);
		};
		char* const text = out.data();
		const std::size_t capacity = out.size();
		std::size_t at = 0;
		bool complete = true;
		const auto append = [&](int length)
		{
			if (length < 0 || static_cast<std::size_t>(length) >= capacity - at)
				complete = false;
			else
				at += static_cast<std::size_t>(length);
		};
		append(std::snprintf(text, capacity,
			"{\"type\":\"correction_journal_end\",\"rows_written\":%llu,\"bytes_written\":%llu,\"rows_dropped\":%llu,\"bytes_dropped\":%llu",
			n(t.rows_written), n(t.bytes_written), n(t.rows_dropped), n(t.bytes_dropped)));
		for (std::size_t k = 0; k < kind_count; ++k)
			if (complete)
				append(std::snprintf(text + at, capacity - at, ",\"dropped_%s\":%llu", kind_names[k], n(t.dropped_by_kind[k])));
		if (complete)
			append(std::snprintf(text + at, capacity - at,
				",\"rows_unwritten\":%llu,\"queue_capacity_bytes\":%llu,\"queue_high_water_bytes\":%llu,\"owner_enqueue_max_ns\":%llu,\"worker_write_max_ns\":%llu,"
				"\"worker_writes_over_ms\":{",
				n(t.rows_unwritten), n(t.capacity), n(t.high_water), n(t.enqueue_max_ns), n(t.write_max_ns)));
		for (std::size_t i = 0; i < slow_write_ns.size(); ++i)
			if (complete)
				append(std::snprintf(text + at, capacity - at, "%s\"%s\":%llu", i ? "," : "", slow_write_names[i], n(t.slow_writes[i])));
		if (complete)
			append(std::snprintf(text + at, capacity - at, "},\"write_failed\":%s}\n", t.write_failed ? "true" : "false"));
		return complete ? at : 0;
	}

	std::string summary_row(const totals& t)
	{
		std::array<char, summary_row_capacity> text;
		return std::string(text.data(), format_summary_row(t, text));
	}

	std::uint64_t count_rows(const char* bytes, std::size_t size) noexcept
	{
		return static_cast<std::uint64_t>(std::count(bytes, bytes + size, '\n'));
	}
} // namespace pbd::correction_journal
