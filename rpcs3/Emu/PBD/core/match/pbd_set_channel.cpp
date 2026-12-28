#include "Emu/PBD/core/match/pbd_set_channel.h"

#include "Emu/PBD/core/match/pbd_set_event_payload.h"
#include "Emu/PBD/core/match/pbd_set_length.h"
#include "Emu/PBD/core/replay/pbd_start_capsule.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_file_host.h"

#include <chrono>
#include <cstddef>
#include <utility>

namespace pbd::set_channel
{
	// How long an event that the folder refuses is tried again, while the game plays on, before the channel gives up. The
	// same as a spectator's progress report gets.
	constexpr std::chrono::seconds event_patience{60};

	bool channel::fail(std::string code)
	{
		failed = true;
		failure = std::move(code);
		return false;
	}

	void channel::count_game(const decided_game& game)
	{
		for (std::size_t player = 0; player < 2; ++player)
		{
			if (game.rows[player] > max_character_row)
				continue;
			auto& counted = tally[player][game.rows[player]];
			const bool won = (player == 0) == (game.winner == side::left);
			(won ? counted.wins : counted.losses)++;
		}
	}

	void channel::carry_records(const command& applied, const std::optional<decided_game>& last)
	{
		using pbd::game_profile::shown;
		const bool chosen = in_game(session);
		if (last && chosen)
			count_game(*last);
		score final_score = session.games;
		if (last && !chosen)
			++(last->winner == side::left ? final_score.left : final_score.right);
		const std::array<std::uint32_t, 2> games{final_score.left, final_score.right};
		const std::array<fighter*, 2> players{&session.left, &session.right};
		for (std::size_t player = 0; player < 2; ++player)
		{
			auto& kept = *players[player];
			if (chosen)
			{
				if (applied.record_tables[player])
					kept.records = applied.record_tables[player];
				else if (kept.records)
					fold_games(*kept.records, tally[player], known_characters());
			}
			else if (applied.records[player])
				kept.record = applied.records[player];
			else if (kept.record)
				kept.record = game_record{shown(kept.record->wins, games[player]), shown(kept.record->losses, games[player ^ 1])};
		}
		tally = {};
	}

	result<std::string> channel::event_text(std::string_view type, json_value payload) const
	{
		const auto* capsule = payload.find("gameStartCapsule");
		const bool start_record = type == "game_started" && capsule && capsule->kind == json_kind::object;
		const auto at = pbd::file_host::utc_now();
		if (at.empty() || events.sent() >= max_safe_integer)
			return {{}, "invalid_event_envelope"};
		auto event = json_value::object({
			{"schema", json_value::string(std::string(schema_of(session)))},
			{"sessionId", json_value::string(session.session_id)},
			{"setId", json_value::string(session.set_id)},
			{"serial", json_value::number(events.sent() + 1)},
			{"at", json_value::string(at)},
			{"type", json_value::string(std::string(type))},
		});
		for (auto& field : payload.fields)
			event.fields.push_back(std::move(field));
		std::size_t nodes = start_record ? 2 * pbd::start_capsule::max_nodes : max_json_nodes;
		if (!reads_back(event, nodes, start_record ? pbd::start_capsule::max_string_bytes : 4096))
			return {{}, "invalid_event_payload"};
		auto text = serialize(event) + '\n';
		if (text.size() > max_file_bytes)
			return {{}, "invalid_event_payload"};
		return {std::move(text), {}};
	}

	channel::channel(const std::filesystem::path& root, manifest value, bool background)
		: session(std::move(value)), failed(!root.is_absolute()), failure(failed ? "relative_channel" : ""),
		  events({root, "set-event"}, background && !failed, event_patience), commands({root, "set-command"}, background && !failed)
	{
	}

	std::string channel::error() const
	{
		return events.error() ? events.error() : failure;
	}

	bool channel::flush() const noexcept
	{
		return events.flush();
	}

	bool channel::output_failed() const noexcept
	{
		return events.error();
	}

	result<command> channel::next_command(std::uint32_t current_game)
	{
		if (!healthy())
			return {{}, error()};
		const auto text = commands.next(std::chrono::steady_clock::now());
		if (!text.value)
			return {{}, text.error};
		return parse_command(*text.value, session, commands.taken() + 1, current_game);
	}

	bool channel::write_event(std::string_view type, json_value payload)
	{
		return publish_event(type, std::move(payload), true, 0);
	}

	bool channel::offer_event(std::string_view type, json_value payload, std::size_t reserve)
	{
		return publish_event(type, std::move(payload), false, reserve);
	}

