#include "Emu/PBD/core/session/pbd_atrac_failure.h"

#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_json.h"

#include <fstream>

namespace pbd::atrac_failure
{
	std::string hex(std::span<const std::uint8_t> bytes)
	{
		return pbd::json::lower_hex(bytes);
	}

	const char* phase(std::optional<std::uint32_t> scene)
	{
		if (!scene)
			return "unknown";
		if (pbd::supported_game::battle_scene(*scene))
			return "fight";
		if (*scene == pbd::supported_game::scene::mode_init || *scene == pbd::supported_game::scene::resource_load ||
			*scene == pbd::supported_game::scene::pre_vs_load || *scene == pbd::supported_game::scene::pre_battle_load)
			return "load";
		return "other";
	}

	std::string json(const ticket& t, const sample& s)
	{
		pbd::json::object_writer row;
		row
			.string("type", "atrac_failure")
			.integer("schema", s.packet_hex.empty() ? 3 : 2)
			.integer("record", t.ordinal)
			.integer("limit", record_limit)
			.integer("generation", t.generation)
			.integer("handle", t.handle)
			.integer("command", t.command)
			.integer("open_age_us", t.open_age_us)
			.integer("guest", s.guest)
			.integer("unit_length", s.unit_length)
			.integer("packet_length", s.packet_length)
			.integer("ats_bytes", s.ats_bytes)
			.integer("ffmpeg_error", s.ffmpeg_error)
			.integer("ps3_error", s.ps3_error)
			.integer("scene", s.scene)
			.string("phase", phase(s.scene))
			.integer("tick", s.tick)
			.integer("replay_pass", s.replay_pass)
			.integer("rate", s.rate)
			.integer("channels", s.channels)
			.integer("ffmpeg_version", s.ffmpeg_version);
		if (s.packet_hex.empty())
			return row.text();
		return row.boolean("packet_complete", s.packet_hex.size() / 2 == s.packet_length)
		    .string("sample_time", "after_send_error")
		    .string("packet_hex", s.packet_hex)
		    .text();
	}

	std::filesystem::path run_folder(const std::filesystem::path& pages, const std::filesystem::path& output,
		const std::filesystem::path& trace)
	{
		if (!pages.empty())
			return pages.is_absolute() && output.is_absolute() ? output : std::filesystem::path{};
		return trace.is_absolute() ? trace.parent_path() : std::filesystem::path{};
	}

	std::filesystem::path run_folder()
	{
		return run_folder(pbd::configuration::current().path("PBD_TICK_PROBE_PAGES"), pbd::configuration::current().local_path("PBD_TICK_PROBE_OUTPUT"),
			pbd::configuration::current().local_path("PBD_TICK_TRACE"));
	}

	write_result file_writer::append(std::uint64_t current, const std::filesystem::path& folder, const std::string& line) noexcept
	{
		try
		{
			std::lock_guard lock(mutex);
			if (!initialized || generation != current)
			{
				initialized = true;
				generation = current;
				failed = false;
			}
			if (failed || folder.empty())
				return write_result::skipped;
			try
			{
				std::ofstream out(folder / file_name, std::ios::binary | std::ios::app);
				out.write(line.data(), static_cast<std::streamsize>(line.size()));
				out.put('\n');
				out.close();
				if (out)
					return write_result::written;
			}
			catch (...)
			{
				// A line that could not be written (allocation or file error) is reported as a failed write below.
			}
			failed = true;
			return write_result::failed;
		}
		catch (...)
		{
			return write_result::failed;
		}
	}

	void recorder::select(std::uint64_t current)
	{
		if (!initialized || generation != current)
		{
			initialized = true;
			generation = current;
			opens = {};
			failures = {};
			count = 0;
			serial = 0;
		}
	}

	void recorder::open(std::uint64_t current, std::uint32_t handle, std::uint64_t now_us) noexcept
	{
		std::lock_guard lock(mutex);
		select(current);
		for (auto& item : opens)
			if (item.handle == handle)
			{
				item = {handle, now_us, ++serial};
				return;
			}
		for (auto& item : opens)
			if (!item.handle)
			{
				item = {handle, now_us, ++serial};
				return;
			}
	}

	void recorder::close(std::uint64_t current, std::uint32_t handle) noexcept
	{
		std::lock_guard lock(mutex);
		if (!initialized || generation != current)
			return;
		for (auto& item : opens)
			if (item.handle == handle)
				item = {};
	}

	std::optional<ticket> recorder::claim(std::uint64_t current, std::uint32_t handle, std::uint64_t command, std::uint64_t now_us)
	{
		std::lock_guard lock(mutex);
		select(current);
		if (count == record_limit)
			return std::nullopt;
		std::uint64_t open_serial = 0;
		std::optional<std::uint64_t> age;
		for (const auto& item : opens)
			if (item.handle == handle)
			{
				open_serial = item.serial;
				if (now_us >= item.time_us)
					age = now_us - item.time_us;
				break;
			}
		for (std::uint32_t i = 0; i < count; ++i)
			if (failures[i].handle == handle && failures[i].command == command && failures[i].serial == open_serial)
				return std::nullopt;
		failures[count++] = {handle, command, open_serial};
		return ticket{current, command, count, handle, age};
	}
} // namespace pbd::atrac_failure
