#pragma once

#include "Emu/PBD/core/match/pbd_spectator_channel_model.h"
#include "Emu/PBD/core/match/pbd_spectator_mouse.h"

namespace pbd::spectator
{
	// verify_state's default for a difference playback goes on through: nothing is told of it.
	struct ignore_difference
	{
		void operator()(u32) const noexcept
		{
		}
	};

	class local_channel
	{
		std::filesystem::path m_directory;
		manifest m_identity;
		std::deque<frame> m_frames;
		struct posted_pad
		{
			u32 boundary = 0;
			std::array<std::uint16_t, 2> pads{};
		};
		std::optional<posted_pad> m_posted_pad;
		presentation m_presentation;
		u64 m_native_generation = 0, m_control_serial = 0, m_report_serial = 0;
		u32 m_packet_serial = 0, m_game = 0, m_origin = 0, m_receipt = 0, m_consumed = 0, m_checked = 0;
		// Each received packet not yet consumed to its end, oldest first: its consumed report goes out when the last of its
		// frames is executed. More than one is held only while the watched games read ahead (lookahead_frames).
		struct receipt
		{
			u32 serial = 0, through = 0;
			digest payload{};
		};
		std::deque<receipt> m_receipts;
		std::optional<u32> m_pbd_native_anchor;
		u32 watch_source_boundary(u32 boundary) const
		{
			if (m_identity.start_capsule.empty())
				return boundary;
			if (!m_pbd_native_anchor || boundary < *m_pbd_native_anchor || m_identity.source_origin >= maximum_boundary ||
				boundary - *m_pbd_native_anchor > maximum_boundary - m_identity.source_origin - 1)
				return ~0u;
			return m_identity.source_origin + 1 + boundary - *m_pbd_native_anchor;
		}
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
		picks fixed_picks() const
		{
			return m_load ? picks{m_load->selected.stage, m_load->selected.rows[0], m_load->selected.rows[1]} : m_identity.fixed();
		}
		bool m_round_required = false, m_from_start = false, m_direct_load = false;
		// The first difference this watch played on through (verify_state) has been told.
		bool m_hash_difference_noted = false;
		bool m_prepared = false, m_visible = false, m_reserved = false, m_ended = false, m_stopped = false, m_failed = false;
		// A drawn game ended the watch: the lobby replays it under its own number, which this process does not follow.
		bool m_draw_closed = false;
		std::string m_reason;
		// The watcher's own screen (pbd_spectator_ui): the last watch_ui and whether the current game's first fight has begun.
		// These only affect display and the watcher's own pad events.
		std::optional<spectator_ui::state> m_ui;
		spectator_ui::pad_reader m_pad;
		bool m_fought = false, m_screen_shown = false;
		// The in-game menu holds the watcher's controller (read_pad): the screen does not show meanwhile.
		bool m_menu = false;
		// Clicks on the watcher's screen still to press, one per read with a release read between, so two
		// clicks on one control are two presses.
		std::deque<std::uint16_t> m_clicks;
		bool m_click_held = false;
		std::uint16_t click_word(bool menu);
		u64 m_pad_serial = 0, m_preview_since = 0, m_notice_since = 0;
		// The arrival of the last waiting control that named the game this watch waits for (input_wait_outcome).
		std::optional<std::chrono::steady_clock::time_point> m_alive_at;
		std::optional<std::chrono::steady_clock::time_point> m_input_read_denied;
		bool ui_shown() const
		{
			return m_ui && m_screen_shown && !m_menu && m_visible && !m_presentation.hidden && !m_presentation.broadcast && healthy();
		}
		// The cover as draw() publishes it, without the watch's health (the strip asks for it on its own).
		bool covered() const
		{
			return !can_show() || m_presentation.hidden;
		}
		// The watcher's own turn in the lobby is on screen.
		bool turn_drawn() const
		{
			return spectator_ui::turn_shown(m_ui ? &*m_ui : nullptr, healthy());
		}
		void draw_ui();
		void draw()
		{
			auto shown = m_presentation;
			shown.hidden = shown.hidden || !can_show() || !healthy();
			publish_presentation(m_native_generation, shown);
			draw_ui();
		}
		// Selection can show only after exact native consumption. The first intro still requires its actual round-start confirmation.
		bool can_show() const
		{
			return m_visible || (m_from_start && !m_direct_load && m_consumed && !m_ended);
		}
		// An immutable file in the channel directory, published under its final name only when complete; an existing name is never
		// replaced.
		static bool write_new(const std::filesystem::path& destination, const std::filesystem::path& temporary, const std::string& text);
		// One watcher press for the launcher: spectator-pad-N.json, schema pbd-spectator-pad-1, with its own contiguous serial. A press
		// that cannot be written is dropped and the watch goes on; the next press takes the same serial.
		bool publish_pad(const spectator_ui::press& press);
		bool publish(std::string_view type, value payload);
		// A Rematch game loads straight into VS; both watch contracts follow it as long as the round call is checked.
		bool accept_rematch(const value& root, u32 game, bool round_required, const pbd::rematch::options* actual);
		void clear_game_presentation(u32 game);

