#include "Emu/PBD/core/display/pbd_game_host_policy.h"

#include "Emu/PBD/core/display/pbd_online_strip.h"
#include "Emu/PBD/core/util/pbd_env_parse.h"

#include <array>
#include <utility>

namespace pbd::game_host
{
	namespace
	{
		// The commands that are one word on the wire; audio and strip also carry values.
		constexpr std::array<std::pair<std::string_view, control>, 7> control_words{{{"close", control::close}, {"resize", control::resize},
			{"launcher", control::launcher}, {"game", control::game}, {"visible", control::visible}, {"recover", control::recover},
			{"escape", control::escape}}};

		// The next word of a command; `rest` goes on after the space that ends it.
		std::string_view take_word(std::string_view& rest)
		{
			const auto space = rest.find(' ');
			const auto word = rest.substr(0, space);
			rest = space == std::string_view::npos ? std::string_view{} : rest.substr(space + 1);
			return word;
		}

		// A number as the launcher writes it: decimal digits without a sign, a space or a leading zero.
		bool read_number(std::string_view text, std::uint32_t& value)
		{
			return pbd::env::parse_u32_decimal(text, value) && (text.size() == 1 || text.front() != '0');
		}

		// "<choice> <revision>"
		control parse_strip(std::string_view values, strip_control* out)
		{
			const auto choice = take_word(values);
			std::uint32_t revision = 0;
			if (!pbd::online_strip::known(choice) || !read_number(values, revision) || !revision)
				return control::none;
			if (out)
				*out = {choice, revision};
			return control::strip;
		}

		// "<volume 0-100> <0 or 1: muted> <revision>"
		control parse_audio(std::string_view values, audio_control* out)
		{
			const auto volume_text = take_word(values);
			const auto muted = take_word(values);
			std::uint32_t volume = 0, revision = 0;
			if (!read_number(volume_text, volume) || volume > 100 || (muted != "0" && muted != "1") ||
				!read_number(values, revision) || !revision)
				return control::none;
			if (out)
				*out = {static_cast<int>(volume), muted == "1", revision};
			return control::audio;
		}
	} // namespace

	bool fullscreen_key(bool f11, bool modified)
	{
		return f11 && !modified;
	}

	bool escape_key(bool f11, bool shift, bool other_modifiers)
	{
		return f11 && shift && !other_modifiers;
	}

	bool can_show_frame(bool first_frame, bool presentation_allowed)
	{
		return first_frame && presentation_allowed;
	}

	std::string_view control_response(control action, bool accepted, bool verified_visible, bool player_in_front,
		bool check_pending)
	{
		if (!accepted)
			return "ERR\n";
		if (action != control::visible || verified_visible)
			return "OK\n";
		if (check_pending)
			return "NO PENDING\n";
		return player_in_front ? "NO FRONT\n" : "NO\n";
	}

	bool recovery_skipped(bool screen_checking, bool window_verified)
	{
		return screen_checking && window_verified;
	}

	window_repair plan_window_repair(bool minimized, bool hidden, bool on_a_monitor, bool maximized, bool full_screen)
	{
		return {minimized || hidden, !on_a_monitor && !maximized && !full_screen};
	}

	hand_back plan_hand_back(bool game_in_front, bool launcher_in_front, bool launcher_busy, bool button_down)
	{
		if (game_in_front || !launcher_in_front)
			return hand_back::none;
		return launcher_busy || button_down ? hand_back::later : hand_back::now;
	}

	std::string printable_ascii(std::wstring_view text)
	{
		std::string out;
		out.reserve(text.size());
		for (const wchar_t c : text)
			out += c >= 32 && c < 127 && c != '[' && c != ']' && c != '|' ? static_cast<char>(c) : '?';
		return out;
	}

	control parse_control(std::string_view request, std::uint32_t token, audio_control* audio, strip_control* strip)
	{
		if (!token || request.size() > 127 || !request.starts_with("PBD1 ") || !request.ends_with('\n'))
			return control::none;
		request.remove_prefix(5);
		request.remove_suffix(1);
		std::uint32_t supplied = 0;
		if (!pbd::env::parse_u32_decimal(take_word(request), supplied) || supplied != token)
			return control::none;
		for (const auto& [word, action] : control_words)
			if (request == word)
				return action;
		const auto command = take_word(request);
		if (command == "strip")
			return parse_strip(request, strip);
		if (command == "audio")
			return parse_audio(request, audio);
		return control::none;
	}
} // namespace pbd::game_host
