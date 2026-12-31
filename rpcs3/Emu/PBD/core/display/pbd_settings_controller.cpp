#include "Emu/PBD/core/display/pbd_settings_controller.h"
#include "Emu/PBD/core/display/pbd_overlay_fit.h"
#include "Emu/PBD/core/display/pbd_settings_layout.h"
#include "Emu/PBD/core/input/pbd_button_layout.h"
#include "Emu/PBD/core/input/pbd_controller_display.h"
#include "Emu/PBD/core/input/pbd_controller_settings.h"
#include "Emu/PBD/core/practice/pbd_practice_menu_model.h"

#include <algorithm>
#include <utility>

namespace pbd::settings_menu
{
	using pbd::controllers::settings::action_words, pbd::controllers::settings::assign_slot, pbd::controllers::settings::assigned;
	using pbd::controllers::settings::is_attack, pbd::controllers::settings::slot_tokens, pbd::controllers::settings::unassign;

	namespace
	{
		// The buttons a Button Layout row can give its action to: digital2's eight and the two
		// stick clicks.
		constexpr word slot_buttons = pad_bits::digital2 | l3 | r3;

		// The device in use is the keyboard: its keys are the launcher's to change (Controller setup and the Button Layout there),
		// so a key pressed here never changes the layout every controller shares.
		bool keyboard_in_use()
		{
			return pbd::controllers::read_display().family == "keyboard";
		}

		// What a stick-click action changes; Take Control and Practice's SELECT+R3 read the button before the layout.
		std::string_view click_note(std::uint32_t slot) noexcept
		{
			return pbd::controllers::settings::slot_bits[slot] == r3 ? "Remember Position moves to Restart Settings." : "";
		}
	} // namespace

	void show_controller(model& m, std::string_view device)
	{
		m.current.input.device = std::string(device);
		for (const auto& d : m.controllers)
			if (d.id == device && d.mapped)
				m.current.input.mapping = d.mapping;
	}

	bool submit_controls(model& m)
	{
		if (!pbd::controllers::settings::submit(m.current.input))
		{
			m.current.input = m.applied.input;
			return false;
		}
		pbd::controllers::settings::show_edit(m.controllers, m.current.input);
		m.applied.input = m.current.input;
		return true;
	}

	entry controller::focused_entry(const model& m) const noexcept
	{
		const entry e = chosen();
		if (e == entry::delay)
			return focusable(m, e) ? e : entry::resume;
		return shows(m, e) ? e : entry::settings;
	}

	void controller::show(word held, bool top) noexcept
	{
		open = true;
		dropdown = false;
		release_required = held != 0;
		previous = held;
		repeat = 0;
		++revision;
		has_top = top;
		level = top ? page::top : page::settings;
		leaving = false;
		notice.clear();
		capture = {};
		controls_from_top = false;
		if (top)
			top_focus = 0;
	}

	void controller::hide() noexcept
	{
		open = false;
		dropdown = false;
		repeat = 0;
		leaving = false;
		capture = {};
		++revision;
	}

	void controller::cancel_leave(std::string why)
	{
		leaving = false;
		notice = std::move(why);
		++revision;
	}

	effect controller::poll(model& m, word held, std::uint64_t now_ms)
	{
		if (!open)
			return effect::none;
		if (release_required)
		{
			previous = held;
			if (!held)
				release_required = false;
			return effect::none;
		}
		if (capture.active)
			return poll_capture(m, held, now_ms);
		const word pressed = static_cast<word>(held & ~previous);
		previous = held;
		word act = pressed;
		constexpr word arrows = up | down | left | right;
		if (pressed & arrows)
		{
			repeat = static_cast<word>(pressed & arrows);
			repeat_at = now_ms + 400;
		}
		else if (repeat && (held & repeat) == repeat)
		{
			if (now_ms >= repeat_at)
			{
				act |= repeat;
				repeat_at = now_ms + 90;
			}
		}
		else
			repeat = 0;
		return press(m, act);
	}

