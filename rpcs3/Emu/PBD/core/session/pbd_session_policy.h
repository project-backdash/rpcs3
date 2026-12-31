#pragma once

#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_env_parse.h"
#include "Emu/PBD/core/game/pbd_executable_profile.h"
#include <array>
#include <cstdint>
#include <span>
#include <string_view>

// Named execution policy for a player's direct peer session. The executable's profile holds the addresses it applies to.
namespace pbd::session_policy
{
	enum class mode
	{
		diagnostic,
		direct,
		invalid
	};
	inline mode parse(std::string_view name) noexcept
	{
		return name.empty() ? mode::diagnostic : name == "direct-v1" ? mode::direct :
		                                                               mode::invalid;
	}
	struct description
	{
		mode selected = mode::diagnostic;
		bool stage_sync = false, exit_gate = false;
		bool direct() const noexcept
		{
			return selected == mode::direct;
		}
	};
	template <typename Find>
	description read(Find&& find) noexcept
	{
		const auto value = [&](const char* name) -> std::string_view
		{
			const auto* text = find(name);
			return text ? std::string_view(text) : std::string_view{};
		};
		const auto selected = parse(value("PBD_SESSION_POLICY"));
		const bool direct = selected == mode::direct;
		return {selected, direct && value("PBD_SESSION_STAGE_SYNC") != "0",
			direct && value("PBD_SESSION_EXIT_GATE") != "0" &&
				(!value("PBD_SET_CHANNEL").empty() || !value("PBD_MATCH_STANDBY_CHANNEL").empty() || value("PBD_PREPARE_FOR") == "lobby")};
	}
	inline description read() noexcept
	{
		const auto& switches = pbd::configuration::current();
		return read([&switches](const char* key)
			{
				return switches.find(key);
			});
	}

	inline constexpr std::uint32_t gate_lag = 8, ring_size = 9, roll_begin = 110;
	// Recipe overrides belong to diagnostic runs. A named direct recipe always uses its native value.
	template <typename Char>
	inline std::optional<std::uint32_t> recipe_number(bool direct, const Char* text, std::uint32_t native,
		std::uint32_t minimum, std::uint32_t maximum) noexcept
	{
		if (direct || !text || !*text)
			return native;
		std::uint32_t value = 0;
		if (!pbd::env::parse_u32_decimal(text, value) || value < minimum || value > maximum)
			return std::nullopt;
		return value;
	}

	// Drawing not repeated on re-executed frames while exact withholding hides them.
	struct replay_presentation
	{
		std::span<const std::uint32_t> skips;
		bool player_draw_gate = false, stage_camera_gate = false, withhold_exact = false;
		std::span<const std::uint32_t> fight_skips{};
	};
	// Every run of the direct policy (cold start, held game, hidden preparation) emits the same skips, so each finds the
	// same compiled objects and both PCs run the same code.
	inline replay_presentation replay_presentation_of(const description& launch,
		const executables::session_sites& sites) noexcept
	{
		if (!launch.direct())
			return {};
		return {sites.replay_draws, true, true, true, sites.fight_draws};
	}
} // namespace pbd::session_policy