		bool begin_game(const value& root, const pbd::rematch::options* actual_options);

		bool control_stop();

		bool control_game_state(const value& root);

		bool control_end_game(const value& root);

		bool control_game_picks(const value& root);

		bool control_presentation(const value& root);

		bool control_chat(const value& root);

		bool control_waiting(const value& root);

		bool control_watch_ui(const value& root);

		bool apply_control(const value& root, const pbd::rematch::options* actual_options);

		bool decode_frames(const std::uint8_t* bytes, u32 count, std::size_t stride, bool applied, std::deque<frame>& incoming);

	public:
		bool needs_round_state() const
		{
			return m_round_required;
		}
		auto take_rematch()
		{
			return std::exchange(m_rematch, std::nullopt);
		}
		local_channel(std::filesystem::path directory, manifest identity) : m_directory(std::move(directory)), m_identity(std::move(identity))
		{
			std::error_code ec;
			m_failed = !m_directory.is_absolute() || !std::filesystem::is_directory(m_directory, ec) || std::filesystem::is_symlink(m_directory, ec) || ec;
		}
		const manifest& identity() const
		{
			return m_identity;
		}
		u32 recorded_boundary(u32 boundary) const
		{
			return watch_source_boundary(boundary);
		}
		u32 watch_native_boundary(u32 source) const
		{
			if (m_identity.start_capsule.empty())
				return source;
			if (!m_pbd_native_anchor || source <= m_identity.source_origin || source > maximum_boundary ||
				source - m_identity.source_origin - 1 > maximum_boundary - *m_pbd_native_anchor)
				return ~0u;
			return *m_pbd_native_anchor + source - m_identity.source_origin - 1;
		}
		bool set_native_anchor(u32 boundary);
		bool healthy() const
		{
			return !m_failed && !m_stopped;
		}
		bool prepared() const
		{
			return m_prepared;
		}
		bool stopped() const
		{
			return m_stopped;
		}
		bool visible() const
		{
			return can_show() && !m_presentation.hidden && healthy();
		}
		bool game_active() const
		{
			return m_game && !m_ended;
		}
		const presentation& display() const
		{
			return m_presentation;
		}
		const std::string& reason() const
		{
			return m_reason;
		}
		u32 game() const
		{
			return m_game;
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
		u32 origin() const
		{
			return m_origin;
		}
		u32 consumed() const
		{
			return m_consumed;
		}
		std::optional<u32> following_scene() const
		{
			return m_reserved && m_frames.size() > 1 ? std::optional<u32>{m_frames[1].scene} : std::nullopt;
		}
		bool refuse(std::string_view reason);
		// Ends watching without a fault: reported as stopped with its reason, the cover keeps its notice, and the owner ends the
		// session as a user stop. Returns false like refuse, so every caller's stop path runs.
		bool close(std::string_view reason);
		bool draw_closed() const
		{
			return m_draw_closed;
		}
		// The launcher's last watch_ui (the VS cards take its set length and origins), and how many pad events were written.
		const std::optional<spectator_ui::state>& screen() const
		{
			return m_ui;
		}
		u64 pad_events() const
		{
			return m_pad_serial;
		}
		// When the last waiting control for the game this watch waits for arrived; none since that game's begin_game or before one.
		std::optional<std::chrono::steady_clock::time_point> alive_at() const
		{
			return m_alive_at;
		}
		// Whether the watch is between games: its last game ended (or none began yet) and no input of the next one is held.
		bool between_games() const
		{
			return (!m_game || m_ended) && m_frames.empty() && !m_reserved;
		}
		// Keep the watcher's screen up through a K.O., round results and reload once this game's first fight has begun.
		void observe_phase(u32 scene, std::optional<u32> pending)
		{
			m_fought = m_fought || (pending && spectator_ui::fight_on_screen(scene, *pending));
			const bool shown = pending && m_fought && pbd::supported_game::battle_scene(scene);
			if (shown == m_screen_shown)
				return;
			m_screen_shown = shown;
			draw_ui();
		}
		// One read of the watcher's controller word: presses become pad event files and move the chat highlight, never
		// the watched game's input. While the Esc menu holds the controller no press becomes an event. `hud`: the HUD button
		// (D-pad Up alone) is held; its press changes the view in this game and is never reported.
		void read_pad(std::uint16_t word, bool menu = false, bool hud = false);
		// All arguments are verified native facts from this owner callback, not manifest assertions.
		bool prepare(u64 native_generation, u32 owner, u32 boundary, u32 counter, std::string_view checkpoint, std::string_view emulator);
		bool poll_control(const pbd::rematch::options* actual_options = nullptr);
		template <typename Hash>
		bool poll_input(Hash hash, std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());
		// The throw break rule of the game being watched.
		const pbd::throw_break::lookahead_setting& throw_break_setting() const
		{
			return m_throw_break;
		}
		// How many frames past the running one the watcher holds: the throw break rule reads up to L ticks ahead, so a
		// tick runs only once its stream holds them.
		u32 lookahead_frames() const
		{
			if (m_round_required && !m_expected_round && !m_throw_break.any())
				return pbd::throw_break::max_lookahead;
			return std::max(m_throw_break.lookahead[0], m_throw_break.lookahead[1]);
		}
		std::optional<frame> reserve()
		{
			if (!healthy() || !m_prepared || !game_active() || m_frames.empty() || m_reserved ||
				(m_frames.size() <= lookahead_frames() && !(m_end && m_receipt == *m_end)))
				return {};
			m_reserved = true;
			return m_frames.front();
		}
		// The battle reads throw breaks after the two-port post released its reservation. Keep that tick's raw pad and
		// the held successors available until the next post; no input is available before the first reservation.
		std::optional<std::uint16_t> queued_pad(u32 boundary, u32 port) const
		{
			const u32 source = watch_source_boundary(boundary);
			if (!healthy() || !game_active() || (!m_reserved && !m_posted_pad) || port > 1 || source == ~0u)
				return {};
			if (m_posted_pad && m_posted_pad->boundary == source)
				return m_posted_pad->pads[port];
			for (const auto& item : m_frames)
				if (item.boundary == source)
					return item.pads[port];
			return {};
		}
		// The executed frame's hashes against the source's. A watch from a later game's start plays on through a
		// background-only difference unless its manifest asks for exact hashes.
		template <typename Noted = ignore_difference>
		bool verify_state(u32 boundary, u32 segment, u32 scene, u32 counter, u32 mask, const std::array<u64, 3>& combat, Noted noted = {});
		// The game's applied picks at its first intro. A fixed set must show its own picks; an in-game set shows whatever this game
		// chose (within the native bounds), checked against the lobby's report when one came first. They are this game's binding.
		bool expose(u32 owner, u32 boundary, u32 stage, u32 left, u32 right, u32 rounds, bool first_intro, const native_round* actual_round = nullptr);
		template <typename Row>
		bool commit(u32 owner, u32 pc, u32 boundary, const Row& row, const std::array<std::uint16_t, 2>& expected);
		// A drawn game ends with "outcome":"draw"; the lobby's replay of it ends the watch without a fault.
		bool end(u32 boundary, bool native_end, bool drawn = false);
		bool awaiting_end() const
		{
			return healthy() && !m_ended && m_end && m_consumed == *m_end && !m_reserved;
		}
	};
} // namespace pbd::spectator
