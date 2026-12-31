#include "Emu/PBD/core/display/pbd_clip_button.h"

#include <algorithm>
#include <bit>
#include <charconv>
#include <system_error>

namespace pbd::clips
{
	action gesture::update(bool pressed, std::uint64_t now_ms)
	{
		if (!armed)
		{
			armed = !pressed;
			return action::none;
		}
		if (pressed && !down)
		{
			down = true;
			held = false;
			since = now_ms;
		}
		if (pressed && !held && now_ms >= since && now_ms - since >= 1000)
		{
			held = true;
			return action::record;
		}
		if (!pressed && down)
		{
			down = false;
			return held ? action::none : action::save;
		}
		return action::none;
	}

	pad_button parse_pad_button(std::string_view text)
	{
		if (text == "home")
			return {pad_source::home};
		constexpr std::string_view raw = "button-";
		if (text.starts_with(raw) && text.size() > raw.size())
		{
			unsigned index = 0;
			const auto* end = text.data() + text.size();
			const auto [stop, error] = std::from_chars(text.data() + raw.size(), end, index);
			if (error == std::errc{} && stop == end)
				return {pad_source::raw, index};
		}
		return {};
	}

	std::uint32_t jobs_of(const controllers::layout& defaults, const controllers::layout& taught, unsigned index)
	{
		const controllers::binding button{controllers::binding::button, index};
		const auto is_button = [&](const std::optional<controllers::binding>& value)
		{
			return value && controllers::same_input(*value, button);
		};
		const bool retaught = std::any_of(taught.begin(), taught.end(), is_button);
		std::uint32_t jobs = 0;
		for (unsigned job = 0; job < controllers::count; ++job)
			if (taught[job] ? is_button(taught[job]) : !retaught && is_button(defaults[job]))
				jobs |= controllers::bit(job);
		return jobs;
	}

	bool reaches_select_or_start(std::uint32_t jobs, bool versus)
	{
		const auto game = controllers::bit(controllers::select) | controllers::bit(controllers::start) | controllers::bit(controllers::touchpad) |
		                  (versus ? controllers::bit(controllers::home) : 0u);
		return (jobs & game) != 0;
	}

	bool misc1_free(const controllers::layout& taught, const std::optional<controllers::binding>& misc1_input)
	{
		return std::none_of(taught.begin(), taught.end(), [&](const std::optional<controllers::binding>& value)
			{
				return value && misc1_input && controllers::same_input(*value, *misc1_input);
			});
	}

	bool pressed(const pad_button& choice, const pad_report& pad)
	{
		const auto down = [&](unsigned logical)
		{
			return (pad.buttons & controllers::bit(logical)) != 0;
		};
		const bool misc1 = pad.misc1 && misc1_free(pad.taught, pad.misc1_input);
		switch (choice.source)
		{
		case pad_source::capture: return misc1;
		case pad_source::home: return !pad.versus && down(controllers::home);
		case pad_source::raw:
			return choice.index < pad.raw.buttons.size() && pad.raw.buttons[choice.index] &&
			       !reaches_select_or_start(jobs_of(pad.defaults, pad.taught, choice.index), pad.versus);
		}
		return false;
	}

	bool home_opens_menu(const pad_button& choice, const controllers::layout& defaults, const controllers::layout& taught, bool versus, bool available)
	{
		if (versus || !available)
			return !versus;
		if (choice.source == pad_source::home)
			return false;
		if (choice.source != pad_source::raw)
			return true;
		const auto jobs = jobs_of(defaults, taught, choice.index);
		return !(jobs & controllers::bit(controllers::home)) || reaches_select_or_start(jobs, versus);
	}

	std::string prompt_name(const pad_button& choice, const pad_buttons& pad, const controllers::layout& defaults,
		const controllers::layout& taught, bool versus)
	{
		// MISC1 is the Share button on an Xbox pad, Capture on a Switch pad, the microphone button on a DualSense and the
		// Quick Access button on a Steam Deck, which is printed "...".
		const std::string misc1 = !pad.misc1                  ? "" :
		                          pad.family == "switch"      ? "Capture" :
		                          pad.family == "playstation" ? "Mute" :
		                          pad.family == "steamdeck"   ? "..." :
		                                                        "Share";
		const std::string home = pad.family == "playstation" ? "PS" : "Home";
		switch (choice.source)
		{
		case pad_source::capture: return misc1;
		case pad_source::home: return versus ? "" : home;
		case pad_source::raw:
		{
			const auto jobs = jobs_of(defaults, taught, choice.index);
			if (reaches_select_or_start(jobs, versus))
				return {};
			if (!jobs)
				return "Button " + std::to_string(choice.index + 1);
			const auto job = static_cast<unsigned>(std::countr_zero(jobs));
			if (job == controllers::home)
				return home;
			if (job >= controllers::up)
				return "{dpad:" + std::string(1, "udlr"[job - controllers::up]) + "}";
			return "{" + std::string(controllers::names[job]) + "}";
		}
		}
		return {};
	}

	bool pad_press_counts(bool can_show, bool parked, bool window_shown)
	{
		return can_show && !parked && window_shown;
	}
} // namespace pbd::clips
