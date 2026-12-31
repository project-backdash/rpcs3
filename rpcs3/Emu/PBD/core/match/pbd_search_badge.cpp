#include "Emu/PBD/core/match/pbd_search_badge.h"
#include "Emu/PBD/core/game/pbd_game_profile.h"
#include "Emu/PBD/core/util/pbd_env_parse.h"
#include "Emu/PBD/core/util/pbd_small_file.h"

#include <algorithm>
#include <mutex>
#include <utility>

namespace pbd::search_badge
{
	namespace
	{
		// placing=<done>|<total>: done at most the total, a total of 1..10.
		std::optional<placing> parse_placing(std::string_view value) noexcept
		{
			const auto bar = value.find('|');
			std::uint32_t done = 0, total = 0;
			if (bar == std::string_view::npos || !pbd::env::parse_u32_decimal(value.substr(0, bar), done) ||
				!pbd::env::parse_u32_decimal(value.substr(bar + 1), total) || !total || total > pbd::game_profile::max_placement_sets || done > total)
				return {};
			return placing{done, total};
		}

		std::mutex mutex;
		search current;
	} // namespace

	parse_result parse(std::string_view text)
	{
		if (text.size() > max_file_bytes)
			return {{}, "file_too_large"};
		if (pbd::env::take_line(text) != "PBD-SEARCH-1")
			return {{}, "bad_header"};
		search out;
		bool generation = false, active = false, mode = false, started = false, placement = false;
		while (!text.empty())
		{
			const auto line = pbd::env::take_line(text);
			if (line.empty())
				continue;
			const auto eq = line.find('=');
			const auto key = line.substr(0, eq), value = eq == std::string_view::npos ? std::string_view{} : line.substr(eq + 1);
			bool good = false;
			if (key == "generation")
				good = !std::exchange(generation, true) && pbd::env::parse_unsigned(value, out.generation, UINT64_MAX, 10) && out.generation;
			else if (key == "active")
				good = !std::exchange(active, true) && (value == "0" || value == "1");
			else if (key == "mode")
				good = !std::exchange(mode, true) && (value == "ranked" || value == "quick");
			else if (key == "started")
				good = !std::exchange(started, true) && pbd::env::parse_unsigned(value, out.started_ms, UINT64_MAX, 10) && out.started_ms;
			else if (key == "placing")
				good = !std::exchange(placement, true) && (out.placement = parse_placing(value)).has_value();
			if (!good)
				return {{}, "bad_line"};
			if (key == "active")
				out.active = value == "1";
			if (key == "mode")
				out.mode = value == "ranked" ? search_mode::ranked : search_mode::quick;
		}
		if (!generation || !active)
			return {{}, "missing_required"};
		// A running search names its mode and start; an ended one names neither. Only a running Ranked search names a placement.
		if (out.active ? !(mode && started) : (mode || started))
			return {{}, "bad_search"};
		if (out.placement && !(out.active && out.mode == search_mode::ranked))
			return {{}, "bad_search"};
		return {out, {}};
	}

	parse_result read(const std::filesystem::path& path)
	{
		const auto text = pbd::small_file::read(path, max_file_bytes);
		return text.value ? parse(*text.value) : parse_result{{}, text.error};
	}

	std::string elapsed(std::uint64_t started_ms, std::uint64_t now_ms)
	{
		const std::uint64_t seconds = std::min<std::uint64_t>(now_ms > started_ms ? (now_ms - started_ms) / 1000 : 0, 99 * 60 + 59);
		const auto ss = seconds % 60;
		return std::to_string(seconds / 60) + (ss < 10 ? ":0" : ":") + std::to_string(ss);
	}

	void publish(const search& value)
	{
		std::lock_guard lock(mutex);
		current = value;
	}

	search load()
	{
		std::lock_guard lock(mutex);
		return current;
	}

	std::string poll(reader& from, std::chrono::steady_clock::time_point now)
	{
		if (from.file.empty() || now < from.next)
			return {};
		from.next = now + std::chrono::milliseconds(250);
		std::error_code ec;
		const auto written = std::filesystem::last_write_time(from.file, ec);
		if (!ec && from.written_valid && written == from.written && now < from.recheck)
			return {};
		from.recheck = now + std::chrono::seconds(1);
		auto parsed = read(from.file);
		if (!parsed.value)
		{
			// The launcher may be replacing the file at this moment.
			const bool fresh = parsed.error != "unavailable" && parsed.error != "read_failed" && parsed.error != from.last_error;
			from.last_error = parsed.error;
			return fresh ? parsed.error : std::string{};
		}
		from.written_valid = !ec;
		from.written = written;
		from.last_error.clear();
		if (parsed.value->generation > from.shown.generation)
			from.shown = *parsed.value;
		return {};
	}
} // namespace pbd::search_badge