	effect controller::press(model& m, word act)
	{
		if (!open || !act || leaving)
			return effect::none;
		// A waiting row takes its buttons in poll_capture; only Back reaches it here (Esc, a right click), and stops the wait.
		if (capture.active)
			return act & circle ? finish_capture("Nothing changed.") : effect::none;
		if (!notice.empty())
		{
			notice.clear();
			++revision;
		}
		if (level == page::top && !dropdown)
			return press_top(m, act);
		if (level == page::controls)
			return press_controls(m, act);
		const row r = level == page::top ? row::online_strip : focused(m);
		if (dropdown)
			return press_list(m, r, act);
		if (act & start)
			return close();
		if (act & circle)
			return back_out();
		if (act & (up | down))
		{
			focus = pbd::practice::wrap_step(focus, static_cast<std::uint32_t>(settings_rows(m).size()), (act & down) != 0);
			++revision;
			return effect::none;
		}
		if (act & (left | right))
			return step(m, r, (act & right) != 0);
		if (act & cross)
			return activate(m, r);
		return effect::none;
	}

	effect controller::press_list(model& m, row r, word act)
	{
		const auto list = options(m, r);
		const auto count = static_cast<std::uint32_t>(list.size());
		if (count && (act & (up | down)))
			option_focus = pbd::practice::wrap_step(option_focus, count, (act & down) != 0);
		else if (count && (act & cross))
			return choose_option(m, r, list[std::min(option_focus, count - 1)]);
		else if (!count || (act & circle))
			dropdown = false;
		else
			return act & start ? close() : effect::none;
		++revision;
		return effect::none;
	}

	effect controller::choose_option(model& m, row r, const option& o)
	{
		choose(m, r, o);
		dropdown = false;
		++revision;
		if (indicator_row(r))
			return effect::indicators;
		return r == row::online_strip ? effect::strip : back_out();
	}

	effect controller::press_controls(model& m, word act)
	{
		if (act & start)
			return close();
		if (act & circle)
			return back_out();
		if (act & (up | down))
		{
			focus_controls(pbd::practice::wrap_step(controls_focus, controls_count, (act & down) != 0));
			return effect::none;
		}
		if (controls_focus >= controls_back)
			return act & cross ? back_out() : effect::none;
		if (controls_focus == 0)
		{
			if (!(act & (left | right | cross)) || m.controllers.empty())
				return effect::none;
			const bool forward = (act & left) == 0;
			std::uint32_t at = 0;
			for (std::uint32_t i = 0; i < m.controllers.size(); ++i)
				if (m.controllers[i].id == m.current.input.device)
					at = i;
			show_controller(m, m.controllers[pbd::practice::wrap_step(at, static_cast<std::uint32_t>(m.controllers.size()), forward)].id);
			++revision;
			return effect::controls;
		}
		if (!(act & cross))
			return effect::none;
		return controls_focus == controls_reset ? reset_layout(m) : start_capture(m);
	}

	void controller::focus_controls(std::uint32_t i) noexcept
	{
		controls_focus = std::min(i, controls_count - 1);
		++revision;
	}

	effect controller::start_capture(const model& m)
	{
		notice.clear();
		if (m.controllers.empty())
			notice = "Change the Button Layout in the launcher: Settings, Controls.";
		else if (keyboard_in_use())
			notice = std::string(keyboard_notice);
		else
			capture = {true, false, previous, 0, 0};
		++revision;
		return effect::none;
	}

