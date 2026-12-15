#pragma once
#include "Emu/PBD/core/util/pbd_file_host.h"
#include <thread>
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

#include "Emu/PBD/core/match/pbd_set_event_payload.h"
#include "Emu/PBD/core/match/pbd_set_publication.h"
#include <memory>

namespace pbd::set_channel
{
	// A decided game as its sealed result names it: the rows both fighters played (left, right) and the winner. The PLAYER DATA
	// bar counts it once continue_game or next_set confirms it.
	struct decided_game
	{
		std::array<std::uint32_t, 2> rows{};
		side winner = side::left;
	};

	/** One emulation owner thread owns this object; a write failure poisons publication so later facts cannot overtake a gap. */
	class channel
	{
		std::filesystem::path directory;
		manifest session;
		std::uint64_t event_serial = 0, command_serial = 0;
		mutable std::optional<std::chrono::steady_clock::time_point> command_read_failure;
		bool failed = false;
		std::string failure;
		std::optional<bool> post_winner;
		// In-game selection: the stage and rows the current game's game_started reported. Its game_result must repeat them.
		std::optional<std::array<std::uint32_t, 3>> started_picks;
		// In-game selection: this set's confirmed games by the row each side played. Games before a mid-set manifest start are
		// not known here and are left out (display only; the records a later set names include them).
		set_tally tally{};
		// In-game selection: each row's base character from the game's table once read (hold_characters); until then another
		// costume of a character the record table does not name counts apart.
		std::optional<row_characters> characters;
		const row_characters* known_characters() const
		{
			return characters ? &*characters : nullptr;
		}
		bool fail(std::string code)
		{
			failed = true;
			failure = std::move(code);
			return false;
		}
		void count_game(const decided_game& game)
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
		// The next set's records: those next_set names, and for a player it names none, the finished set's record with this
		// set's games added, `last` (the set's deciding game) included. A player without a record keeps none.
		void carry_records(const command& applied, const std::optional<decided_game>& last)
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

