#include "Emu/PBD/core/session/pbd_session_health.h"

#include "Emu/PBD/core/util/pbd_fnv1a.h"

namespace pbd::session_health
{
	namespace
	{
		constexpr std::uint64_t stall_ns = 10'000'000'000;

		// While the renderer builds shaders the game waits on it; no quiet stretch outlasts this bound, so this PC ends the
		// set before the other PC's 90 s lease.
		constexpr std::uint64_t building_stall_ns = 60'000'000'000;
	} // namespace

	std::string_view activity::observe(std::uint32_t through, std::uint64_t now, bool battle, bool paused, bool recovering) noexcept
	{
		if (!seen || through != published)
		{
			seen = true;
			published = through;
			advanced_ns = now;
		}
		if (recovering)
			return "waiting";
		if (paused)
		{
			advanced_ns = now;
			return "paused";
		}
		if (!battle)
			return "loading";
		// A callback can be sampled while executing normally or waiting for the next input. Its occupancy is not a fault.
		return now >= advanced_ns && now - advanced_ns >= 1'000'000'000 ? "waiting" : "running";
	}

	void quiet_clock::observe(bool paused, bool parked, bool menu, std::uint64_t now) noexcept
	{
		if (paused || parked || menu)
			m_held = true;
		else if (m_held)
		{
			m_held = false;
			m_from = now;
		}
	}

	bool stalled(const stall_facts& facts) noexcept
	{
		const bool heard = facts.peer_heard_us && (facts.now_us <= facts.peer_heard_us || facts.now_us - facts.peer_heard_us < peer_silence_us);
		if (!facts.idle || !facts.battle || facts.held || !facts.boundary_seen || !heard || facts.now_ns < facts.quiet_from_ns)
			return false;
		const std::uint64_t built = std::min(std::max(facts.quiet_from_ns, facts.renderer_built_ns), facts.now_ns);
		return facts.now_ns - facts.quiet_from_ns >= building_stall_ns || (!facts.renderer_building && facts.now_ns - built >= stall_ns);
	}

	bool valid(const progress& value) noexcept
	{
		return value.game_number && value.game_number <= 65535 && value.round_wins[0] < 5 && value.round_wins[1] < 5;
	}

	pbd::json::object_writer progress_fields(const std::optional<progress>& value)
	{
		pbd::json::object_writer fields;
		if (value && valid(*value))
		{
			const auto wins = pbd::json::object_writer{}
			                      .integer("left", value->round_wins[0])
			                      .integer("right", value->round_wins[1])
			                      .text();
			const auto game_progress = pbd::json::object_writer{}
			                               .integer("gameNumber", value->game_number)
			                               .value("roundWins", wins)
			                               .text();
			fields.value("progress", game_progress);
		}
		return fields;
	}

	std::string health_row(std::uint64_t sequence, std::string_view state, std::uint64_t idle_ms,
		const std::optional<std::string>& network, const std::optional<progress>& round)
	{
		pbd::json::object_writer row;
		row.string("type", "health")
			.integer("schema", 1)
			.integer("sequence", sequence)
			.string("state", state)
			.integer("idle_ms", idle_ms);
		if (network)
			row.value("network", *network).fields(progress_fields(round));
		return row.line();
	}

	std::uint32_t checksum(std::string_view payload) noexcept
	{
		fnv1a32 result;
		for (const char byte : payload)
			result.add_byte(static_cast<std::uint8_t>(byte));
		return result.value();
	}

	std::optional<page> snapshot(std::string_view payload) noexcept
	{
		if (payload.empty() || payload.size() > snapshot_bytes - header_bytes)
			return {};
		page result;
		result.fill(' ');
		constexpr std::string_view magic = "PBD-HEALTH-1\n";
		std::copy(magic.begin(), magic.end(), result.begin());
		const auto hex = [&](std::size_t offset, std::uint32_t number)
		{
			const auto digits = pbd::json::fixed_hex(number);
			std::copy(digits.begin(), digits.end(), result.begin() + offset);
			result[offset + digits.size()] = '\n';
		};
		hex(13, static_cast<std::uint32_t>(payload.size()));
		hex(22, checksum(payload));
		std::copy(payload.begin(), payload.end(), result.begin() + header_bytes);
		return result;
	}
} // namespace pbd::session_health