	// While a row waits: a slot button acts on release, so Circle can be assigned; holding it cancels. A button already
	// down counts only after release.
	effect controller::poll_capture(model& m, word held, std::uint64_t now_ms)
	{
		capture.masked = static_cast<word>(capture.masked & held);
		const word pressed = static_cast<word>(held & ~previous & ~capture.masked);
		previous = held;
		// A key pressed while the row waits (the keyboard took over from the controller) is never a button's choice.
		if (pressed && keyboard_in_use())
			return finish_capture(std::string(keyboard_notice));
		const std::string_view action = pbd::controllers::settings::assignments[std::clamp(controls_focus, 1u, controls_reset - 1)];
		if (pressed & (start | up | down | left | right))
			return finish_capture("Nothing changed.");
		if (pressed & select)
		{
			if (!is_attack(action))
				return clear_action(m, action);
			notice = action_words(action) + " always needs a button.";
			++revision;
		}
		const word fresh = static_cast<word>(pressed & slot_buttons);
		if (capture.settle)
		{
			capture.settle = (held & slot_buttons & ~capture.masked) != 0;
			return effect::none;
		}
		if (capture.button)
		{
			if (fresh & ~capture.button)
				return settle_capture();
			// The first poll past the hold threshold may also be the release.
			if (now_ms - capture.since >= hold_cancel_ms)
				return finish_capture("Nothing changed.");
			return held & capture.button ? effect::none : choose_slot(m, action, capture.button);
		}
		if (!fresh)
			return effect::none;
		if (fresh & (fresh - 1))
			return settle_capture();
		capture.button = fresh;
		capture.since = now_ms;
		return effect::none;
	}

	// Two slot buttons pressed together are no choice: the row waits until every slot button is up.
	effect controller::settle_capture()
	{
		capture.button = 0;
		capture.settle = true;
		notice = "Press one button at a time.";
		++revision;
		return effect::none;
	}

	// The row stops waiting; `said` takes the help line until the next press.
	effect controller::finish_capture(std::string said, effect result)
	{
		capture = {};
		repeat = 0;
		notice = std::move(said);
		++revision;
		return result;
	}

	// The released slot takes the row's action (assign_slot); the help line says what moved.
	effect controller::choose_slot(model& m, std::string_view action, word bit)
	{
		const auto& bits = pbd::controllers::settings::slot_bits;
		const auto slot = static_cast<std::uint32_t>(std::find(bits.begin(), bits.end(), bit) - bits.begin());
		if (slot >= bits.size())
			return finish_capture("Nothing changed.");
		auto& mapping = m.current.input.mapping;
		const std::string previous_action = mapping[slot];
		const std::string token = "{" + std::string(pbd::controllers::settings::button_slots[slot]) + "}";
		switch (assign_slot(mapping, action, slot))
		{
		case assigned::unchanged: return finish_capture(action_words(action) + " is already " + token + ".");
		case assigned::last_attack:
			return finish_capture(token + " is your only button for " + action_words(previous_action) + ". Give it another button first.");
		case assigned::changed: break;
		}
		// A stick click given its first action is said from the button's side, with what it stops doing.
		if (previous_action == "off" && !click_note(slot).empty())
			return finish_capture(token + " is now " + action_words(action) + ". " + std::string(click_note(slot)), effect::controls);
		std::string said = action_words(action) + " is now " + token + ".";
		if (previous_action != "off" && previous_action != action)
		{
			const auto moved = slot_tokens(mapping, previous_action, false);
			said += " " + action_words(previous_action) + (moved.empty() ? " has no button now." : " is now " + moved + ".");
		}
		return finish_capture(std::move(said), effect::controls);
	}

	// Select while a combination's row waits: no button does it any more.
	effect controller::clear_action(model& m, std::string_view action)
	{
		const bool cleared = unassign(m.current.input.mapping, action);
		return finish_capture(action_words(action) + " has no button now.", cleared ? effect::controls : effect::none);
	}

	// Reset to default: the launcher's default layout, with 1+2 on L1 for the keyboard, as the launcher saves it for the
	// keyboard's O key.
	effect controller::reset_layout(model& m)
	{
		auto mapping = pbd::controllers::settings::values{}.mapping;
		if (m.current.input.device == "keyboard")
			mapping[4] = "1+2";
		const bool changed = mapping != m.current.input.mapping;
		m.current.input.mapping = mapping;
		notice = changed ? "Back to the default layout." : "This is the default layout.";
		++revision;
		return changed ? effect::controls : effect::none;
	}

