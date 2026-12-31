#include "Emu/PBD/core/replay/pbd_replay_viewer_model.h"

namespace pbd::replay_viewer
{
	std::string bookmark_request(std::uint32_t request, std::uint32_t match, std::uint32_t frame, std::uint32_t side, std::uint32_t seconds)
	{
		return pbd::json::object_writer{}
		    .string("type", "save_situation")
		    .integer("requestId", request)
		    .integer("match", match)
		    .integer("frame", frame)
		    .integer("side", side)
		    .integer("seconds", seconds)
		    .line();
	}

	void controller::barrier(word held) noexcept
	{
		previous = held;
		release_required = held != 0;
		modifier_owned = false;
		display_tap_pending = false;
		seek_repeat.clear();
	}

	void controller::open(page next, word held, bool paused, std::uint32_t focus) noexcept
	{
		menu = next;
		choice = focus;
		parent = page::none;
		parent_choice = 0;
		menu_was_paused = paused;
		barrier(held);
	}

	void controller::enter(page next, word held, std::uint32_t focus) noexcept
	{
		parent = menu;
		parent_choice = choice;
		menu = next;
		choice = focus;
		barrier(held);
	}

	void controller::shut(word held) noexcept
	{
		menu = page::none;
		parent = page::none;
		barrier(held);
	}

	action controller::close(word held, const context& c) noexcept
	{
		const bool resume = !menu_was_paused;
		shut(held);
		return resume && c.paused ? action{command::pause} : action{};
	}

	action controller::back(word held, const context& c) noexcept
	{
		if (parent == page::none)
			return close(held, c);
		menu = parent;
		choice = parent_choice;
		parent = page::none;
		barrier(held);
		return {};
	}

	action controller::choose(option row, word held, const context& c) noexcept
	{
		switch (row)
		{
		case option::resume:
			shut(held);
			return c.paused ? action{command::pause} : action{};
		case option::take_left:
		case option::take_right:
			shut(held);
			return {command::take_over, row == option::take_right ? 2 : 1, 0, !menu_was_paused};
		case option::speed:
			enter(page::speed, held, static_cast<std::uint32_t>(std::clamp(c.speed, -2, 2) + 2));
			return {};
		case option::rounds:
			enter(page::rounds, held, round_list_focus(c));
			return {};
		case option::display:
			enter(page::display, held);
			return {};
		case option::retry:
		case option::return_replay:
			shut(held);
			// If the restore cannot start, the closed menu must release only the pause it took.
			return {row == option::retry ? command::retry : command::return_replay, 0, 0, !menu_was_paused};
		case option::launcher:
		case option::quit:
			shut(held);
			return {command::leave, row == option::quit ? 2 : 1};
		}
		return {};
	}

	void controller::observe_takeover(word held, const context& c) noexcept
	{
		if (c.takeover != previous_takeover)
		{
			const auto from = previous_takeover;
			previous_takeover = c.takeover;
			take_choice = 0;
			menu = page::none;
			parent = page::none;
			display_tap_pending = false;
			// A confirm press that opens a prompt or arms control is never reused by the next owner; a stick click
			// that took control is withheld until released.
			if (c.takeover != pbd::replay_takeover::phase::controlling)
				barrier(held);
			else if (from != pbd::replay_takeover::phase::armed)
				clicks_withheld = static_cast<word>(held & (l3 | r3));
		}
		clicks_withheld = static_cast<word>(clicks_withheld & held);
	}

	action controller::poll_prompt(word pressed) noexcept
	{
		if (pressed & up)
			take_choice = (take_choice + end_prompt_rows - 1) % end_prompt_rows;
		else if (pressed & down)
			take_choice = (take_choice + 1) % end_prompt_rows;
		else if (pressed & circle)
			return action{command::return_replay};
		else if (pressed & cross)
			return action{take_choice == 0 ? command::retry : take_choice == 1 ? command::return_replay :
																				 command::bookmark};
		return {};
	}

	action controller::poll_menu(word held, word pressed, const context& c) noexcept
	{
		const auto count = row_count(menu, c);
		if (pressed & up)
		{
			if (count)
				choice = (choice + count - 1) % count;
		}
		else if (pressed & down)
		{
			if (count)
				choice = (choice + 1) % count;
		}
		else if (pressed & start)
			return close(held, c); // Options closes the menu from any page.
		else if (pressed & circle)
			return back(held, c);
		else if ((pressed & cross) && choice < count)
		{
			if (menu == page::playback || menu == page::takeover_options)
				return choose(options_for(menu, c.takeover).rows[choice], held, c);
			if (menu == page::speed)
			{
				const auto picked = static_cast<std::int32_t>(choice) - 2;
				back(held, c);
				return action{command::speed, picked};
			}
			if (menu == page::rounds)
			{
				auto picked = action{command::round, static_cast<std::int32_t>(choice)};
				picked.resume = !menu_was_paused;
				shut(held);
				return picked;
			}
			if (menu == page::display)
			{
				if (choice < 2)
					history_sides[choice] = !history_sides[choice];
				else if (choice == static_cast<std::uint32_t>(display_row::frame_data))
					frame_panel = !frame_panel;
			}
		}
		return {};
	}

