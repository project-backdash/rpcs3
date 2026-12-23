#pragma once

// A peer match: the link to the other PC and the lobby set both PCs play.

#include "Emu/PBD/emulator/rollback/pbd_rollback_engine.h"
#include "Emu/PBD/platform/pbd_socket.h"
#include "Emu/PBD/core/session/pbd_mismatch_bundle.h"
#include "Emu/PBD/core/peer/pbd_peer_key_pipe.h"
#include "Emu/PBD/core/peer/pbd_peer_input_trace.h"
#include "Emu/PBD/core/peer/pbd_peer_log.h"
#include "Emu/PBD/core/peer/pbd_set_delay.h"
#include "Emu/PBD/core/peer/pbd_peer_recovery.h"
#include "Emu/PBD/platform/pbd_peer_local_route.h"
#include "Emu/PBD/core/peer/pbd_prediction_limit.h"
#include "Emu/PBD/core/match/pbd_set_publication.h"
#include "Emu/PBD/emulator/customs/pbd_costume_select.h"
#include "Emu/PBD/core/match/pbd_player_plates.h"
#include "Emu/PBD/core/session/pbd_session_wait.h"

namespace pbd::session_runtime
{
	struct rx_packet
	{
		u64 arrival_us = 0;
		u64 auth_epoch = 0;
		pbd::peer_endpoint::endpoint source{};
		u16 size = 0;
		std::array<char, pbd::peer_auth::maximum_bytes> bytes{};
	};
	// The peer link: transport, pacing, confirmed hashes and input delay.
	struct peer_state
	{
		// This process owns port peer.role; the other port arrives over UDP, used after peer.delay from window_begin
		// and in lockstep before.
		bool enabled = false;
		u32 window_begin = 0;
		bool use_arrived = false; // PBD_PEER_USE_ARRIVED=1: an arrived remote value is usable at once
		u64 wait_ns = 0;          // PBD_PEER_WAIT_MS: wait this long for the current tick's remote input before predicting
		pbd::set_delay::choice delay_choice;
		u32 input_delay = 0; // PBD_PEER_INPUT_DELAY: owned input of tick t = device read of tick t-1-D, published D ahead
		// Pacing.
		s32 remote_newest = -1; // newest remote tick received so far
		u32 wait_skipped = 0;
		u32 wait_corrected_at = ~u32{0}; // boundary whose peer correction was triggered: its post-correction pass does not wait
		s32 remote_confirmed = -1;       // Newest tick the OTHER peer reports as confirmed (it holds all of this peer's ticks up to it)
		u64 remote_confirmed_us = 0;     // when that report last moved (or the first datagram arrived)
		u32 resend_toggle = 0;
		// Phase delay, on with the live controller: docs/design/netcode-phase-delay.md.
		bool phase_delay = true;
		u32 lock_delay = 0; // floor of L within the current lockstep phase (0 outside one)
		bool lock_phase = false;
		bool lock_at_select = false; // the current lockstep phase is character select (transit allowance capped at 30)
		// Predicted fight start (PBD_PEER_FIGHT_START) under the phase delay: docs/design/netcode-fight-start-prediction.md.
		u32 fight_start = 0;
		bool predict_fight_start = true;
		// The number the peer records print for the fight-start policy: 2 predicts, 0 does not.
		u32 fight_policy_number() const noexcept
		{
			return predict_fight_start ? 2 : 0;
		}
		// A live set with no input delay: the round's first fight tick as the game's round call names it (0 = none in
		// sight), used like fight_start. Written on first-run lockstep boundaries only.
		u32 round_start = 0;
		// Automatic delay uses the smallest opening round trip plus a jitter allowance, announced by role 0.
		// Sessions decide/apply at start + 30/+40; other runs at window_begin - 20/-4, before prediction begins.
		bool delay_auto = false, delay_applied = false;
		bool allow_auto_zero = false;            // PBD_PEER_ALLOW_AUTO_ZERO: the launcher measured sufficient rollback capacity on both PCs
		static constexpr u32 delay_auto_max = 3; // the largest delay the negotiation may choose
		// Fixed delays below 4 use opening delay 4, then switch through the same announcement as automatic delay.
		// The larger opening delay keeps lockstep from slowing to one tick per (one-way time / D).
		s32 delay_forced = -1;
		u32 delay_announce = 0; // decided delay + 1; 0 = not decided / not received
		// Per-seat delay (PBD_PEER_OPPONENT_DELAY, or the bind's delayRules): each PC opens at its own delay and the other's
		// is known to both from the handshake, so nothing is adopted. opponent_delay is the other seat's opening delay.
		bool seat_delay = false;
		u32 opponent_delay = 0;
		// The lowest delay this seat may change to (PBD_PEER_DELAY_FLOOR), and a set whose delay never changes (Ranked,
		// PBD_PEER_DELAY_LOCKED=1).
		u32 delay_floor = 0;
		bool delay_locked = false;
		// The other seat's newest reported delay + 1 and recent rollback + 1 (0 until one arrives), and the send time that
		// ordered them.
		u32 remote_reported = 0, remote_rollback = 0;
		u64 remote_reported_us = 0;
		// A locked set's checks of the other seat once its delay applies: reports of another delay than the agreed one, and
		// rollback boundaries whose observed lead was short of it twice in a row. Counted only.
		u32 delay_mismatch = 0, lead_short = 0, lead_short_run = 0;
		u32 lead_checked = ~u32{0};
		// Changes this seat made after the opening.
		u32 delay_steps = 0;
		// This PC's deepest correction over the current and the previous 120 boundaries, reported to the other seat.
		u32 depth_current = 0, depth_previous = 0, depth_window = 0;
		u32 session = 0; // PBD_PEER_SESSION: transport messages carry it; another session's packets fail the run.
		u32 role = 0, delay = 0, scan_from = 0, holds = 0, corrections = 0;
		u32 max_prediction = 0; // Hold once index - first_unusable reaches this (PBD_PEER_MAX_PREDICTION; default ring - 1).
		// The limit in force: max_prediction, or nearer while this peer leads a slower one.
		// Stepped once per boundary (limit_at); limit_waited says whether the last boundary waited at it.
		pbd::prediction_limit::state limit{};
		pbd::session_wait::input_stall stall;
		u32 limit_now = 0, limit_at = ~u32{0};
		bool limit_waited = false;
		u64 hold_ns = 0;
		s32 confirmed = -1, hash_checked = -1;
		// Received hashes for ticks not yet confirmed here, a ring of 16 by tick, checked once confirmed.
		std::array<u32, 16> pending_hash_tick{};
		std::array<std::array<u64, 3>, 16> pending_hash{};
		u32 hash_deferred = 0;
		const char* fault = nullptr;
		pbd::peer_log::buffered_file<pbd::peer_log::diagnostic_file> file;
		std::unique_ptr<pbd::peer_input_trace::queue<>> input_trace;
		std::unique_ptr<pbd::diagnostic_output> input_trace_file;
		// The transport: socket, addresses, authentication and the endpoint it learns.
		struct link_state
		{
			pbd::peer_auth::state auth;
#if defined(_WIN32) || defined(__linux__)
			std::optional<pbd::peer_key_pipe::descriptor> key_pipe;
#endif
			std::string auth_set_id;
			// Internet play: endpoint learning, round-trip measurement, scheduled input delay.
			bool learn_endpoint = false;                // PBD_PEER_LEARN_ENDPOINT=1: adopt the other peer's address:port from its messages
			bool relayed = false;                       // PBD_PEER_ROUTE=relay: the datagrams go through the relay (display only)
			pbd::peer_endpoint::shared_endpoint target; // current send target, IPv4 or IPv6 (network byte order)
			u32 endpoint_changes = 0;
			// Datagrams not from the current send target are dropped (and counted) before anything in them is read; learning
			// adopts a new address:port only until the first valid message from the target (learn once).
			std::atomic<bool> target_confirmed{false};
			u32 dropped_foreign = 0;
			u64 last_recv_send_us = 0, last_recv_at_us = 0; // newest sender timestamp received, and the local clock at receipt
			// LAN/internet: the other peer's IPv4 address or IPv6 literal, ASCII. Default loopback.
			std::array<char, 64> address{'1', '2', '7', '.', '0', '.', '0', '.', '1'};
			u32 local_port = 0, remote_port = 0;
			u16 relay_local_port = 0;
			u64 socket_handle = ~u64{0}, sent = 0, received = 0, duplicates = 0;
#if defined(_WIN32) || defined(__linux__)
			bool socket_started = false;
			pbd::peer_local_route::socket relay_socket;
			std::mutex socket_mutex;
			// Call only after the receiver and accepted owner callbacks have drained. End notices share this lock with close.
			void release_transport() noexcept
			{
				std::lock_guard socket_lock(socket_mutex);
				relay_socket.close();
				relay_local_port = 0;
				if (socket_handle != ~u64{0})
				{
					pbd::socket::close(static_cast<pbd::socket::handle>(socket_handle));
					socket_handle = ~u64{0};
				}
				if (socket_started)
				{
					pbd::socket::cleanup();
					socket_started = false;
				}
			}
#endif
			// The receiver thread's view of the other PC: its last valid datagram (session_clock microseconds) and whether it ended or
			// fell silent (peer_notice). Only the failstop receiver keeps them.
			std::atomic<u64> last_valid_us{0};
			// The receiver's silence-watch view of last_valid_us: zero while it watches no key (between keys, retired key,
			// finished set). The stall watch reads this one; a quit's leave rule keeps the last datagram time above.
			std::atomic<u64> watched_valid_us{0};
			std::atomic<bool> stop_noticed{false};
			// session-peer-stop.json is written once, by the receiver's watches or the record writer's stall watch, so the
			// host reads a single stop reason; the first record stands (write_peer_stop).
			std::mutex stop_mutex;
			std::atomic<bool> stop_recorded{false};
			std::atomic<bool> terminal_idle{false};
			pbd::peer_recovery::state recovery;
			std::unique_ptr<pbd::set_channel::command_reader> path_reader;
			u64 path_poll_us = 0;
			bool path_probe_turn = false;
		} link;
		// The receive thread, which stamps each datagram on arrival, and its queue.
		struct rx_state
		{
			std::mutex mutex;
			std::deque<rx_packet> queue;
			std::thread thread;
			std::atomic<bool> stop{false};
			std::atomic<u32> overflow{0};
		} rx;
		// Round-trip measurements.
		struct rtt_state
		{
			u64 last_us = 0, min_us = ~u64{0}, max_us = 0, sum_us = 0;
			u32 count = 0, logged = 0;
			std::array<u32, 128> ring{};
			u32 ring_count = 0;
		} rtt;
		// Time sync, frame advantage and their stalls.
		struct sync_state
		{
			u32 catchups = 0;
			// PBD_PEER_BALANCE, which the launcher sets; the peer header records it.
			// Advantage smooths own boundary minus the remote boundary advanced by message age and half the round trip.
			bool balance = false;
			double adv_ewma = 0.0;
			bool adv_valid = false;
			// Time sync: docs/design/netcode-time-sync.md.
			s32 remote_adv_milli = 0; // the other peer's smoothed advantage (its sign: + = IT is ahead), from its newest message
			bool remote_adv_valid = false;
			u32 evaluated = 0, slews = 0;
			u32 adv_sampled_at = ~u32{0};
			// Live boundaries that entered the hold loop, except the one just corrected (peer_end: wait_shallow_boundaries).
			u32 wait_shallow_boundaries = 0;
			// Stamps of the sync catch-up frame and of the opening alignment hold (see their sites).
			u32 last_catchup = 0, last_align = 0, align_holds = 0;
			s64 requested_us = 0;
			u32 last_stall = 0;
			u32 inputs_end = 0;         // every input of the other peer below this tick has arrived
			u32 remote_boundary = 0;    // the other peer's boundary in its newest message (newest tick - its input delay)
			u64 remote_boundary_us = 0; // when that message arrived
		} sync;
		// This PC's live controller input: the entry sample and the push model's fixed ticks.
		struct live_state
		{
			// Live controller plumbing: the owned pad port passes the real device value through instead of taking the input script
			// value. Off unless PBD_PEER_LIVE=1.
			bool enabled = false;
			bool pad_script = false; // A validated local pad-poll input script enters the ordinary sampled key ring.
			// Sample once on boundary entry, then freeze, publish and inject the word at tick b + D.
			// See docs/design/netcode-segment-barrier.md.
			u32 entry_consumed_through = 0;
			// Bootstrap sampling: handshake datagrams before boundary 0 publish no neutral owned ticks.
			bool bootstrap_sample = false;
			u32 assigned_through = 0; // newest tick whose owned value is fixed by the push model
			bool assigned_any = false;
			u32 fills = 0, redundant = 0, deferred = 0, forced = 0, shrinking = 0;
			u32 bootstrap_withheld = 0, bootstrap_admitted = 0;
			u16 suppress = 0;
			u32 predrops = 0, predrops_changed = 0, suppressed_values = 0;
			// Edges of buttons released inside the dropped window: docs/design/netcode-fight-start-prediction.md.
			u16 released = 0, edge_carry = 0;
			u32 edges_deferred = 0, beyond_script = 0;
			bool entry_consumed_any = false;
			u32 entry_merged = 0;
			// The entry sample: the input ring's newest word, frozen at boundary b's first entry and assigned to tick b
			// + D.
		} live;
	};
	// A lobby set: its channel, selection, select countdown, VS cards and standby.
	struct lobby_state
	{
		std::optional<std::filesystem::path> match_standby;
		std::optional<bool> match_spectator_from_start;
		bool local_standby_done = false;
		std::unique_ptr<pbd::set_channel::channel> channel;
		std::optional<pbd::player_plates::document> friend_plates;
		pbd::player_plates::plan friend_plan, friend_shown;
		std::unique_ptr<pbd::lobby_set::driver> set;
		std::unique_ptr<pbd::hidden_selection::driver> selection;
		pbd::rematch::native_load rematch;
		// The hidden selection holds the in-game menu's mute (game_overlay.audio_muted) while it runs.
		bool selection_audio_muted = false;
		// Fixed picks (PBD_LOBBY_PRESELECT=1) use the stock resource loader, behind the loading card. In-game sets use the
		// visible select and its countdowns; their repicks steer only the kept fighter and stage through lobby.selection.
		bool preselect = false;
		std::optional<pbd::select_timer::timer> select_timer;
		// The last local sample that composed the countdown band; a repeated source redraws nothing.
		std::optional<u32> select_band_source;
		// The launcher's vs_cards set command shows the VS cards. Until it arrives, or after it hid them, no VS
		// card is drawn.
		bool vs_cards_on = false;
		// A Ranked set's stakes from the launcher's rank_stakes set command, for the running set only: next_set
		// drops them until the new set's arrive.
		std::optional<pbd::rank_stakes::stakes> rank_stakes;
		// Stakes both peers announced at the last scene barrier, which plan the next game's rank screens; next_set clears them.
		std::optional<pbd::rank_stakes::stakes> agreed_stakes;
		bool vs_cards_shown = false; // the last composition was on a VS screen
		// Ranked notice state from the launcher's vs_cards and rank_stakes, and whether this game's VS screen and fight
		// have shown.
		pbd::set_channel::card_mode vs_mode = pbd::set_channel::card_mode::none;
		std::array<std::string, 2> vs_characters;
		std::array<std::optional<pbd::rank_stakes::placement>, 2> placements;
		bool game_replay = false, vs_seen = false, fight_seen = false, ignored_logged = false;
		// The PLAYER DATA numbers announced, shown and agreed at the last barrier that could change them.
		std::array<std::optional<pbd::game_profile::record>, 2> records_plan, records_shown;
		std::array<std::optional<u32>, 2> ranks_plan, ranks_shown;
		pbd::custom_wire::pair looks_shown;
		std::array<u32, 2> look_slots{};
		u32 look_slot_own = 0;
		std::array<pbd::costume_select::row, 2> costume_rows;
		bool records_agreed = true, records_ignored_logged = false;
		bool start_attempted = false;
		bool battle_seen = false;
		std::optional<pbd::set_channel::command> pending_command;
		u64 menu_generation = 0;
		session_clock::time_point next_poll{};
		// The first finish() caller saves the termination facts; finalization reads them after all callers have joined.
		pbd::lobby_set::end_facts end;
		std::atomic<bool> leave_decided{false};
	};
	struct peer_match
	{
		peer_state peer;
		lobby_state lobby;

