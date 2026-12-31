#pragma once

// Host-only replay controller and presentation. No guest-memory readers or restore implementation live here.
// The session remains the sole simulation owner; its existing takeover/seek primitives execute returned commands.
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/util/pbd_json.h"

#include "Emu/PBD/core/replay/pbd_replay_rewind.h"
#include "Emu/PBD/core/replay/pbd_replay_takeover.h"
#include "Emu/PBD/core/practice/pbd_practice_presentation.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"

namespace pbd::replay_viewer
{
	using word = pad_bits::word;
	using pad_bits::circle, pad_bits::cross, pad_bits::down, pad_bits::l1, pad_bits::l2, pad_bits::l3, pad_bits::left;
	using pad_bits::r1, pad_bits::r2, pad_bits::r3, pad_bits::right, pad_bits::select, pad_bits::start, pad_bits::triangle, pad_bits::up;
	// The buttons that reach a taken fighter: the directions and digital2's eight.
	inline constexpr word ordinary = pad_bits::directions | pad_bits::digital2;
	enum class page : std::uint32_t
	{
		none,
		playback,
		speed,
		rounds,
		display,
		takeover_options
	};
	// Scrubbing restores in-memory checkpoints; round selection rebuilds accepted records in one-game recordings.
	// Forward seeks run the recorded inputs fast with the picture and sound held back.
	inline bool requested() noexcept
	{
		const auto* value = pbd::configuration::current().find("PBD_REPLAY_VIEWER");
		return value && std::string_view(value) == "1";
	}
	constexpr bool combat_fight(std::uint32_t mode, std::uint32_t scene, std::uint32_t phase) noexcept
	{
		return mode != pbd::supported_game::practice_mode && pbd::supported_game::battle_scene(scene) &&
		       phase == pbd::supported_game::battle_phase::fight;
	}
	enum class command
	{
		none,
		pause,
		step,
		speed,
		seek_back,
		seek_forward,
		previous_round,
		next_round,
		round,
		start_take,
		retry,
		return_replay,
		bookmark,
		exit,
		take_over, // value: the side taken at once (1 = left / Player 1, 2 = right / Player 2)
		leave,     // value: 1 = Return to Launcher, 2 = Exit Game (the pause menu's two leaving rows)
		step_back,
		cycle_view, // the HUD button: the next view (pbd_watch_view.h); no replay state changes
		full_view   // a click on the picture while the view hides the controls: every layer back
	};
	// The bookmark of a taken moment, which the launcher saves.
	enum class bookmark_state
	{
		none,
		saving,
		saved,
		failed
	};
	// The row of replay-control.jsonl that asks the launcher to save it. `side` is 1 or 2.
	std::string bookmark_request(std::uint32_t request, std::uint32_t match, std::uint32_t frame, std::uint32_t side, std::uint32_t seconds);
	// Pointer rows beyond a menu's own: the bar's Menu (or Back), its hold to leave, a click on nothing, the right button's
	// Back, the bar's HUD, and the picture itself while the view hides the controls.
	inline constexpr std::uint32_t pointer_options = 256, pointer_exit = 257, pointer_discard = 258, pointer_back = 259, pointer_view = 260,
								   pointer_picture = 261, pointer_none = ~0u;
	struct action
	{
		command kind = command::none;
		std::int32_t value = 0;
		word game = 0;
		// Release a menu's own pause before trying the chosen action, even if the action can fail.
		bool resume = false;
	};
	// One round of the replay and the match frame it is played from: its first fight frame once playback has reached it,
	// until then the start its recording gives it.
	struct round_row
	{
		std::uint32_t match = 0, round = 0, fight = 0;
		bool observed = true;
	};
	inline void sort_rounds(std::vector<round_row>& rows)
	{
		std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b)
			{
				return a.match == b.match ? a.round < b.round : a.match < b.match;
			});
	}
	// The list is sorted by match and round. A menu choice indexes only this match's visible rows.
	inline std::span<const round_row> visible_rounds(const std::vector<round_row>& rows, std::uint32_t match)
	{
		const auto range = std::ranges::equal_range(rows, match, {}, &round_row::match);
		return {range.begin(), range.end()};
	}
	inline std::uint32_t visible_focus(std::span<const round_row> rows, std::uint32_t round)
	{
		const auto after = std::ranges::upper_bound(rows, std::max(round, 1u), {}, &round_row::round);
		return after == rows.begin() ? 0u : static_cast<std::uint32_t>(after - rows.begin() - 1);
	}

	inline auto* find_round(auto& rows, std::uint32_t match, std::uint32_t round)
	{
		const auto found = std::find_if(rows.begin(), rows.end(), [&](const auto& r)
			{
				return r.match == match && r.round == round;
			});
		return found == rows.end() ? nullptr : &*found;
	}
	// The round's first fight frame as playback reached it.
	inline void observe_round(std::vector<round_row>& rows, std::uint32_t match, std::uint32_t round, std::uint32_t fight)
	{
		if (auto* known = find_round(rows, match, round))
		{
			if (!known->observed)
				*known = {match, round, fight};
			return;
		}
		rows.push_back({match, round, fight});
		sort_rounds(rows);
	}
	// A one-game recording uses the viewer's local match number, even when its source was a later game in a set.
	// Keep observed fight boundaries; unvisited rounds start at their accepted native initializer until watched.
	template <typename Frame>
	void include_recorded_rounds(std::vector<round_row>& rows, std::uint32_t match, Frame frame)
	{
		if (!match)
			return;
		// Room for all of them first: a list left half added would stay out of order.
		rows.reserve(rows.size() + 32);
		bool added = false;
		for (std::uint32_t round = 1; round <= 32; ++round)
		{
			const auto from = frame(round);
			if (!from || find_round(rows, match, round))
				continue;
			rows.push_back({match, round, *from, false});
			added = true;
		}
		if (added)
			sort_rounds(rows);
	}

	struct context
	{
		bool paused = false, in_match = false;
		std::int32_t speed = 0;
		pbd::replay_takeover::phase takeover = pbd::replay_takeover::phase::watching;
		std::uint32_t round_count = 0;
		bool fighting = false;
		std::uint64_t now_ms = 0;      // steady clock; drives hold-to-repeat of rewind / fast forward (0: fresh presses only)
		std::uint32_t round_focus = 0; // the current round's place in the round list, where the list opens
		// The stick clicks the player gave an action: watching, L3 and R3
		// take control; a taken fighter's L3 or R3 is that action, as in any fight.
		word clicks = 0;
		// The HUD button is held: D-pad Up alone, never a stick pushed up (the host word folds the left stick into the
		// directions, so its Up cannot tell them apart).
		bool hud = false;
	};
	constexpr std::uint32_t previous_round_target(std::uint32_t round, bool fighting) noexcept
	{
		return fighting && round > 1 ? round - 1 : std::max(round, 1u);
	}
	constexpr bool seek_finished(std::uint32_t target_match, std::uint32_t target_frame, std::uint32_t match,
		bool in_match, std::uint32_t frame) noexcept
	{
		return target_match && (match > target_match || (match == target_match && (!in_match || frame >= target_frame)));
	}
	constexpr bool round_forward_finished(std::uint32_t target_match, std::uint32_t target_round,
		std::uint32_t match, bool in_match, std::uint32_t round, bool fighting) noexcept
	{
		return target_match && target_round && (match > target_match || (match == target_match && (!in_match || (fighting && round >= target_round))));
	}
	// A take ends this many boundaries after the round's last fight frame (a K.O. or time out), before the round changes.
	// A take starts right after a fight frame, which can already have been the round's last.
	inline constexpr std::uint32_t takeover_grace = 8;
	// Viewer expiry depends on completed simulation boundaries, including a boundary held by a menu.
	// A paused boundary below the deadline never expires by wall time; the exact deadline always owns the prompt.
	constexpr bool takeover_finished(std::uint32_t index, std::uint32_t deadline, bool fighting,
		std::uint32_t last_fight, std::uint32_t start_index) noexcept
	{
		return index >= deadline || (!fighting && last_fight + 1 >= start_index && index >= last_fight && index - last_fight >= takeover_grace);
	}
	// The session invokes this before interpreting a host word, including every paused/slowed poll.
	constexpr bool takeover_prompt_due(pbd::replay_takeover::phase state, std::uint32_t index, std::uint32_t deadline,
		bool fighting, std::uint32_t last_fight, std::uint32_t start_index) noexcept
	{
		return state == pbd::replay_takeover::phase::controlling && takeover_finished(index, deadline, fighting, last_fight, start_index);
	}
	inline constexpr std::size_t max_menu_rows = 8;
	// The Options menu's rows while watching and while in control.
	enum class option : std::uint8_t
	{
		resume,
		take_left,
		take_right,
		speed,
		rounds,
		display,
		retry,
		return_replay,
		launcher,
		quit
	};
	struct option_rows
	{
		std::array<option, max_menu_rows> rows{};
		std::uint32_t count = 0;
		constexpr void add(option row) noexcept
		{
			if (count < rows.size())
				rows[count++] = row;
		}
	};
	constexpr option_rows options_for(page menu, pbd::replay_takeover::phase takeover) noexcept
	{
		option_rows o;
		if (menu == page::playback)
		{
			o.add(option::resume);
			o.add(option::take_left);
			o.add(option::take_right);
			o.add(option::speed);
			o.add(option::rounds);
			o.add(option::display);
		}
		else if (menu == page::takeover_options)
		{
			o.add(option::resume);
			if (takeover == pbd::replay_takeover::phase::controlling)
			{
				o.add(option::retry);
				o.add(option::return_replay);
			}
			o.add(option::display);
		}
		else
			return o;
		o.add(option::launcher);
		o.add(option::quit);
		return o;
	}
	// Display: each side's command history (Player and Opponent Command History), then the frame data panels.
	enum class display_row : std::uint32_t
	{
		p1_history,
		p2_history,
		frame_data,
		count
	};
	inline constexpr std::uint32_t speed_rows = 5;
	inline constexpr std::uint32_t end_prompt_rows = 3; // Try Again, Return to Replay, Bookmark This Moment
	constexpr std::uint32_t row_count(page menu, const context& c) noexcept
	{
		switch (menu)
		{
		case page::playback:
		case page::takeover_options: return options_for(menu, c.takeover).count;
		case page::speed: return speed_rows;
		case page::rounds: return std::min(c.round_count, 255u);
		case page::display: return static_cast<std::uint32_t>(display_row::count);
		default: return 0;
		}
	}
	constexpr std::uint32_t round_list_focus(const context& c) noexcept
	{
		return c.round_count ? std::min(c.round_focus, c.round_count - 1) : 0u;
	}

	struct controller
	{
		page menu = page::none;
		std::uint32_t choice = 0, take_choice = 0;
		// A page opened from an Options row goes back to that row on Circle; a page its own button opened closes.
		page parent = page::none;
		std::uint32_t parent_choice = 0;
		bool frame_panel = false;
		std::array<bool, 2> history_sides{false, false}; // whose command history is shown
		bool release_required = true;                    // Also applies on initial replay open.
		word previous = 0;
		bool hud_previous = false; // the HUD button at the last poll: a press is a fresh one
		pbd::replay_takeover::phase previous_takeover = pbd::replay_takeover::phase::watching;
		bool menu_was_paused = false;
		bool modifier_owned = false;
		bool display_tap_pending = false;
		// A stick click down when control started (it took control) is no fight input until it is let go.
		word clicks_withheld = 0;
		pbd::replay_rewind::repeat seek_repeat{};

		void barrier(word held) noexcept;
		void open(page next, word held, bool paused, std::uint32_t focus = 0) noexcept;
		void enter(page next, word held, std::uint32_t focus = 0) noexcept;
		void shut(word held) noexcept;
		// The whole menu closes; a replay that was playing when it opened plays again.
		action close(word held, const context& c) noexcept;
		// Circle: back to the Options row that opened this page, or out of the menu.
		action back(word held, const context& c) noexcept;
		action choose(option row, word held, const context& c) noexcept;

	private:
		void observe_takeover(word held, const context& c) noexcept;
		action poll_prompt(word pressed) noexcept;
		action poll_menu(word held, word pressed, const context& c) noexcept;
		action poll_controlled(word held, word pressed, const context& c) noexcept;

		// Watching or paused with nothing open. Up there is the HUD button's only job, and only D-pad Up is the button: the
		// stick's Up in the same word never cycles the view.
		action poll_playback(word held, word pressed, bool hud_pressed, const context& c) noexcept;

	public:
		action poll(word held, const context& c) noexcept;

		// A click reuses the same menu activation as the pad. Its confirm never becomes a guest input or a second held press.
		action pointer(std::uint32_t row, const context& given, word held) noexcept;
	};
} // namespace pbd::replay_viewer
