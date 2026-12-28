#include "Emu/PBD/core/session/pbd_session_wait.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

namespace pbd::session_wait
{
	leave_read read_leave(std::chrono::milliseconds waited, leave_kind kind, std::uint16_t pad, leave_read previous) noexcept
	{
		if (kind == leave_kind::none || waited < leave_after)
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
		std::string kept;
		for (std::size_t at = 0, end = 0; at < raw.size(); at = end)
		{
			end = next(raw, at);
			// UTF-8 sorts as its code points do: U+0000-001F, U+007F-009F and the line and paragraph separators.
			const auto character = raw.substr(at, end - at);
			if (character < " " || (character >= "\x7f" && character <= "\xc2\x9f") || character == "\xe2\x80\xa8" || character == "\xe2\x80\xa9")
				continue;
			kept += character;
		}
		const auto first = kept.find_first_not_of(' ');
		if (first == std::string::npos)
			return {};
		kept = kept.substr(first, kept.find_last_not_of(' ') - first + 1);
		std::size_t end = 0;
		for (std::size_t characters = 0; characters < name_limit && end < kept.size(); ++characters)
			end = next(kept, end);
		kept.resize(end);
		return kept;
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
		std::string shown;
		for (const char c : name)
			if (c >= 0x20 && c <= 0x7e)
				shown += c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
		const auto first = shown.find_first_not_of(' ');
		return "WAITING FOR " + (first == std::string::npos ? std::string("YOUR OPPONENT") : shown.substr(first));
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
