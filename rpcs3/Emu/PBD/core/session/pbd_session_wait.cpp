#include "Emu/PBD/core/session/pbd_session_wait.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

namespace pbd::session_wait
{
	leave_read read_leave(std::chrono::milliseconds waited, leave_kind kind, std::uint16_t pad, leave_read previous,
		std::chrono::seconds after) noexcept
	{
		if (kind == leave_kind::none || waited < after)
			return {};
		leave_read out = previous;
		out.offered = true;
		out.chosen = false;
		out.held_ms = 0;
		if (!(pad & leave_button))
		{
			out.released = true;
			out.held_from.reset();
		}
		else if (out.released)
		{
			if (!out.held_from || waited < *out.held_from)
				out.held_from = waited;
			const auto held = waited - *out.held_from;
			out.held_ms = static_cast<std::uint32_t>(held >= leave_hold ? leave_hold.count() : held.count());
			out.chosen = held >= leave_hold;
		}
		return out;
	}

	std::string clean_name(std::string_view raw)
	{
		if (!pbd::json::valid_utf8(raw))
			return {};
		// Where the character after the one at `at` begins.
		const auto next = [](std::string_view text, std::size_t at)
		{
			do
				++at;
			while (at < text.size() && (static_cast<unsigned char>(text[at]) & 0xc0) == 0x80);
			return at;
		};
		const auto first = raw.find_first_not_of(' ');
		if (first == std::string_view::npos)
			return {};
		raw = raw.substr(first, raw.find_last_not_of(' ') - first + 1);
		constexpr std::string_view dots = "...";
		std::size_t count = 0, cut = 0;
		for (std::size_t at = 0, end = 0; at < raw.size(); at = end, ++count)
		{
			if (count == name_limit - dots.size())
				cut = at;
			end = next(raw, at);
			// UTF-8 sorts as its code points do: U+0000-001F, U+007F-009F and the line and paragraph separators.
			const auto character = raw.substr(at, end - at);
			if (character < " " || (character >= "\x7f" && character <= "\xc2\x9f") || character == "\xe2\x80\xa8" || character == "\xe2\x80\xa9")
				return {};
		}
		if (count > name_limit)
			return std::string(raw.substr(0, cut)).append(dots);
		return std::string(raw);
	}

	std::string elapsed(std::uint32_t waited_seconds)
	{
		const std::uint32_t rest = waited_seconds % 60;
		return std::to_string(waited_seconds / 60) + (rest < 10 ? ":0" : ":") + std::to_string(rest);
	}

	std::string title(std::string_view name, bool reconnecting)
	{
		if (reconnecting)
			return "RECONNECTING";
		constexpr auto unnamed = "WAITING FOR YOUR OPPONENT";
		// A lobby name comes directly from the set. Only the launcher's fallback has been cleaned already.
		const auto display = clean_name(name);
		if (display.empty())
			return unnamed;
		std::string shown = "WAITING FOR ";
		for (const char c : display)
		{
			// The display face only has printable ASCII. Never spell a different name with the remaining bytes.
			if (c < 0x20 || c > 0x7e)
				return unnamed;
			shown += c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
		}
		return shown;
	}

	const std::string& peer_name()
	{
		static pbd::configuration::decoded_switch<std::string> decoded;
		return decoded.get([](const auto& switches)
			{
				return clean_name(switches.read_utf8("PBD_PEER_NAME").value_or(""));
			});
	}
} // namespace pbd::session_wait