	action controller::poll_controlled(word held, word pressed, const context& c) noexcept
	{
		const word fight = static_cast<word>(ordinary | (c.clicks & ~clicks_withheld));
		// Options owns any simultaneous fight input, but closing it restores the ordinary game bindings.
		if (pressed & start)
		{
			open(page::takeover_options, held, c.paused);
			return c.paused ? action{} : action{command::pause};
		}
		if (held & select)
		{
			if (pressed & select)
				display_tap_pending = held == select;
			if (held != select)
				display_tap_pending = false;
			modifier_owned = true;
			if (c.takeover == pbd::replay_takeover::phase::controlling && (pressed & cross))
				return action{command::retry};
			if (c.takeover == pbd::replay_takeover::phase::controlling && (pressed & circle))
				return action{command::return_replay};
			return {}; // Modifier owns the entire word; a chord never starts armed control.
		}
		if (modifier_owned)
		{
			const bool display_tap = display_tap_pending && !held;
			if (display_tap)
			{
				open(page::display, held, c.paused);
				return c.paused ? action{} : action{command::pause};
			}
			barrier(held);
			return {};
		}
		if (c.takeover == pbd::replay_takeover::phase::armed)
		{
			if (c.in_match && c.fighting && (pressed & fight))
				return action{command::start_take, 0, static_cast<word>(held & fight)};
			return {};
		}
		return action{command::none, 0, static_cast<word>(held & fight)};
	}

	action controller::poll_playback(word held, word pressed, bool hud_pressed, const context& c) noexcept
	{
		if (pressed & select)
		{
			open(page::display, held, c.paused);
			return c.paused ? action{} : action{command::pause};
		}
		if (pressed & start)
		{
			open(page::playback, held, c.paused);
			return c.paused ? action{} : action{command::pause};
		}
		if (pressed & triangle)
		{
			open(page::rounds, held, c.paused, round_list_focus(c));
			return c.paused ? action{} : action{command::pause};
		}
		if (pressed & circle)
			return action{command::pause};
		if (hud_pressed)
			return action{command::cycle_view};
		const word step = seek_repeat.poll(held, pressed, left | right, c.now_ms);
		if (step == left)
			return action{command::seek_back};
		if (step == right)
			return action{command::seek_forward};
		if (pressed & l1)
			return action{command::previous_round};
		if (pressed & r1)
			return action{command::next_round};
		if (pressed & l3)
			return action{command::take_over, 1};
		if (pressed & r3)
			return action{command::take_over, 2};
		if (pressed & r2)
			return action{c.paused ? command::step : command::speed, c.speed + 1};
		if (pressed & l2)
			return action{c.paused ? command::step_back : command::speed, c.speed - 1};
		return {};
	}

	action controller::poll(word held, const context& c) noexcept
	{
		const word pressed = static_cast<word>(held & ~previous);
		previous = held;
		const bool hud_pressed = c.hud && !hud_previous;
		hud_previous = c.hud;
		observe_takeover(held, c);
		if (release_required)
		{
			if (!held)
			{
				release_required = false;
				modifier_owned = false;
			}
			return {};
		}
		// Leave holds suppress every menu action and guest input.
		if ((held & (start | select)) == (start | select))
		{
			barrier(held);
			return {};
		}
		if (c.takeover == pbd::replay_takeover::phase::end_prompt)
			return poll_prompt(pressed);
		if (menu != page::none)
			return poll_menu(held, pressed, c);
		if (c.takeover == pbd::replay_takeover::phase::armed || c.takeover == pbd::replay_takeover::phase::controlling)
			return poll_controlled(held, pressed, c);
		return poll_playback(held, pressed, hud_pressed, c);
	}

	action controller::pointer(std::uint32_t row, const context& given, word held) noexcept
	{
		// The bar's HUD and the picture change the view alone; neither is a press of any button.
		if (row == pointer_view || row == pointer_picture)
		{
			barrier(held);
			return {row == pointer_view ? command::cycle_view : command::full_view};
		}
		// The polls below stand for the click alone: the HUD button keeps the state its own polls gave it.
		auto c = given;
		c.hud = hud_previous;
		if (row == pointer_back)
		{
			controller next = *this;
			next.poll(0, c);
			const auto answer = next.poll(circle, c);
			*this = next;
			barrier(held);
			return answer;
		}
		if (row == pointer_exit)
		{
			barrier(held);
			return {command::exit};
		}
		controller next = *this;
		next.poll(0, c);
		if (row == pointer_options)
		{
			if (c.takeover == pbd::replay_takeover::phase::end_prompt)
				return {};
			const auto answer = next.poll(next.menu == page::none ? start : circle, c);
			*this = next;
			barrier(held);
			return answer;
		}
		const auto count = c.takeover == pbd::replay_takeover::phase::end_prompt ? end_prompt_rows : row_count(next.menu, c);
		if (row >= count)
			return {};
		next.choice = row;
		next.take_choice = row;
		const auto answer = next.poll(cross, c);
		*this = next;
		barrier(held);
		return {answer.kind, answer.value, 0, answer.resume};
	}
} // namespace pbd::replay_viewer