	void controller::volume_key(model& m, int volume) noexcept
	{
		if (m.current.volume != volume)
			++revision;
		m.current.volume = m.applied.volume = volume;
	}

	effect controller::step(model& m, row r, bool forward)
	{
		if (r == row::volume)
		{
			const int v = std::clamp(m.current.volume, 0, 100);
			const int next = forward ? std::min(100, v / volume_step * volume_step + volume_step) :
			                           std::max(0, (v + volume_step - 1) / volume_step * volume_step - volume_step);
			if (next == m.current.volume)
				return effect::none;
			m.current.volume = next;
			++revision;
			return effect::volume;
		}
		const auto list = options(m, r);
		if (list.empty())
			return effect::none;
		const auto count = static_cast<std::uint32_t>(list.size());
		const auto i = chosen_index(m, m.current, r);
		std::uint32_t next = 0;
		if (i >= count)
			next = forward ? 0 : count - 1;
		else if (forward ? i + 1 >= count : i == 0)
			return effect::none;
		else
			next = forward ? i + 1 : i - 1;
		choose(m, r, list[next]);
		++revision;
		if (indicator_row(r))
			return effect::indicators;
		return r == row::online_strip ? effect::strip : effect::none;
	}

	effect controller::press_top(model& m, word act)
	{
		if (act & (circle | start))
			return close();
		const auto rows = shown_entries(m);
		const auto count = static_cast<std::uint32_t>(rows.size());
		const auto at = static_cast<std::uint32_t>(std::find(rows.begin(), rows.end(), focused_entry(m)) - rows.begin());
		if (act & (up | down))
		{
			std::uint32_t next = (act & down) != 0 ? std::min(at + 1, count - 1) : (at ? at - 1 : 0);
			if (!focusable(m, rows[next]))
				next = at;
			if (static_cast<std::uint32_t>(rows[next]) != top_focus)
			{
				top_focus = static_cast<std::uint32_t>(rows[next]);
				++revision;
			}
			return effect::none;
		}
		if (rows[at] == entry::delay)
		{
			if (!(act & (left | right)) || !step_delay(m, (act & right) != 0))
				return effect::none;
			++revision;
			return effect::delay;
		}
		if (rows[at] == entry::online_strip)
		{
			if (act & (left | right))
				return step(m, row::online_strip, (act & right) != 0);
			if (act & cross)
				return activate(m, row::online_strip);
		}
		if (act & cross)
			return pick(rows[at]);
		return effect::none;
	}

	effect controller::pick(entry e)
	{
		if (e == entry::delay)
			return effect::none;
		if (e == entry::resume)
			return close();
		if (e == entry::controls)
		{
			level = page::controls;
			controls_focus = 0;
			controls_from_top = true;
			++revision;
			return effect::none;
		}
		if (e == entry::record)
		{
			hide();
			return effect::record;
		}
		if (e == entry::settings)
		{
			level = page::settings;
			dropdown = false;
			++revision;
			return effect::none;
		}
		leaving = true;
		++revision;
		return effect::navigate;
	}

	effect controller::back_out() noexcept
	{
		if (level == page::controls && !controls_only)
		{
			level = controls_from_top ? page::top : page::settings;
			++revision;
			return effect::none;
		}
		if (!has_top)
			return close();
		level = page::top;
		dropdown = false;
		repeat = 0;
		++revision;
		return effect::apply;
	}

	effect controller::activate(model& m, row r)
	{
		if (r == row::controls)
		{
			level = page::controls;
			controls_focus = 0;
			++revision;
			return effect::none;
		}
		if (r == row::close)
			return back_out();
		const auto list = options(m, r);
		if (list.empty())
			return effect::none;
		const auto i = chosen_index(m, m.current, r);
		dropdown = true;
		option_focus = i < list.size() ? i : 0;
		++revision;
		return effect::none;
	}

	effect controller::close() noexcept
	{
		hide();
		return effect::close;
	}

