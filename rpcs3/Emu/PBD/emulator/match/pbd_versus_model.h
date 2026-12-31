#pragma once

// Offline Versus keeps the stock character select; locked choices load at the main frame boundary, fights cannot pause
// and START + SELECT returns to the launcher.

#include "pbd_hidden_selection.h"
#include "Emu/PBD/core/match/pbd_rematch.h"
#include "Emu/PBD/core/input/pbd_button_layout.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/match/pbd_select_timer.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace pbd::versus
{
	using u16 = std::uint16_t;
	using u32 = std::uint32_t;
	using layout = pbd::controllers::settings::layout;

	using pad_bits::circle, pad_bits::cross, pad_bits::down, pad_bits::left, pad_bits::r1, pad_bits::right;
	using pad_bits::select, pad_bits::square, pad_bits::start, pad_bits::triangle, pad_bits::up;
	inline constexpr unsigned sides = 2;

	// The select's per-player states this file acts on.
	inline constexpr u32 choosing = 3, handicap = 9, stage = 13;
	// Past the stage list: waits for the other player or the load (pbd::select_timer::waiting_state).
	inline constexpr u32 stage_done = 14;
	// A direct load that has not reached VS in this many frames gives the controllers back (30 s).
	inline constexpr u32 load_limit = 1800;
	// How long a notice stays up (4 s).
	inline constexpr u32 notice_frames = 240;
	// The menu after a game takes no input for half a second, so the presses that ended the game never choose in it.
	inline constexpr u32 menu_settle = 30;
	// START + SELECT held together this long leaves Versus (2 s); the screen says so from leave_shown on.
	inline constexpr u32 leave_frames = 120, leave_shown = 20;
	inline constexpr u16 leave_chord = start | select;

	// Controller Setup: the fifteen actions (assignments 1 to 15), then Check Button Input and the three commands.
	inline constexpr u32 action_rows = 15, setup_rows = 19;
	enum class setup_row : u32
	{
		check = action_rows,
		restore_previous,
		restore_default,
		done
	};
	inline constexpr std::array<std::string_view, setup_rows - action_rows> command_labels{
		"Check Button Input", "Restore Previous Settings", "Restore Default Settings", "Confirm and Exit"};

	inline std::string_view action_of(u32 row) noexcept
	{
		return pbd::controllers::settings::assignments[std::min(row, action_rows - 1) + 1];
	}

	inline layout default_layout()
	{
		return pbd::controllers::settings::values{}.mapping;
	}

	struct setup
	{
		bool open = false;
		u32 focus = 0;
		// Check Button Input: every button shows what it does and none changes anything; Select leaves it.
		bool checking = false;
		std::string name;
		layout current{}, previous{};
		// The buttons held at the last step: a button acts on its press, so the Triangle that opened the panel does nothing here.
		u16 held = 0;
		// A press that could not change the layout (an attack's last button), said on the help line until the next press.
		bool refused = false;
	};

	// Restore Previous Settings returns to the layout saved when the panel opens.
	void open_setup(setup& s, std::string name, const layout& now, u16 held);

	// An attack keeps a button: only a combination can be left with none.
	inline bool removable(u32 row) noexcept
	{
		return row < action_rows && !pbd::controllers::settings::is_attack(action_of(row));
	}

	enum class setup_effect
	{
		none,
		changed,
		closed
	};

	// Read raw buttons before their layout: action rows trade assignments, and Select can clear a combination.
	// Changes apply immediately; checking only displays input until Select returns to the rows.
	setup_effect step(setup& s, u16 word);

	// The attacks (bit 0 Left Punch to bit 3 Right Kick) that `word`'s buttons do under `l`.
	u32 attacks_of(const layout& l, u16 word);

	// After each game, on the select it returns to.
	enum class next : u32
	{
		rematch,
		rematch_random_stage,
		select_character,
		select_stage,
		new_players,
		exit_to_launcher
	};
	inline constexpr u32 next_count = 6;
	inline constexpr std::array<std::string_view, next_count> next_labels{
		"Rematch", "Rematch with Random Stage", "Select Character", "Select Stage", "New Players", "Exit to Launcher"};

	struct menu
	{
		bool open = false;
		u32 focus = 0;
		std::array<u16, sides> held{};
		unsigned player = 0;
	};

	// The losing player works the menu. A button held when it opens acts only once pressed again.
	std::optional<next> step(menu& m, const std::array<u16, sides>& words);

	u32 draw_stage(u32 random, std::optional<u32> avoid = {});

	struct setup_view
	{
		bool open = false, checking = false, refused = false;
		u32 focus = 0;
		std::string name;
		// Each action row's buttons as glyph tokens ("{square}", "{l1}/{r2}"), or pbd::controllers::settings::no_button.
		std::array<std::string, action_rows> buttons{};
		// While checking: the controller's own buttons and the attacks they do.
		u16 live = 0;
		u32 attacks = 0;
		bool operator==(const setup_view&) const = default;
	};

	// What the overlay draws.
	struct view
	{
		// The character select is up and nobody steers it: the button prompts, and a panel asking for a controller on a side
		// without one.
		bool select = false;
		std::array<bool, sides> empty{};
		std::array<setup_view, sides> setup{};
		bool menu = false;
		u32 menu_focus = 0;
		unsigned menu_player = 0;
		unsigned leave_player = sides;
		// What the select is doing for the players ("Rematch", "Random stage"), or a notice.
		std::string banner;
		// The exit warning has its own strip even when a clip notice occupies the banner.
		bool visible() const noexcept
		{
			return select || menu || setup[0].open || setup[1].open || leave_player < sides || !banner.empty();
		}
		bool operator==(const view&) const = default;
	};

	// One frame of the game as the director reads it.
	struct frame
	{
		// The game's VS mode (game mode 4).
		bool versus = false;
		u32 scene = 0, subscene = 0;
		// A game's round phase (the dispatcher's pending phase).
		u32 phase = 0;
		// Each player's select, left player first.
		std::array<pbd::hidden_selection::observation, sides> players{};
		// Each player's controller: its own buttons, id and name ("" without one) and its layout as it plays now.
		std::array<u16, sides> words{};
		// VS win halfwords, read before the select clears the tournament streaks.
		std::array<u16, sides> wins{};
		bool wins_verified = true;
		std::array<std::string, sides> devices{}, names{};
		std::array<layout, sides> layouts{};
		layout (*read_layout)(std::string_view, unsigned) = nullptr;
		bool (*submit_layout)(const pbd::controllers::settings::values&) = nullptr;
		u32 random = 0;
	};

	// The pressure bytes follow the buttons the game gets: Triangle's is the press R1 gave it.
	template <typename Byte>
	constexpr void match_pressure(Byte& triangle_press, Byte& r1_press, u16 hidden, u16 added)
	{
		const u16 pressed = r1_press;
		if (added & triangle)
			triangle_press = pressed ? pressed : u16{255};
		else if (hidden & triangle)
			triangle_press = u16{0};
		if (hidden & r1)
			r1_press = u16{0};
	}

	struct output
	{
		// The word the game gets on each port; none leaves the player's own, less `hidden` and with `added`.
		std::array<std::optional<u16>, sides> words{};
		std::array<u16, sides> hidden{}, added{};
		// A layout Controller Setup changed, for that player's controller.
		std::array<std::optional<layout>, sides> changed{};
		// START + SELECT was held for leave_frames: back to the launcher.
		bool leave = false;
		bool new_players = false;
		std::optional<pbd::rematch::selection> direct_start;
	};

} // namespace pbd::versus
