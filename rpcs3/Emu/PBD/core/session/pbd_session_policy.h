#pragma once

#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_env_parse.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include <array>
#include <cstdint>
#include <span>
#include <string_view>

// Named execution policy for a player's direct peer session. Guest addresses and memory policy stay native-owned.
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
		return read([](const char* key)
			{
				return pbd::configuration::current().find(key);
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
	// Points the emulator observes: where the game reseeds its random generator, where a stage's readiness check starts
	// and finishes, and where each of the two loading state-slot steps starts and finishes.
	inline constexpr std::uint32_t reseed_hook = 0x15a88;
	inline constexpr std::uint32_t stage_check_start = 0x52298, stage_check_end = 0xcb96c;
	inline constexpr std::array<std::uint32_t, 2> stage_hooks{stage_check_start, stage_check_end};
	// The first slot step runs in supported_game::scene::pre_battle_load, the second in supported_game::scene::pre_vs_load.
	inline constexpr std::uint32_t slot_step_start = 0x52288, slot_step_end = 0x52290;
	inline constexpr std::uint32_t second_slot_step_start = 0x117c70, second_slot_step_end = 0x117c78;
	inline constexpr std::array<std::uint32_t, 4> gate_hooks{slot_step_start, slot_step_end, second_slot_step_start, second_slot_step_end};

	// Draws not repeated on re-executed frames while exact withholding hides them; the player and stage-camera gates
	// still run draws whose effects a live frame can read.
	inline constexpr std::uint32_t player_draw = 0x2649a8, stage_camera_draw = 0x260d44;
	inline constexpr std::array<std::uint32_t, 4> replay_draw_skips{0x158d6c, stage_camera_draw, player_draw, 0x268778};
	// The effect emitters' draw, which a re-executed frame skips only when a run lists it; the effects gate then checks
	// each skip.
	inline constexpr std::uint32_t effects_draw = 0x9f8d0;
	// Fight drawing that is not repeated on re-executed frames, only where leaving it out keeps simulation state and
	// random draws unchanged. See docs/design/rollback-memory.md.
	inline constexpr std::array<std::uint32_t, 10> replay_fight_skips{
		0x95d94, 0xc24c8, 0x1118e0, 0x158cbc, 0x1ec6fc,
		0x1eed14, 0x26097c, 0x260b70, 0x262ccc, 0x2898c4};

	// A re-executed draw is in the fight when the scene is a battle and both the current and pending updates are the
	// fight's.
	constexpr bool fight_tick(std::uint32_t scene, std::uint32_t current, std::uint32_t pending) noexcept
	{
		using pbd::supported_game::battle_phase::fight;
		return pbd::supported_game::battle_scene(scene) && current == fight && pending == fight;
	}

	struct replay_presentation
	{
		std::span<const std::uint32_t> skips;
		bool player_draw_gate = false, stage_camera_gate = false, withhold_exact = false;
		std::span<const std::uint32_t> fight_skips{};
	};
	// Every run of the direct policy (cold start, held game, hidden preparation) emits the same skips, so each finds the
	// same compiled objects and both PCs run the same code.
	inline replay_presentation replay_presentation_of(const description& launch) noexcept
	{
		if (!launch.direct())
			return {};
		return {replay_draw_skips, true, true, true, replay_fight_skips};
	}
} // namespace pbd::session_policy