		publication_result publish_file(std::uint64_t serial, const std::string& text) const
		{
			const auto destination = directory / ("set-event-" + std::to_string(serial) + ".json");
			const auto temporary = directory / (".set-event-" + std::to_string(serial) + "-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".tmp");
			return pbd::file_host::publish_set(destination, temporary, text);
		}
		// Declared last: background I/O joins while its immutable directory is still alive.
		std::unique_ptr<publication_writer<>> writer;
		std::unique_ptr<command_reader> reader;

	public:
		channel(std::filesystem::path root, manifest value, bool background = false) : directory(std::move(root)), session(std::move(value))
		{
			if (!directory.is_absolute())
			{
				failed = true;
				failure = "relative_channel";
			}
			if (background && !failed)
			{
				writer = std::make_unique<publication_writer<>>([this](std::uint64_t serial, const std::string& text)
					{
						return publish_file(serial, text);
					});
				reader = std::make_unique<command_reader>([this](std::uint64_t serial)
					{
						return detail::read_text(directory / ("set-command-" + std::to_string(serial) + ".json"));
					});
			}
		}
		const manifest& identity() const
		{
			return session;
		}
		std::string error() const
		{
			return writer && writer->error() ? writer->error() : failure;
		}
		std::uint64_t last_event() const
		{
			return event_serial;
		}
		std::uint64_t last_command() const
		{
			return command_serial;
		}
		bool healthy() const
		{
			return !failed && (!writer || !writer->error());
		}

		bool flush() const noexcept
		{
			return !writer || writer->flush(event_serial);
		}
		bool output_failed() const noexcept
		{
			return writer && writer->error();
		}

		result<command> next_command(std::uint32_t current_game) const
		{
			if (!healthy())
				return {{}, error()};
			auto text = reader ? reader->poll(command_serial + 1) :
			                     detail::read_text(directory / ("set-command-" + std::to_string(command_serial + 1) + ".json"));
			if (!text.value)
			{
				// An atomic rename on a Windows share can briefly retain the writer's exclusive handle.
				// Poll again without advancing the command; persistent denial still fails within one second.
				if (text.error == "read_failed")
				{
					const auto now = std::chrono::steady_clock::now();
					if (!command_read_failure)
						command_read_failure = now;
					if (now - *command_read_failure < std::chrono::seconds(1))
						return {{}, "unavailable"};
				}
				return {{}, text.error};
			}
			command_read_failure.reset();
			return parse_command(*text.value, session, command_serial + 1, current_game);
		}

		bool write_event(std::string_view type, json_value payload = json_value::object())
		{
			if (!healthy())
				return false;
			if (payload.kind != json_kind::object)
				return fail("invalid_event_payload");
			const bool known = type == "game_preparing" || type == "game_started" || type == "game_result" || type == "set_ended" || type == "post_set_choice" ||
			                   type == "between_games_ready" || type == "leave" || type == "confirmed_inputs" || type == "contract_error" || type == "command_applied";
			if (!known)
				return fail("unknown_event");
			for (const auto key : {"schema", "sessionId", "setId", "serial", "at", "type"})
				if (payload.find(key))
					return fail("event_envelope_collision");
			if (!valid_event_payload(type, payload, session, post_winner))
				return fail("invalid_event_payload");
			const auto* capsule = payload.find("gameStartCapsule");
			const bool capsule_start = type == "game_started" && capsule && capsule->kind == json_kind::object;
			std::optional<std::array<std::uint32_t, 3>> reported;
			if (in_game(session) && (type == "game_started" || type == "game_result"))
			{
				std::array<std::uint32_t, 3> picks{};
				if (!detail::number32(payload.find("stageId"), 0, max_stage_id, picks[0]) || !detail::number32(payload.find("leftCharacterRow"), 0, max_character_row, picks[1]) ||
					!detail::number32(payload.find("rightCharacterRow"), 0, max_character_row, picks[2]))
					return fail("invalid_event_payload");
				// A result names the fighters and stage its game started with; the next game_started may report new ones.
				if (type == "game_result" && started_picks != picks)
					return fail("event_picks_changed");
				reported = picks;
			}
			const auto at = utc_now();
			if (at.empty() || event_serial >= max_safe_integer)
				return fail("invalid_event_envelope");
			json_value event = json_value::object({{"schema", json_value::string(std::string(schema_of(session)))}, {"sessionId", json_value::string(session.session_id)},
				{"setId", json_value::string(session.set_id)}, {"serial", json_value::number(event_serial + 1)}, {"at", json_value::string(at)}, {"type", json_value::string(std::string(type))}});
			for (auto& field : payload.fields)
				event.fields.push_back(std::move(field));
			auto text = detail::serialize(event) + '\n';
			if (text.size() > max_file_bytes ||
				!detail::json_parser(text, capsule_start ? max_json_nodes * 4 : max_json_nodes, max_file_bytes,
					capsule_start ? 65536 : 4096)
					.parse()
					.value)
				return fail("invalid_event_payload");
			if (writer)
			{
				if (!writer->submit(event_serial + 1, std::move(text)))
					return fail("event_queue_full");
			}
			else if (const auto result = publish_file(event_serial + 1, text); !result.published)
				return fail(result.error);
			event_serial++;
			if (type == "game_started" && reported)
				started_picks = reported;
			return true;
		}

		/** Call after the command's effect succeeded. An acknowledgement cannot claim the effect of a refused command. */
		bool acknowledge(const command& applied)
		{
			if (!healthy() || applied.serial != command_serial + 1)
				return false;
			if (!write_event("command_applied", json_value::object({{"commandSerial", json_value::number(applied.serial)}})))
				return false;
			command_serial = applied.serial;
			if (applied.kind == command_kind::show_post_set)
				post_winner = applied.winner;
			return true;
		}

		// A confirmed VS continuation keeps the process, event cursor and set values; `confirmed` is the game the
		// command follows.
		bool continue_naturally(const command& applied, const std::optional<decided_game>& confirmed = std::nullopt)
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
			if (applied.rank_tables[0])
				session.left.ranks = applied.rank_tables[0];
			if (applied.rank_tables[1])
				session.right.ranks = applied.rank_tables[1];
			post_winner.reset();
			started_picks.reset();
			return true;
		}

