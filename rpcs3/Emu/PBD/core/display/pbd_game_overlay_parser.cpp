#include "Emu/PBD/core/display/pbd_game_overlay.h"
#include "Emu/PBD/core/util/pbd_env_parse.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/game/pbd_game_profile.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <utility>

namespace pbd::game_overlay
{
	namespace
	{
		std::optional<std::string> decode(std::string_view input, std::size_t limit)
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
					const int hi = pbd::json::hex_digit(input[i + 1]), lo = pbd::json::hex_digit(input[i + 2]);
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
		std::size_t split(std::string_view value, std::array<std::string_view, N>& parts) noexcept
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

		// score=<first to>|<games>|<left name>|<right name>. A game after the set was decided, a side past the set's length or any
		// letter other than L and R refuses the file, so the dots can never show a score the set cannot have.
		std::optional<set_score> parse_score(std::string_view value)
		{
			std::array<std::string_view, 4> parts{};
			if (split(value, parts) != 4)
				return {};
			set_score out;
			out.present = true;
			if (!pbd::env::parse_u32_decimal(parts[0], out.first_to) || !out.first_to || out.first_to > max_score_first_to)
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
		std::optional<rank_result> parse_rank(std::string_view value)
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
			if (!pbd::env::parse_u32_decimal(parts[1], out.rank) || out.rank > pbd::game_profile::top_rank ||
				!pbd::env::parse_u32_decimal(parts[2], out.rating) || out.rating > max_rating || !pbd::env::parse_u32_decimal(change, magnitude) ||
				magnitude > static_cast<std::uint32_t>(max_rating_change))
				return {};
			out.change = negative ? -static_cast<std::int32_t>(magnitude) : static_cast<std::int32_t>(magnitude);
			return out;
		}

		// placing=<before>|<after>|<total>: a total of 1..10 sets, before <= after <= total, and at most the one set this panel
		// rated between them.
		std::optional<placing> parse_placing(std::string_view value)
		{
			std::array<std::string_view, 3> parts{};
			placing out;
			if (split(value, parts) != 3 || !pbd::env::parse_u32_decimal(parts[0], out.before) || !pbd::env::parse_u32_decimal(parts[1], out.after) ||
				!pbd::env::parse_u32_decimal(parts[2], out.total) || !out.total || out.total > pbd::game_profile::max_placement_sets ||
				out.before > out.after || out.after > out.total || out.after - out.before > 1)
				return {};
			out.present = true;
			return out;
		}

		// A plate token: r<0..34> a rank plate, p<done>/<total> a placement plate (a total of 1..10, done at most the total), -
		// none.
		std::optional<plate> parse_plate(std::string_view token)
		{
			plate out;
			if (token == "-")
				return out;
			if (token.size() >= 2 && token[0] == 'r')
			{
				out.shown = plate::kind::rank;
				if (!pbd::env::parse_u32_decimal(token.substr(1), out.rank) || out.rank > pbd::game_profile::top_rank)
					return {};
				return out;
			}
			const auto slash = token.find('/');
			if (token.size() < 4 || token[0] != 'p' || slash == std::string_view::npos)
				return {};
			out.shown = plate::kind::placing;
			if (!pbd::env::parse_u32_decimal(token.substr(1, slash - 1), out.done) || !pbd::env::parse_u32_decimal(token.substr(slash + 1), out.total) ||
				!out.total || out.total > pbd::game_profile::max_placement_sets || out.done > out.total)
				return {};
			return out;
		}

		// A field of printable ASCII only (a fighter's name as the game prints it), 0..limit bytes.
		std::optional<std::string> decode_ascii(std::string_view value, std::size_t limit)
		{
			auto text = decode(value, limit);
			if (!text || std::any_of(text->begin(), text->end(), [](char c)
							 {
								 return static_cast<unsigned char>(c) > 0x7e;
							 }))
				return {};
			return text;
		}

		// Reads the value of one line into the panel. Null, or why the value is refused.
		using field_reader = const char* (*)(snapshot&, std::string_view);