	bool channel::publish_event(std::string_view type, json_value payload, bool required, std::size_t reserve)
	{
		if (!healthy())
			return false;
		if (payload.kind != json_kind::object)
			return fail("invalid_event_payload");
		for (const auto key : {"schema", "sessionId", "setId", "serial", "at", "type"})
			if (payload.find(key))
				return fail("event_envelope_collision");
		event_payload_reader rules{payload, session};
		if (!rules.valid(type))
			return fail("invalid_event_payload");
		const std::array reported{rules.stage, rules.left, rules.right};
		// A result names the fighters and stage its game started with; the next game_started may report new ones.
		if (in_game(session) && type == "game_result" && started_picks != reported)
			return fail("event_picks_changed");
		auto text = event_text(type, std::move(payload));
		if (!text.value)
			return fail(text.error);
		// Only watchers read these. A file of theirs that cannot be written must not hold back the events behind it, and the
		// launcher takes confirmed_inputs without inputs as the end of the game's stream.
		std::optional<std::string> stand_in;
		if (type == "confirmed_inputs" || type == "game_preparing")
			stand_in = event_text("confirmed_inputs", json_value::object({{"gameNumber", json_value::number(session.game_number)}})).value;
		if (const char* code = events.send(std::move(*text.value), reserve, std::move(stand_in)))
			return required && fail(code);
		if (in_game(session) && type == "game_started")
			started_picks = reported;
		return true;
	}

	bool channel::acknowledge(const command& applied)
	{
		if (!healthy() || applied.serial != commands.taken() + 1)
			return false;
		if (!write_event("command_applied", json_value::object({{"commandSerial", json_value::number(applied.serial)}})))
			return false;
		commands.take();
		return true;
	}

	bool channel::try_acknowledge(const command& applied)
	{
		if (!healthy() || applied.serial != commands.taken() + 1 ||
			!offer_event("command_applied", json_value::object({{"commandSerial", json_value::number(applied.serial)}})))
			return false;
		commands.take();
		return true;
	}

	bool channel::continue_naturally(const command& applied, const std::optional<decided_game>& confirmed)
	{
		if (!healthy() || applied.kind != command_kind::continue_game || applied.game_number != session.game_number + (applied.replay ? 0u : 1u) ||
			(applied.replay && (applied.games.left != session.games.left || applied.games.right != session.games.right)) ||
			applied.game_number != applied.games.left + applied.games.right + 1 || !acknowledge(applied))
			return false;
		session.game_number = applied.game_number;
		session.games = applied.games;
		if (!in_game(session) && applied.rematch)
			session.stage_id = applied.rematch->selected.stage;
		if (confirmed && !applied.replay && in_game(session))
			count_game(*confirmed);
		started_picks.reset();
		return true;
	}

	void channel::hold_rank(side player, std::uint32_t rank)
	{
		(player == side::left ? session.left : session.right).rank = rank;
	}

	void channel::hold_records(const command& applied)
	{
		if (applied.kind != command_kind::rank_stakes || in_game(session))
			return;
		if (applied.records[0])
			session.left.record = applied.records[0];
		if (applied.records[1])
			session.right.record = applied.records[1];
	}

	void channel::hold_characters(const row_characters& value)
	{
		characters = value;
	}

	std::array<std::optional<game_record>, 2> channel::shown_records(const std::array<std::uint32_t, 2>& rows) const
	{
		return pbd::set_channel::shown_records(session, tally, rows, known_characters());
	}

	std::array<std::optional<std::uint32_t>, 2> channel::shown_ranks(const std::array<std::uint32_t, 2>& rows) const
	{
		return {session.left.ranks ? std::optional{shown_rank(session.left, rows[0])} : std::nullopt,
			session.right.ranks ? std::optional{shown_rank(session.right, rows[1])} : std::nullopt};
	}

	bool channel::next_set(const command& applied, const std::optional<decided_game>& last)
	{
		const bool renamed = !applied.next_set_id.empty() && applied.next_set_id != session.set_id && !applied.next_match_id.empty() &&
		                     applied.next_match_id != session.match_id;
		if (!healthy() || applied.kind != command_kind::next_set || !renamed || applied.game_number != 1 || applied.games.left ||
			applied.games.right || applied.first_to_games < 1 || applied.first_to_games > set_length::max_first_to || !acknowledge(applied))
			return false;
		carry_records(applied, last);
		session.set_id = applied.next_set_id;
		session.match_id = applied.next_match_id;
		session.first_to_games = applied.first_to_games;
		session.game_number = 1;
		session.games = {};
		if (!in_game(session) && applied.rematch)
			session.stage_id = applied.rematch->selected.stage;
		if (applied.ranks[0])
			session.left.rank = *applied.ranks[0];
		if (applied.ranks[1])
			session.right.rank = *applied.ranks[1];
		if (applied.rank_tables[0])
			session.left.ranks = applied.rank_tables[0];
		if (applied.rank_tables[1])
			session.right.ranks = applied.rank_tables[1];
		started_picks.reset();
		return true;
	}

	std::optional<std::filesystem::path> requested_directory()
	{
		const auto* value = pbd::configuration::current().find_native("PBD_SET_CHANNEL");
		if (!value || !*value)
			return {};
		return std::filesystem::path(value);
	}

	bool set_screens_requested()
	{
		return requested_directory() || !pbd::configuration::current().path("PBD_MATCH_STANDBY_CHANNEL").empty();
	}
} // namespace pbd::set_channel
