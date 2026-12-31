#pragma once

// What the rest of the emulator asks about spectating: whether this game can spectate, and what its screen shows.

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace pbd::spectator
{
	using u32 = std::uint32_t;
	using u64 = std::uint64_t;

	// The folder of the spectated set's files, if this game was started to spectate.
	std::optional<std::filesystem::path> requested_directory();
	// Whether this game spectates or may still be told to. A held game gets its set long after its overlays and pad readers were
	// made, so they are made for a spectate at boot.
	bool watch_capable();

	// What the cover says from a drawn game's end until its replay begins.
	inline constexpr std::string_view draw_notice = "This game is replayed after a draw.";

	// The presentation control's `mode`: broadcast hides this PC's own controls, analyze adds both players' input histories.
	enum class view_mode : std::uint8_t
	{
		watch,
		broadcast,
		analyze
	};

	struct presentation
	{
		struct input_run
		{
			std::uint16_t held = 0, applied = 0;
			u32 frames = 0;
		};
		static constexpr u32 history_runs = 8;
		// False once a held game was given a saved replay instead: this screen no longer draws.
		bool active = true;
		bool hidden = true, catch_up = false;
		view_mode mode = view_mode::watch;
		u32 delay_frames = 180, left_score = 0, right_score = 0;
		u32 native_game = 0, native_through = 0, sync_mask = 0;
		std::array<std::array<input_run, history_runs>, 2> history{};
		std::array<u32, 2> history_count{};
		std::string left_name{}, right_name{};
		// Set after a drawn game: the cover says what comes next instead of "preparing".
		std::string notice{};
		// Between two games of the set (the launcher's waiting control): the cover says what the watch waits for.
		std::string waiting_title{}, waiting_text{};
		// Adds one played frame to a side's input history, which keeps the latest runs of equal input.
		void add_input(u32 port, std::uint16_t held, std::uint16_t applied);
	};
	// The channel publishes its screen under the running game's generation. A reader that names another one gets an inactive
	// screen.
	void publish_presentation(u64 generation, const presentation& item);
	presentation load_presentation(u64 generation);
	// Whether the running game is a spectate, also while its cover hides it.
	bool active(u64 generation);
	// Whether it shows the broadcast view, which hides this PC's own controls.
	bool broadcast_active(u64 generation);
} // namespace pbd::spectator