		bool read_flag(std::string_view value, bool& out)
		{
			out = value == "1";
			return value == "0" || value == "1";
		}
		// Whether `value` has exactly N fields.
		template <std::size_t N>
		bool fields(std::string_view value, std::array<std::string_view, N>& parts)
		{
			return split(value, parts) == N;
		}
		bool read_text(std::string_view value, std::size_t limit, std::string& out)
		{
			auto text = decode(value, limit);
			if (text)
				out = std::move(*text);
			return text.has_value();
		}
		bool read_words(std::string_view value, std::size_t limit, std::string& out)
		{
			return read_text(value, limit, out) && !out.empty();
		}

		// The panel itself.
		const char* read_generation(snapshot& out, std::string_view value)
		{
			return pbd::env::parse_unsigned(value, out.generation, UINT64_MAX, 10) && out.generation ? nullptr : "bad_generation";
		}
		const char* read_visible(snapshot& out, std::string_view value)
		{
			return read_flag(value, out.visible) ? nullptr : "bad_visible";
		}
		const char* read_kind(snapshot& out, std::string_view value)
		{
			constexpr std::array<std::pair<std::string_view, panel_kind>, 8> kinds{{{"menu", panel_kind::menu}, {"drawer", panel_kind::drawer},
				{"prompt", panel_kind::prompt}, {"text", panel_kind::text}, {"challenger", panel_kind::challenger},
				{"post_set", panel_kind::post_set}, {"choice_rejected", panel_kind::choice_rejected}, {"set_ended", panel_kind::set_ended}}};
			for (const auto& [name, kind] : kinds)
				if (value == name)
				{
					out.kind = kind;
					return nullptr;
				}
			return "bad_kind";
		}
		const char* read_command(snapshot& out, std::string_view value)
		{
			return pbd::env::parse_unsigned(value, out.command_serial, UINT64_MAX, 10) && out.command_serial ? nullptr : "bad_command";
		}
		const char* read_selected(snapshot& out, std::string_view value)
		{
			return pbd::env::parse_u32_decimal(value, out.selected) ? nullptr : "bad_selected";
		}
		const char* read_close(snapshot& out, std::string_view value)
		{
			return read_flag(value, out.close_on_action) ? nullptr : "bad_close";
		}
		const char* read_title(snapshot& out, std::string_view value)
		{
			return read_text(value, 80, out.title) ? nullptr : "bad_text";
		}
		const char* read_subtitle(snapshot& out, std::string_view value)
		{
			return read_text(value, 256, out.subtitle) ? nullptr : "bad_text";
		}
		const char* read_confirm(snapshot& out, std::string_view value)
		{
			return read_text(value, 40, out.confirm) ? nullptr : "bad_text";
		}
		const char* read_back(snapshot& out, std::string_view value)
		{
			return read_text(value, 40, out.back) ? nullptr : "bad_text";
		}
		// row=<0 or 1: can be chosen>|<label>|<note>, and |<help line>
		const char* read_row(snapshot& out, std::string_view value)
		{
			if (out.row_count >= max_file_rows)
				return "too_many_rows";
			std::array<std::string_view, 4> parts{};
			row next;
			const auto count = split(value, parts);
			if (count < 3 || count > 4 || !read_flag(parts[0], next.enabled))
				return "bad_row";
			if (!read_words(parts[1], 80, next.label) || !read_text(parts[2], 120, next.detail) || !read_text(parts[3], max_help_bytes, next.help))
				return "bad_row_text";
			out.rows[out.row_count++] = std::move(next);
			return nullptr;
		}