		// A player may change their own delay in a lobby set (at the next round call) or with per-seat delay (at once, in
		// friend rooms too), with the live controller, once the opening delay is in effect, unless the set is locked.
		bool delay_changes() const noexcept
		{
			return (lobby.set || peer.seat_delay) && peer.live.enabled && peer.phase_delay && (!peer.delay_auto || peer.delay_applied);
		}
	};

	// The lowest delay a change may reach: the launcher's floor, raised to this seat's throw-break lookahead while that rule is
	// on, since a throw escape reads this seat's word that many ticks ahead.
	inline void refresh_delay_floor(peer_state& peer, const pbd::throw_break::session_state& rule) noexcept
	{
		peer.delay_choice.floor = std::max(peer.delay_floor, rule.on ? rule.peer_lookahead[peer.role & 1] : 0u);
	}

	// What the in-game menu and the status line show of this seat's delay.
	inline void publish_delay_board(const peer_match& match) noexcept
	{
		const auto& choice = match.peer.delay_choice;
		pbd::set_delay::publish({match.peer.input_delay, choice.pending ? std::max(choice.pending - 1, choice.floor) : match.peer.input_delay,
			choice.floor, match.delay_changes() || (match.peer.delay_locked && match.peer.live.enabled), match.peer.delay_locked,
			match.peer.seat_delay, match.peer.role & 1});
	}

	// The rows the record writer and the history may drop: a peer holds published rows until their hashes are checked;
	// without a peer, as for a watcher, they are final once published.
	inline u32 history_retired(const rollback_engine& engine, const peer_state& peer) noexcept
	{
		const u32 settled = peer.enabled ? static_cast<u32>(peer.hash_checked + 1) : engine.published.load(std::memory_order_acquire);
		if (engine.trace)
			return settled;
		return std::min(engine.written_through.load(std::memory_order_acquire), settled);
	}
} // namespace pbd::session_runtime
