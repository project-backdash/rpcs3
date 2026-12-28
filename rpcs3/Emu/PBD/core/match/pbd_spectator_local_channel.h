#pragma once

// Plays a set of two other players in this game. The launcher writes the set's controls and the players' confirmed input
// into a private folder. The channel reads them, hands out one frame at a time, compares what this game did with what the
// players' games did, and reports how far it got. It has no network handle and never publishes fighter input.
// A packet that was read is not yet one that was played: only a completed update whose two pads were read back counts.

#include "Emu/PBD/core/match/pbd_rank_stakes.h"
#include "Emu/PBD/core/match/pbd_rematch.h"
#include "Emu/PBD/core/match/pbd_set_records.h"
#include "Emu/PBD/core/match/pbd_spectator_manifest.h"
#include "Emu/PBD/core/match/pbd_spectator_packet.h"
#include "Emu/PBD/core/match/pbd_spectator_presentation.h"
#include "Emu/PBD/core/match/pbd_spectator_reports.h"
#include "Emu/PBD/core/match/pbd_spectator_ui.h"
#include "Emu/PBD/core/practice/pbd_throw_break.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace pbd::spectator
{
	// How the wait for the players' next input stands. Between games the launcher's waiting controls move the deadline; a
	// real stall still ends the watch.
	enum class wait_outcome
	{
		waiting,
		buffer_timeout,
		source_stalled
	};
	// `from` is when the wait began and `alive` when the launcher last said that the players are still there.
	wait_outcome input_wait_outcome(std::chrono::steady_clock::time_point from, std::optional<std::chrono::steady_clock::time_point> alive,
		std::chrono::steady_clock::time_point now);
	const char* wait_reason(wait_outcome outcome);

	class local_channel
	{
		// Where the watch stands with the players' games. A set goes round from opening to ended or drawn once for each game.
		enum class game_phase : std::uint8_t
		{
			before_first, // no game has begun
			opening,      // begin_game was read; the game loads or is in its select
			playing,      // the game's first intro was read back and matched
			ended,        // the game was decided
			drawn,        // the game was drawn: the next one replays it under its number
			unscored      // the game ended and its score could not be read: the next one's load says whether it replays it
		};
		// How the watch itself ended. A stop is the player's or the launcher's; a refusal is a fault.
		enum class ending : std::uint8_t
		{
			none,
			stopped,
			refused
		};
		// Which control names the round that this game's first intro must show, as the players' games made it.
		enum class round_check : std::uint8_t
		{
			none,
			from_begin, // begin_game does
			from_later  // a watch from the start of the select, where only a later game_witness can
		};
		// The watched game's fights on this screen, for the watcher's own controls.
		enum class fights : std::uint8_t
		{
			none_yet,
			on_screen,
			off_screen // a K.O., a result or a load after the first fight
		};
		struct posted_pad
		{
			u32 boundary = 0;
			std::array<std::uint16_t, 2> pads{};
		};
		// A received packet not yet consumed to its end.
		struct receipt
		{
			u32 serial = 0, through = 0;
			digest payload{};
		};
		// What a begin_game control says about its game.
		struct game_start
		{
			// The first game of the watch, and one that the start capsule opens in the middle of its set.
			bool first = false, capsule = false;
			u32 number = 0, origin = 0;
			u64 capsule_epoch = 0; // counts on from one set to the next
			// The picks the players have agreed on. A fixed set's game repeats the set's picks. An in-game set's game may name none
			// yet, as they are chosen in its select; those it names must be the ones its first intro shows.
			std::optional<picks> reported;
			std::optional<native_round> round;
			round_check check = round_check::none;
			pbd::throw_break::lookahead_setting throw_break;
		};

		manifest m_identity;
		report_writer m_reports;
		numbered_files::incoming_series m_controls, m_packets;
		game_phase m_phase = game_phase::before_first;
		ending m_ending = ending::none;
		std::deque<frame> m_frames;
		std::optional<posted_pad> m_posted_pad;
		presentation m_presentation;
		u64 m_native_generation = 0;
		u32 m_game = 0, m_origin = 0, m_receipt = 0, m_consumed = 0, m_checked = 0;
		// Oldest first: a packet's consumed report goes out when the last of its frames is executed. More than one is held only
		// while the watched games read ahead (lookahead_frames).
		std::deque<receipt> m_receipts;
		std::optional<u32> m_native_anchor;
		std::optional<u32> m_end;
		std::optional<native_round> m_expected_round;
		// This game's picks: what the lobby reported for it (begin_game or a game_picks marker, whichever came), and what the game
		// applied at its first intro. Whichever arrives second is checked against the first; the intro never waits for a report.
		std::optional<picks> m_reported_picks, m_applied_picks;
		u64 m_rematch_epoch = 0;
		std::optional<std::pair<pbd::rematch::load, pbd::rematch::sealed_state>> m_rematch;
		// This game's Rematch load, if it has one: what its picks must keep.
		std::optional<pbd::rematch::load> m_load;
		// The values the players' games wrote for the stock Ranked screens (begin_game's rankScreens), written the same here.
		std::optional<pbd::rank_stakes::game_values> m_rank_screens;
		std::array<pbd::set_channel::fighter, 2> m_rank_profiles;
		bool m_has_rank_profiles = false;
		// The throw break rule this game runs with, as the players' game_started names it: from its
		// begin_game, or from its game_witness where a selection stream began the game before the agreed delay was applied.
		pbd::throw_break::lookahead_setting m_throw_break;
		round_check m_round_check = round_check::none;
		// This game loads straight into its VS screen, so there is no select to show.
		bool m_direct_load = false;
		// The region of the first difference this watch played on through, until the session takes it for its log.
		std::optional<u32> m_hash_difference;
		bool m_hash_difference_told = false;
		// The session took the first held frame and has not committed it yet.
		bool m_reserved = false;
		u32 m_games_begun = 0;
		std::string m_reason;
		// The watcher's own screen (pbd_spectator_ui): the last watch_ui and the current game's fights. These only affect
		// display and the watcher's own pad events.
		std::optional<spectator_ui::state> m_ui;
		spectator_ui::pad_reader m_pad;
		fights m_fights = fights::none_yet;
		// The in-game menu holds the watcher's controller (read_pad): the screen does not show meanwhile.
		bool m_menu = false;
		// Clicks on the watcher's screen still to press, one per read with a release read between, so two
		// clicks on one control are two presses.
		std::deque<std::uint16_t> m_clicks;
		bool m_click_held = false;
		u64 m_preview_since = 0, m_notice_since = 0;
		// What this watch first left out because it cannot be shown (leave_out), until the session takes it for its log.
		const char* m_left_out = nullptr;
		bool m_left_out_told = false;
		// The arrival of the last waiting control that named the game this watch waits for (input_wait_outcome).
		std::optional<std::chrono::steady_clock::time_point> m_alive_at;

		// The game this watch joined from its start capsule is being played, not a later one (a draw repeats its number).
		bool capsule_play() const
		{
			return m_games_begun == 1 && !m_identity.start_capsule.empty();
		}
		// The game's frame counter where a set starts from the clean character select: the start sync makes it from the seed.
		u32 clean_start_counter() const
		{
			return 0x80000000u | (m_identity.seed & 0x00ffffffu);
		}
		picks fixed_picks() const
		{
			return m_load ? picks{m_load->selected.stage, m_load->selected.rows[0], m_load->selected.rows[1]} : m_identity.fixed();
		}

		bool publish(std::string_view type, value details);

		// The watch's picture and the watcher's own screen over it.
		// Selection can show only after exact native consumption. The first intro still requires its actual round-start confirmation.
		bool can_show() const
		{
			return m_phase == game_phase::playing ||
			       (m_phase == game_phase::opening && m_round_check == round_check::from_later && !m_direct_load && m_consumed);
		}
		// The cover as draw() publishes it, without the watch's health (the strip asks for it on its own).
		bool covered() const
		{
			return !can_show() || m_presentation.hidden;
		}
		bool ui_shown() const
		{
			return m_ui && m_fights == fights::on_screen && !m_menu && m_phase == game_phase::playing && !m_presentation.hidden && !m_presentation.broadcast &&
			       healthy();
		}
		// The watcher's own turn in the lobby is on screen.
		bool turn_drawn() const
		{
			return spectator_ui::turn_shown(m_ui ? &*m_ui : nullptr, healthy());
		}
		void draw_ui();
		void draw();
		// The watch is over: the cover takes the screen back.
		void draw_end();
		std::uint16_t click_word(bool menu);
		// Chat, names and scores are only drawn, so one that cannot be shown is left out and the watch goes on.
		void leave_out(const char* what)
		{
			if (!std::exchange(m_left_out_told, true))
				m_left_out = what;
		}

		// The launcher's controls (pbd_spectator_channel_controls.cpp). Each returns false once the watch has ended.
		bool apply_control(const value& root, const pbd::rematch::options* actual_options, std::chrono::steady_clock::time_point now);
		bool begin_game(const value& root, const pbd::rematch::options* actual_options);
		// Why this begin_game does not open the game that comes next, or null.
		const char* read_game_start(const value& root, game_start& out) const;
		// A Rematch game loads straight into VS; both watch contracts follow it as long as the round call is checked.
		bool accept_rematch(const value& root, u32 game, bool round_required, const pbd::rematch::options* actual);
		void read_ranks(const value& root);
		void clear_game_presentation(u32 game);
		bool name_round(const value& root);
		bool end_game(const value& root);
		bool report_picks(const value& root);
		bool change_presentation(const value& root);
		bool add_chat(const value& root);
		bool keep_waiting(const value& root, std::chrono::steady_clock::time_point now);
		bool change_ui(const value& root);

		// Whether a packet is this set's next one and stays within the game.
		bool next_packet(const packet_header& header) const;
		// Why the first frame after the start capsule is not the one that follows it, or null.
		const char* capsule_entry_fault(const frame& first, std::span<const std::uint8_t, pbd::lobby_set::sync_record_bytes> facts) const;
		// Whether the game was given `expected` through this pad and read it back.
		template <typename Port>
		static bool read_back(const Port& port, std::uint16_t expected)
		{
			return port.injected && port.posted && port.stored_held_read && port.stored_rising_read && port.injected_r3 == expected &&
			       port.raw == expected && port.effective == expected && port.held == port.stored_held && port.rising == port.stored_rising;
		}
		// `whole` when the update ran to its end, `pads_read` for each pad that read_back.
		bool finish_frame(u32 owner, u32 pc, u32 boundary, bool whole, const std::array<bool, 2>& pads_read, const std::array<std::uint16_t, 2>& expected);

	public:
		// `background`: a thread of their own writes the reports (report_writer).
		local_channel(const std::filesystem::path& directory, manifest identity, bool background = false);

		// What this watch is and how it stands.
		const manifest& identity() const
		{
			return m_identity;
		}
		bool healthy() const
		{
			return m_ending == ending::none;
		}
		bool stopped() const
		{
			return m_ending == ending::stopped;
		}
		const std::string& reason() const
		{
			return m_reason;
		}
		// Ends the watch with a fault. Returns false, so a caller can return it.
		bool refuse(std::string_view reason);
		// Ends watching without a fault: reported as stopped with its reason, the cover keeps its notice, and the owner ends the
		// session as a user stop. Returns false like refuse, so every caller's stop path runs.
		bool close(std::string_view reason);
		// Waits until every report is on disk.
		bool flush() const noexcept
		{
			return m_reports.flush();
		}
		// All arguments are verified native facts from this owner callback, not manifest assertions.
		bool prepare(u64 native_generation, u32 owner, u32 boundary, u32 counter, std::string_view checkpoint, std::string_view emulator);
		bool prepared() const
		{
			return m_native_generation != 0;
		}

		// The watched game.
		u32 game() const
		{
			return m_game;
		}
		bool game_active() const
		{
			return m_phase == game_phase::opening || m_phase == game_phase::playing;
		}
		bool drawn() const
		{
			return m_phase == game_phase::drawn;
		}
		// The number of the game after this one: a drawn game's own number again.
		u32 next_game() const
		{
			return m_game + (drawn() ? 0 : 1);
		}
		// Whether `game` may be the one after this: without a score it may also be the replay of a draw.
		bool may_follow(u32 game) const
		{
			return game == next_game() || (m_phase == game_phase::unscored && game == m_game);
		}
		// Tells a drawn game from its replay, which has the same number.
		u32 games_begun() const
		{
			return m_games_begun;
		}
		// Whether the watch is between games: its last game ended (or none began yet) and no input of the next one is held.
		bool between_games() const
		{
			return !game_active() && m_frames.empty() && !m_reserved;
		}
		u32 consumed() const
		{
			return m_consumed;
		}
		const std::optional<pbd::rank_stakes::game_values>& rank_screens() const
		{
			return m_rank_screens;
		}
		bool has_rank_profiles() const
		{
			return m_has_rank_profiles;
		}
		std::array<u32, 2> player_ranks(const std::array<u32, 2>& rows) const
		{
			return {pbd::set_channel::shown_rank(m_rank_profiles[0], rows[0]), pbd::set_channel::shown_rank(m_rank_profiles[1], rows[1])};
		}
		// The throw break rule of the game being watched.
		const pbd::throw_break::lookahead_setting& throw_break_setting() const
		{
			return m_throw_break;
		}
		bool needs_round_state() const
		{
			return m_round_check != round_check::none;
		}
		auto take_rematch()
		{
			return std::exchange(m_rematch, std::nullopt);
		}

		// The players' input boundary that this game's boundary plays, and the other way round; ~0u where there is none. They
		// differ only in a watch that starts from a capsule, once its first boundary here is known (set_native_anchor).
		bool set_native_anchor(u32 boundary);
		u32 recorded_boundary(u32 boundary) const;
		u32 watch_native_boundary(u32 source) const;

		// The launcher's controls and the players' input, one file for each call. False once the watch has ended.
		bool poll_control(const pbd::rematch::options* actual_options = nullptr,
			std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());
		bool poll_input(packet_hash hash, std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());
		// When the last waiting control for the game this watch waits for arrived; none since that game's begin_game or before one.
		std::optional<std::chrono::steady_clock::time_point> alive_at() const
		{
			return m_alive_at;
		}

		// One frame of the game, in this order: take its input, compare the state before it, then commit the completed update.
		std::optional<frame> reserve();
		std::optional<u32> following_scene() const
		{
			return m_reserved && m_frames.size() > 1 ? std::optional<u32>{m_frames[1].scene} : std::nullopt;
		}
		// How many frames past the running one the watcher holds: the throw break rule reads up to L ticks ahead, so a
		// tick runs only once its stream holds them. The load after mode_init starts only when the next frame says that it did, so
		// that frame must be there too, also when it is the first of the next file.
		u32 lookahead_frames() const
		{
			if (needs_round_state() && !m_expected_round && !m_throw_break.any())
				return pbd::throw_break::max_lookahead;
			const u32 rule = std::max(m_throw_break.lookahead[0], m_throw_break.lookahead[1]);
			const bool before_load = !m_frames.empty() && m_frames.front().scene == supported_game::scene::mode_init;
			return before_load ? std::max(rule, 1u) : rule;
		}
		// The battle reads throw breaks after the two-port post released its reservation. Keep that tick's raw pad and
		// the held successors available until the next post; no input is available before the first reservation.
		std::optional<std::uint16_t> queued_pad(u32 boundary, u32 port) const;
		// The executed frame's hashes against the source's. A watch from a later game's start plays on through a
		// background-only difference unless its manifest asks for exact hashes.
		bool verify_state(u32 boundary, u32 segment, u32 scene, u32 counter, u32 mask, const std::array<u64, 3>& combat);
		// The region of the first difference the watch played on through, once for the whole watch.
		std::optional<u32> take_hash_difference()
		{
			return std::exchange(m_hash_difference, std::nullopt);
		}
		// The game's applied picks at its first intro. A fixed set must show its own picks; an in-game set shows whatever this game
		// chose (within the native bounds), checked against the lobby's report when one came first. They are this game's binding.
		bool expose(u32 owner, u32 boundary, u32 stage, u32 left, u32 right, u32 rounds, bool first_intro, const native_round* actual_round = nullptr);
		// `row` is the session's record of the update, and `expected` the words it posted to the two pads.
		template <typename Row>
		bool commit(u32 owner, u32 pc, u32 boundary, const Row& row, const std::array<std::uint16_t, 2>& expected)
		{
			const bool whole = row.entry_seen && row.completed && row.before_read && row.after_read && !row.failure &&
			                   (!row.soft || std::string_view(row.soft) == "session_neutral_input");
			return finish_frame(owner, pc, boundary, whole, {read_back(row.ports[0], expected[0]), read_back(row.ports[1], expected[1])}, expected);
		}
		bool awaiting_end() const
		{
			return healthy() && game_active() && m_end && m_consumed == *m_end && !m_reserved;
		}
		// A drawn game ends with "outcome":"draw"; the next game this watch follows is the lobby's replay of it.
		bool end(u32 boundary, bool native_end, bool drawn = false, bool scored = true);
		// What the two player records and the winner bytes say after a game.
		struct final_score
		{
			std::array<std::int32_t, 2> won{};
			std::optional<std::uint32_t> side; // the winner the bytes name, none for neither
		};
		// Ends the game once all its input is played, from whether the game left its fight and the score if it could be read.
		bool finish_game(u32 boundary, bool left_fight, const std::optional<final_score>& score);

		// The watcher's screen and controller.
		const presentation& display() const
		{
			return m_presentation;
		}
		bool visible() const
		{
			return can_show() && !m_presentation.hidden && healthy();
		}
		// The launcher's last watch_ui (the VS cards take its set length), and how many pad events were written.
		const std::optional<spectator_ui::state>& screen() const
		{
			return m_ui;
		}
		u64 pad_events() const
		{
			return m_reports.presses();
		}
		// What the watch left out, once for the whole watch; null when there is nothing to tell.
		const char* take_left_out()
		{
			return std::exchange(m_left_out, nullptr);
		}
		// Keep the watcher's screen up through a K.O., round results and reload once this game's first fight has begun.
		void observe_phase(u32 scene, std::optional<u32> pending);
		// One read of the watcher's controller word: presses become pad event files and move the chat highlight, never
		// the watched game's input. While the Esc menu holds the controller no press becomes an event. `hud`: the HUD button
		// (D-pad Up alone) is held; its press changes the view in this game and is never reported.
		void read_pad(std::uint16_t word, bool menu = false, bool hud = false);
	};
} // namespace pbd::spectator