		// The set's score, players and games.
		const char* read_score(snapshot& out, std::string_view value)
		{
			auto score = parse_score(value);
			if (!score)
				return "bad_score";
			out.score = std::move(*score);
			return nullptr;
		}
		// <left>|<right>
		bool read_sides(std::string_view value, std::size_t limit, std::array<std::string, 2>& out)
		{
			std::array<std::string_view, 2> parts{};
			return fields(value, parts) && read_text(parts[0], limit, out[0]) && read_text(parts[1], limit, out[1]);
		}
		const char* read_fighters(snapshot& out, std::string_view value)
		{
			return read_sides(value, max_fighter_bytes, out.fighters) ? nullptr : "bad_fighters";
		}
		const char* read_next(snapshot& out, std::string_view value)
		{
			return read_sides(value, max_next_bytes, out.next) ? nullptr : "bad_next";
		}
		const char* read_you(snapshot& out, std::string_view value)
		{
			if (value != "L" && value != "R")
				return "bad_you";
			out.you = value[0];
			return nullptr;
		}
		// game=<number>|<L, R or D>|<the winner's rounds>|<the loser's rounds>|<stage>
		const char* read_game(snapshot& out, std::string_view value)
		{
			std::array<std::string_view, 5> parts{};
			game_line game;
			if (out.game_count >= max_game_lines || !fields(value, parts) || !pbd::env::parse_u32_decimal(parts[0], game.number))
				return "bad_game";
			const auto rounds = [](std::string_view text, std::uint32_t& count)
			{
				return pbd::env::parse_u32_decimal(text, count) && count <= 9;
			};
			if ((parts[1] != "L" && parts[1] != "R" && parts[1] != "D") || !rounds(parts[2], game.winner_rounds) ||
				!rounds(parts[3], game.loser_rounds) || !read_text(parts[4], max_stage_bytes, game.stage))
				return "bad_game";
			game.winner = parts[1][0];
			out.games[out.game_count++] = std::move(game);
			return nullptr;
		}
		const char* read_rank(snapshot& out, std::string_view value)
		{
			const auto rank = parse_rank(value);
			if (!rank)
				return "bad_rank";
			out.rank = *rank;
			return nullptr;
		}

		// The countdown, this player's choice and a dialog over the panel.

		// timer=<deadline>|<length>|<title>|<detail>|<0 or 1: the other player has answered>
		const char* read_timer(snapshot& out, std::string_view value)
		{
			std::array<std::string_view, 5> parts{};
			countdown timer;
			if (!fields(value, parts) || !pbd::env::parse_unsigned(parts[0], timer.deadline_ms, UINT64_MAX, 10) || !timer.deadline_ms)
				return "bad_timer";
			if (!pbd::env::parse_u32_decimal(parts[1], timer.total_ms) || !timer.total_ms || timer.total_ms > max_timer_total_ms)
				return "bad_timer";
			if (!read_words(parts[2], max_timer_title_bytes, timer.title) || !read_text(parts[3], max_timer_detail_bytes, timer.detail) ||
				!read_flag(parts[4], timer.ready))
				return "bad_timer";
			timer.present = true;
			out.timer = std::move(timer);
			return nullptr;
		}
		bool read_row_number(std::string_view value, std::optional<std::uint32_t>& out)
		{
			std::uint32_t row = 0;
			if (!pbd::env::parse_u32_decimal(value, row))
				return false;
			out = row;
			return true;
		}
		const char* read_countdown_row(snapshot& out, std::string_view value)
		{
			return read_row_number(value, out.countdown_row) ? nullptr : "bad_countdown_row";
		}
		const char* read_chosen(snapshot& out, std::string_view value)
		{
			return read_row_number(value, out.chosen) ? nullptr : "bad_chosen";
		}
		const char* read_status(snapshot& out, std::string_view value)
		{
			return read_text(value, max_status_bytes, out.status) ? nullptr : "bad_status";
		}
		// dialog=<message>|<detail>
		const char* read_dialog(snapshot& out, std::string_view value)
		{
			std::array<std::string_view, 2> parts{};
			if (!fields(value, parts) || !read_words(parts[0], max_dialog_message_bytes, out.question.message) ||
				!read_text(parts[1], max_dialog_detail_bytes, out.question.detail))
				return "bad_dialog";
			out.question.present = true;
			return nullptr;
		}
		// base=<0 or 1: could be chosen>|<label>|<note>
		const char* read_base(snapshot& out, std::string_view value)
		{
			std::array<std::string_view, 3> parts{};
			base_row under;
			if (out.base_count >= max_base_rows || !fields(value, parts) || !read_flag(parts[0], under.enabled) ||
				!read_words(parts[1], 80, under.label) || !read_text(parts[2], 120, under.note))
				return "bad_base";
			out.base[out.base_count++] = std::move(under);
			return nullptr;
		}

