#pragma once

#include "Emu/PBD/core/display/pbd_game_overlay_model.h"

namespace pbd::game_overlay
{
	namespace detail
	{
		inline bool parse_u64(std::string_view text, std::uint64_t& out) noexcept
		{
			if (text.empty())
				return false;
			const auto [tail, ec] = std::from_chars(text.data(), text.data() + text.size(), out);
			return ec == std::errc{} && tail == text.data() + text.size();
		}

		inline bool parse_u32(std::string_view text, std::uint32_t& out) noexcept
		{
			std::uint64_t wide = 0;
			if (!parse_u64(text, wide) || wide > 0xffffffffull)
				return false;
			out = static_cast<std::uint32_t>(wide);
			return true;
		}

		inline int hex(char c) noexcept
		{
			if (c >= '0' && c <= '9')
				return c - '0';
			if (c >= 'A' && c <= 'F')
				return c - 'A' + 10;
			if (c >= 'a' && c <= 'f')
				return c - 'a' + 10;
			return -1;
		}

		inline std::optional<std::string> decode(std::string_view input, std::size_t limit)
		{
			std::string out;
			out.reserve(input.size());
			for (std::size_t i = 0; i < input.size(); i++)
			{
				unsigned char c = static_cast<unsigned char>(input[i]);
				if (c == '%')
				{
					if (i + 2 >= input.size())
						return {};
					const int hi = hex(input[i + 1]), lo = hex(input[i + 2]);
					if (hi < 0 || lo < 0)
						return {};
					c = static_cast<unsigned char>((hi << 4) | lo);
					i += 2;
				}
				if (c < 0x20 || c == 0x7f || out.size() >= limit)
					return {};
				out.push_back(static_cast<char>(c));
			}
			return out;
		}

		// Splits a key's value at '|' into at most N fields; returns the field count, or N + 1 when there are more. A field's own bar
		// is percent-encoded.
		template <std::size_t N>
		inline std::size_t split(std::string_view value, std::array<std::string_view, N>& parts) noexcept
		{
			std::size_t count = 0;
			while (true)
			{
				if (count == N)
					return N + 1;
				const auto bar = value.find('|');
				parts[count++] = value.substr(0, bar);
				if (bar == std::string_view::npos)
					return count;
				value.remove_prefix(bar + 1);
			}
		}

		inline std::string_view take_line(std::string_view& text)
		{
			const auto end = text.find('\n');
			auto line = text.substr(0, end);
			if (!line.empty() && line.back() == '\r')
				line.remove_suffix(1);
			text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
			return line;
		}

		// score=<first to>|<games>|<left name>|<right name>. A game after the set was decided, a side past the set's length or any
		// letter other than L and R refuses the file, so the dots can never show a score the set cannot have.
		inline std::optional<set_score> parse_score(std::string_view value)
		{
			std::array<std::string_view, 4> parts{};
			for (std::size_t i = 0; i + 1 < parts.size(); i++)
			{
				const auto bar = value.find('|');
				if (bar == std::string_view::npos)
					return {};
				parts[i] = value.substr(0, bar);
				value.remove_prefix(bar + 1);
			}
			parts[3] = value;
			if (parts[3].find('|') != std::string_view::npos)
				return {}; // a name's own bar is percent-encoded
			set_score out;
			out.present = true;
			if (!parse_u32(parts[0], out.first_to) || !out.first_to || out.first_to > max_score_first_to)
				return {};
			std::uint32_t left = 0, right = 0;
			for (const char c : parts[1])
			{
				if (left == out.first_to || right == out.first_to)
					return {};
				if (c == 'L')
					left++;
				else if (c == 'R')
					right++;
				else
					return {};
			}
			out.games = std::string(parts[1]);
			auto left_name = decode(parts[2], max_score_name_bytes), right_name = decode(parts[3], max_score_name_bytes);
			if (!left_name || !right_name || left_name->empty() || right_name->empty())
				return {};
			out.left = std::move(*left_name);
			out.right = std::move(*right_name);
			return out;
		}

		// rank=<up|down|attained|same>|<rank index>|<rating>|<change>: the change is a whole number, signed or not ("+11", "11",
		// "-9").
		inline std::optional<rank_result> parse_rank(std::string_view value)
		{
			std::array<std::string_view, 4> parts{};
			rank_result out;
			if (split(value, parts) != 4)
				return {};
			if (parts[0] == "up")
				out.kind = rank_change::up;
			else if (parts[0] == "down")
				out.kind = rank_change::down;
			else if (parts[0] == "attained")
				out.kind = rank_change::attained;
			else if (parts[0] == "same")
				out.kind = rank_change::same;
			else
				return {};
			auto change = parts[3];
			const bool negative = !change.empty() && change.front() == '-';
			if (!change.empty() && (change.front() == '-' || change.front() == '+'))
				change.remove_prefix(1);
			std::uint32_t magnitude = 0;
			if (!parse_u32(parts[1], out.rank) || out.rank > max_rank_index || !parse_u32(parts[2], out.rating) || out.rating > max_rating ||
				!parse_u32(change, magnitude) || magnitude > static_cast<std::uint32_t>(max_rating_change))
				return {};
			out.change = negative ? -static_cast<std::int32_t>(magnitude) : static_cast<std::int32_t>(magnitude);
			return out;
		}

		// placing=<before>|<after>|<total>: a total of 1..10 sets, before <= after <= total, and at most the one set this panel
		// rated between them.
		inline std::optional<placing> parse_placing(std::string_view value)
		{
			std::array<std::string_view, 3> parts{};
			placing out;
			if (split(value, parts) != 3 || !parse_u32(parts[0], out.before) || !parse_u32(parts[1], out.after) || !parse_u32(parts[2], out.total) ||
				!out.total || out.total > max_placement_total || out.before > out.after || out.after > out.total || out.after - out.before > 1)
				return {};
			out.present = true;
			return out;
		}

		// A plate token: r<0..34> a rank plate, p<done>/<total> a placement plate (a total of 1..10, done at most the total), -
		// none.
		inline std::optional<plate> parse_plate(std::string_view token)
		{
			plate out;
			if (token == "-")
				return out;
			if (token.size() >= 2 && token[0] == 'r')
			{
				out.shown = plate::kind::rank;
				if (!parse_u32(token.substr(1), out.rank) || out.rank > max_rank_index)
					return {};
				return out;
			}
			const auto slash = token.find('/');
			if (token.size() < 4 || token[0] != 'p' || slash == std::string_view::npos)
				return {};
			out.shown = plate::kind::placing;
			if (!parse_u32(token.substr(1, slash - 1), out.done) || !parse_u32(token.substr(slash + 1), out.total) || !out.total ||
				out.total > max_placement_total || out.done > out.total)
				return {};
			return out;
		}

		// A field of printable ASCII only (a fighter's name as the game prints it), 0..limit bytes.
		inline std::optional<std::string> decode_ascii(std::string_view value, std::size_t limit)
		{
			auto text = decode(value, limit);
			if (!text || std::any_of(text->begin(), text->end(), [](char c)
							 {
								 return static_cast<unsigned char>(c) > 0x7e;
							 }))
				return {};
			return text;
		}
	} // namespace detail

}
