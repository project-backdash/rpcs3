#pragma once

#include "Emu/PBD/core/match/pbd_set_commands.h"
#include "Emu/PBD/core/match/pbd_set_records.h"
#include "Emu/PBD/core/util/pbd_numbered_files.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace pbd::set_channel
{
	// A decided game as its sealed result names it: the rows both fighters played (left, right) and the winner. The PLAYER DATA
	// bar counts it once continue_game or next_set confirms it.
	struct decided_game
	{
		std::array<std::uint32_t, 2> rows{};
		side winner = side::left;
	};

	/** One emulation owner queues events. A blocked serial keeps its place ahead of all later facts. */
	class channel
	{
		manifest session;
		std::string failure;      // invalid channel, envelope or payload
		std::string send_failure; // a required event could not be queued or written
		numbered_files::outgoing_series events;
		numbered_files::incoming_series commands;
		bool command_blocked = false;
		std::uint64_t ending_serial = 0; // the result and its following set_ended or between_games_ready
		// The stage and rows the current game's game_started reported. Its game_result must repeat them.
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
		bool fail(std::string code);
		// An event that cannot be sent poisons the channel when it is `required`; a bad payload always does.
		bool publish_event(std::string_view type, json_value payload, bool required, std::size_t reserve);
		// The next set's records: those next_set names, and for a player it names none, the finished set's record with this
		// set's games added, `last` (the set's deciding game) included. A player without a record keeps none.
		void stage_records(command& next, const command& applied, const std::optional<decided_game>& last) const;

		// The next event's file: what every event names, then its payload. A game's own start record is larger than any other
		// payload.
		result<std::string> event_text(std::string_view type, json_value payload) const;

	public:
		// `background`: threads of their own read the commands and write the events.
		channel(const std::filesystem::path& root, manifest value, bool background = false);
		const manifest& identity() const
		{
			return session;
		}
		std::string error() const;
		std::uint64_t last_event() const
		{
			return events.sent();
		}
		std::uint64_t last_command() const
		{
			return commands.taken();
		}
		bool valid() const
		{
			return failure.empty();
		}
		bool healthy() const
		{
			return valid() && !output_failed();
		}

		bool flush() const noexcept;
		bool output_failed() const noexcept;
		bool retrying() const noexcept
		{
			return events.retrying();
		}
		bool ending_pending() const noexcept
		{
			return !events.published(ending_serial);
		}

		result<command> next_command(std::uint32_t current_game);

		bool write_event(std::string_view type, json_value payload = json_value::object());
		// The same for an event that may be left out or written later: false when it cannot be sent now, and the channel
		// stays as it was. `reserve`: places it leaves free in the queue.
		bool offer_event(std::string_view type, json_value payload, std::size_t reserve = 0);

		/** Call after the command's effect succeeded. An acknowledgement cannot claim the effect of a refused command. */
		bool acknowledge(const command& applied);
		// The same for a command that only changes what is shown. When the event cannot be written now the channel stays
		// as it was, and the command is read again.
		bool try_acknowledge(const command& applied);

		// A confirmed VS continuation keeps the process, event cursor and set values; `confirmed` is the game the
		// command follows.
		bool continue_naturally(const command& applied, const std::optional<decided_game>& confirmed = std::nullopt);

		// The rank the stock rank-up screen gave `player` at the set's last knockout:
		// the records keep showing it at every later scene change. A next_set naming the player's rank replaces it.
		void hold_rank(side player, std::uint32_t rank);

		// The PLAYER DATA records a rank_stakes command names; each replaces the fighter's record from before this set.
		void hold_records(const command& applied);

		// Each row's base character as the game's table names it, which an in-game set's records group costumes by.
		void hold_characters(const row_characters& value);
		bool knows_characters() const
		{
			return characters.has_value();
		}

		// What the PLAYER DATA bar shows in the current game, with the rows the fighters play.
		std::array<std::optional<game_record>, 2> shown_records(const std::array<std::uint32_t, 2>& rows) const;

		// Only table-backed ranks participate in display agreement; fixed ranks stay in the set identity.
		std::array<std::optional<std::uint32_t>, 2> shown_ranks(const std::array<std::uint32_t, 2>& rows) const;

		// A next set against the same opponent keeps the process, directory and cursors. The acknowledgement is written
		// under the old set's identity; everything after it belongs to the new set.
		bool next_set(const command& applied, const std::optional<decided_game>& last = std::nullopt);
	};

	// The folder PBD_SET_CHANNEL names, if any.
	std::optional<std::filesystem::path> requested_directory();
	// Whether the renderer needs the set's screens: a lobby set configured at launch, or a game held ready for one.
	bool set_screens_requested();
} // namespace pbd::set_channel