		// The Ranked notices; notice_rules() has the kind of panel and the lines each needs.
		const char* read_placing(snapshot& out, std::string_view value)
		{
			const auto placement = parse_placing(value);
			if (!placement)
				return "bad_placing";
			out.placement = *placement;
			return nullptr;
		}
		const char* read_rival(snapshot& out, std::string_view value)
		{
			return read_words(value, max_rival_bytes, out.rival) ? nullptr : "bad_rival";
		}
		// link=<bars>|<words>
		const char* read_link(snapshot& out, std::string_view value)
		{
			std::array<std::string_view, 2> parts{};
			if (!fields(value, parts) || !pbd::env::parse_u32_decimal(parts[0], out.link.bars) || out.link.bars > max_bars ||
				!read_words(parts[1], max_link_words_bytes, out.link.words))
				return "bad_link";
			out.link.present = true;
			return nullptr;
		}
		// card=<fighter>|<name>|<plate>
		const char* read_card(snapshot& out, std::string_view value)
		{
			std::array<std::string_view, 3> parts{};
			if (!fields(value, parts))
				return "bad_card";
			auto character = decode_ascii(parts[0], max_card_character_bytes);
			const auto shown = parse_plate(parts[2]);
			if (!character || !read_words(parts[1], max_card_name_bytes, out.card.name) || !shown)
				return "bad_card";
			out.card.present = true;
			out.card.character = std::move(*character);
			out.card.shown = *shown;
			return nullptr;
		}
		// ping=<bars>|<milliseconds>
		const char* read_ping(snapshot& out, std::string_view value)
		{
			std::array<std::string_view, 2> parts{};
			auto& ping = out.ping;
			if (!fields(value, parts) || !pbd::env::parse_u32_decimal(parts[0], ping.bars) || !ping.bars || ping.bars > max_bars ||
				!pbd::env::parse_u32_decimal(parts[1], ping.ms) || ping.ms > max_ping_ms)
				return "bad_ping";
			ping.present = true;
			return nullptr;
		}
		const char* read_pill(snapshot& out, std::string_view value)
		{
			out.placement_pill = value == "placement";
			return out.placement_pill ? nullptr : "bad_pill";
		}
		// opponent=<plate>|<rating, or - beside a placement plate>
		const char* read_opponent(snapshot& out, std::string_view value)
		{
			std::array<std::string_view, 2> parts{};
			if (!fields(value, parts))
				return "bad_opponent";
			const auto shown = parse_plate(parts[0]);
			if (!shown || shown->shown == plate::kind::none)
				return "bad_opponent";
			auto& rating = out.opponent.rating;
			const bool rated = pbd::env::parse_u32_decimal(parts[1], rating) && rating <= max_rating;
			if (shown->shown == plate::kind::rank ? !rated : parts[1] != "-")
				return "bad_opponent";
			out.opponent.shown = *shown;
			return nullptr;
		}

		struct panel_field
		{
			std::string_view key;
			field_reader read;
			const char* repeated;     // why a second line of this key is refused; null: the key may repeat
			bool needs_score = false; // the line says something about a set, whose score= must be there too
		};
		constexpr panel_field panel_fields[]{
			{"generation", read_generation, "bad_generation"},
			{"visible", read_visible, "bad_visible"},
			{"kind", read_kind, "duplicate_kind"},
			{"command", read_command, "bad_command"},
			{"selected", read_selected, "bad_selected"},
			{"close", read_close, "bad_close"},
			{"title", read_title, "duplicate_text"},
			{"subtitle", read_subtitle, "duplicate_text"},
			{"confirm", read_confirm, "duplicate_text"},
			{"back", read_back, "duplicate_text"},
			{"row", read_row, nullptr},
			{"score", read_score, "duplicate_score"},
			{"fighters", read_fighters, "bad_fighters", true},
			{"next", read_next, "bad_next", true},
			{"you", read_you, "bad_you", true},
			{"game", read_game, nullptr, true},
			{"rank", read_rank, "bad_rank"},
			{"timer", read_timer, "bad_timer"},
			{"countdown_row", read_countdown_row, "bad_countdown_row"},
			{"chosen", read_chosen, "bad_chosen"},
			{"status", read_status, "bad_status"},
			{"dialog", read_dialog, "bad_dialog"},
			{"base", read_base, nullptr},
			{"placing", read_placing, "bad_placing"},
			{"rival", read_rival, "bad_rival"},
			{"link", read_link, "bad_link"},
			{"card", read_card, "bad_card"},
			{"ping", read_ping, "bad_ping"},
			{"pill", read_pill, "bad_pill"},
			{"opponent", read_opponent, "bad_opponent"},
		};