		// The rank the stock rank-up screen gave `player` at the set's last knockout:
		// the records keep showing it at every later scene change. A next_set naming the player's rank replaces it.
		void hold_rank(side player, std::uint32_t rank)
		{
			(player == side::left ? session.left : session.right).rank = rank;
		}

		// The PLAYER DATA records a rank_stakes command names; each replaces the fighter's record from before this set.
		void hold_records(const command& applied)
		{
			if (applied.kind != command_kind::rank_stakes || in_game(session))
				return;
			if (applied.records[0])
				session.left.record = applied.records[0];
			if (applied.records[1])
				session.right.record = applied.records[1];
		}

		// Each row's base character as the game's table names it, which an in-game set's records group costumes by.
		void hold_characters(const row_characters& value)
		{
			characters = value;
		}
		bool knows_characters() const
		{
			return characters.has_value();
		}

		// What the PLAYER DATA bar shows in the current game, with the rows the fighters play.
		std::array<std::optional<game_record>, 2> shown_records(const std::array<std::uint32_t, 2>& rows) const
		{
			return pbd::set_channel::shown_records(session, tally, rows, known_characters());
		}

		// Only table-backed ranks participate in display agreement; fixed ranks stay in the set identity.
		std::array<std::optional<std::uint32_t>, 2> shown_ranks(const std::array<std::uint32_t, 2>& rows) const
		{
			return {session.left.ranks ? std::optional{shown_rank(session.left, rows[0])} : std::nullopt,
				session.right.ranks ? std::optional{shown_rank(session.right, rows[1])} : std::nullopt};
		}

		// Resolve the actual picks at a shared boundary before profiles and replay starts read the scalar ranks.
		void select_ranks(const std::array<std::uint32_t, 2>& rows)
		{
			session.left.rank = shown_rank(session.left, rows[0]);
			session.right.rank = shown_rank(session.right, rows[1]);
		}

		// A next set against the same opponent keeps the process, directory and cursors. The acknowledgement is written
		// under the old set's identity; everything after it belongs to the new set.
		bool next_set(const command& applied, const std::optional<decided_game>& last = std::nullopt)
		{
			const bool renamed = !applied.next_set_id.empty() && applied.next_set_id != session.set_id && !applied.next_match_id.empty() &&
			                     applied.next_match_id != session.match_id;
			if (!healthy() || applied.kind != command_kind::next_set || !renamed || applied.game_number != 1 || applied.games.left ||
				applied.games.right || applied.first_to_games < 1 || applied.first_to_games > 10 || !acknowledge(applied))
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
			post_winner.reset();
			started_picks.reset();
			return true;
		}
	};

	inline std::optional<std::filesystem::path> requested_directory()
	{
#ifdef _WIN32
		const wchar_t* value = pbd::configuration::current().find_wide("PBD_SET_CHANNEL");
#else
		const char* value = pbd::configuration::current().find("PBD_SET_CHANNEL");
#endif
		if (!value || !*value)
			return {};
		return std::filesystem::path(value);
	}

	// Whether the renderer needs the set's screens: a lobby set configured at launch, or a game held ready for one.
	inline bool set_screens_requested()
	{
		if (requested_directory())
			return true;
#ifdef _WIN32
		const wchar_t* value = pbd::configuration::current().find_wide("PBD_MATCH_STANDBY_CHANNEL");
#else
		const char* value = pbd::configuration::current().find("PBD_MATCH_STANDBY_CHANNEL");
#endif
		return value && *value;
	}
} // namespace pbd::set_channel
