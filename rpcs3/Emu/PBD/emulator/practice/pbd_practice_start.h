#pragma once

#include "Emu/PBD/core/customs/pbd_custom_look.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"
#include "Emu/PBD/emulator/match/pbd_hidden_selection.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include <chrono>
#include <filesystem>
#include <future>
#include <optional>
#include <string>
#include <string_view>

namespace pbd::practice_store
{
	class writer;
}

namespace pbd::practice::start
{
	constexpr bool selection_boundary(std::uint32_t mode, std::uint32_t scene, std::uint32_t pending,
		std::uint32_t manager_state, std::uint32_t resource_context) noexcept
	{
		return mode == supported_game::practice_mode && scene == supported_game::scene::character_select && pending == supported_game::scene::nothing_pending &&
		       manager_state == game_address::manager_on_select && resource_context == game_address::no_mode_request;
	}
	// The outgoing selector still fills both cards during the frame that accepts the resource request. Its next boundary
	// is the resource load, before any fighter model loads. Write once there, before that boundary's checkpoint.
	constexpr bool look_boundary(bool requested, bool written, std::uint32_t mode, std::uint32_t scene, std::uint32_t pending) noexcept
	{
		return requested && !written && mode == supported_game::practice_mode && scene == supported_game::scene::resource_load &&
		       pending == supported_game::scene::nothing_pending;
	}
	struct request
	{
		std::string id;
		std::uint32_t character_row = 0, costume = 0, stage = 0;
		// The look for the player's fighter (applied only with PBD_CUSTOM_LOOKS=1); its row is set to the costume's row once
		// the opening resolves it.
		std::optional<custom_look::look> custom;
		bool portrait = false;
	};
	json::result<request> parse(std::string_view text);
	struct selection
	{
		std::array<std::uint32_t, 2> rows{};
		std::uint32_t stage = 0;
	};
	std::optional<selection> resolve(const request& wanted, const pbd::hidden_selection::tables& tables,
		std::uint32_t default_dummy);
	struct snapshot
	{
		std::uint32_t mode = 0, scene = 0, pending = 0, stage = 0, counter = 0;
		std::array<std::uint32_t, 2> rows{};
		bool models_ready = false;
		bool scene_read = true;
	};
	enum class progress
	{
		waiting,
		ready,
		refused
	};
	struct watch
	{
		selection wanted;
		std::optional<std::uint32_t> previous;
		std::uint32_t advancing = 0;
		progress step(const snapshot& now);
	};
	struct state
	{
		bool input_held = false;
		bool holds_port(std::uint32_t port) const noexcept
		{
			return input_held && port < 2;
		}
		// Inspect once on the eligible boundary. Keep the request pending until the reply is on disk.
		void inspect(std::chrono::steady_clock::time_point now);
		void refuse(std::chrono::steady_clock::time_point now, const char* reason);
		void publish_result(std::chrono::steady_clock::time_point now, practice_store::writer* files = nullptr);

		std::filesystem::path root;
		std::uint64_t generation = 0;
		std::optional<request> wanted;
		watch loaded;
		std::optional<std::chrono::steady_clock::time_point> first_look;
		bool inspected = false, prepared = false, load_requested = false, looks_written = false, ready = false, published = false, released = false;
		std::string refusal;
		std::uint64_t portrait_ticket = 0;
		std::uint32_t portrait_frames = 0;
		std::uint32_t result_mode = 0;
		std::future<bool> reply;
		std::chrono::steady_clock::time_point deadline{}, failed_at{}, next_publish{};
	};
} // namespace pbd::practice::start