		// The kind of panel and the other lines each Ranked notice needs.
		const char* notice_rules(const snapshot& out)
		{
			const bool post_set = out.kind == panel_kind::post_set, challenger = out.kind == panel_kind::challenger;
			if (out.placement.present && (!post_set || !out.you))
				return "bad_placing";
			if (out.opponent.shown.shown != plate::kind::none && (!post_set || !out.you || !out.score.present))
				return "bad_opponent";
			if (!out.rival.empty() && !out.you && !challenger)
				return "bad_rival";
			if (out.link.present && !post_set)
				return "bad_link";
			if (out.countdown_row && (!out.timer.present || *out.countdown_row >= out.row_count))
				return "bad_countdown_row";
			if (out.card.present && !challenger)
				return "bad_card";
			if (out.ping.present && !challenger)
				return "bad_ping";
			if (out.placement_pill && !challenger)
				return "bad_pill";
			return nullptr;
		}

		// Each game line names the game it was: the decided games before it plus one; a draw is played again under that number.
		// Together the lines tell the score.
		bool games_match_score(const snapshot& out)
		{
			std::string decided;
			for (std::uint32_t i = 0; i < out.game_count; i++)
			{
				const auto& game = out.games[i];
				if (game.number != decided.size() + 1 || (game.winner != 'D' && game.winner_rounds <= game.loser_rounds))
					return false;
				if (game.winner != 'D')
					decided += game.winner;
			}
			return decided == out.score.games;
		}

		// What the lines of a panel need of each other.
		const char* panel_rules(const snapshot& out)
		{
			// The row this player already chose cannot be chosen again; the others may stay open (a Rematch chosen while Next
			// opponent is still offered).
			if (out.chosen && (*out.chosen >= out.row_count || out.rows[*out.chosen].enabled))
				return "bad_chosen";
			if (const char* error = notice_rules(out))
				return error;
			if (out.base_count && !out.question.present)
				return "bad_base";
			if (out.game_count && !games_match_score(out))
				return "bad_game";
			if (out.visible && (out.title.empty() || (out.row_count && out.selected >= out.row_count)))
				return "bad_visible_panel";
			return nullptr;
		}
	} // namespace

	parse_result parse(std::string_view text)
	{
		if (text.size() > max_file_bytes)
			return {{}, "file_too_large"};
		if (pbd::env::take_line(text) != "PBD-MENU-1")
			return {{}, "bad_header"};
		snapshot out;
		bool visible_given = false, needs_score = false;
		std::array<bool, std::size(panel_fields)> seen{};
		while (!text.empty())
		{
			const auto line = pbd::env::take_line(text);
			if (line.empty())
				continue;
			const auto equals = line.find('=');
			if (equals == std::string_view::npos)
				return {{}, "bad_line"};
			const auto field = std::find_if(std::begin(panel_fields), std::end(panel_fields), [&](const auto& known)
				{
					return known.key == line.substr(0, equals);
				});
			if (field == std::end(panel_fields))
				return {{}, "unknown_key"};
			if (std::exchange(seen[static_cast<std::size_t>(field - std::begin(panel_fields))], true) && field->repeated)
				return {{}, field->repeated};
			if (const char* error = field->read(out, line.substr(equals + 1)))
				return {{}, error};
			visible_given |= field->key == "visible";
			needs_score |= field->needs_score;
		}
		if (!out.generation || !visible_given)
			return {{}, "missing_required"};
		if (needs_score && !out.score.present)
			return {{}, "missing_score"};
		if (const char* error = panel_rules(out))
			return {{}, error};
		return {std::move(out), {}};
	}
} // namespace pbd::game_overlay