	// Hover focuses a Controls row; clicking the header selects a controller and clicking an action starts capture.
	effect controller::pointer_controls(model& m, float x, float y, bool click)
	{
		// A waiting row keeps the focus; a click anywhere but on it stops the wait.
		if (capture.active)
			return click && !controls_rect(controls_focus).contains(x, y) ? finish_capture("Nothing changed.") : effect::none;
		for (std::uint32_t i = 0; i < controls_count; ++i)
			if (controls_rect(i).contains(x, y))
			{
				if (controls_focus != i)
					focus_controls(i);
				if (!click)
					return effect::none;
				// The header's left half steps back through the controllers and its right half forward, as its chevrons show.
				if (i == 0)
					return press_controls(m, x < controls_rect(0).x + controls_rect(0).w / 2.f ? left : right);
				return press_controls(m, cross);
			}
		return effect::none;
	}

	effect controller::pointer_top(model& m, float x, float y, bool click)
	{
		const auto rows = shown_entries(m);
		const auto count = static_cast<std::uint32_t>(rows.size());
		for (std::uint32_t i = 0; i < count; ++i)
		{
			const auto plate = m.online ? online_entry_rect(i, m.delay.side) : entry_rect(i, count);
			if (!plate.contains(x, y))
				continue;
			if (!focusable(m, rows[i]))
				return effect::none;
			if (top_focus != static_cast<std::uint32_t>(rows[i]))
			{
				top_focus = static_cast<std::uint32_t>(rows[i]);
				++revision;
			}
			if (!click)
				return effect::none;
			if (!notice.empty())
				notice.clear();
			if (rows[i] == entry::delay && m.online)
			{
				for (const bool forward : {false, true})
					if (delay_arrow_rect(plate, m.delay.side, forward).contains(x, y))
						return press_top(m, forward ? right : left);
				return effect::none;
			}
			return rows[i] == entry::online_strip ? activate(m, row::online_strip) : pick(rows[i]);
		}
		return effect::none;
	}

	effect controller::pointer_dropdown(model& m, row r, float x, float y, bool click)
	{
		const auto list = options(m, r);
		const auto count = static_cast<std::uint32_t>(list.size());
		const float top = stack_top(m, r, count);
		for (std::uint32_t j = 0; j < count; ++j)
		{
			if (!option_rect(top, j).contains(x, y))
				continue;
			if (option_focus != j)
			{
				option_focus = j;
				++revision;
			}
			return click ? choose_option(m, r, list[j]) : effect::none;
		}
		if (click)
		{
			dropdown = false;
			++revision;
		}
		return effect::none;
	}

	effect controller::pointer(model& m, float x, float y, bool click)
	{
		if (!open || leaving)
			return effect::none;
		if (level != page::top || !m.online)
		{
			const auto menu = overlay_canvas::across(display_shape::requested(), overlay_canvas::menu_line);
			x = menu.layout_x(x);
			y = menu.layout_y(y);
		}
		if (level == page::controls)
			return pointer_controls(m, x, y, click);
		if (level == page::top)
			return dropdown ? pointer_dropdown(m, row::online_strip, x, y, click) : pointer_top(m, x, y, click);
		const row r = focused(m);
		if (dropdown)
			return pointer_dropdown(m, r, x, y, click);
		if (r == row::volume)
		{
			for (const bool forward : {false, true})
			{
				if (!stepper_rect(forward).contains(x, y))
					continue;
				return click ? step(m, row::volume, forward) : effect::none;
			}
		}
		const auto rows = settings_rows(m);
		for (std::uint32_t i = 0; i < rows.size(); ++i)
		{
			if (!row_rect(i, static_cast<std::uint32_t>(rows.size())).contains(x, y))
				continue;
			if (focus != i)
			{
				focus = i;
				++revision;
			}
			return click ? activate(m, rows[i]) : effect::none;
		}
		return effect::none;
	}
} // namespace pbd::settings_menu
