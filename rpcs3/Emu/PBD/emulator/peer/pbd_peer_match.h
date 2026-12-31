#pragma once

// A peer match: the link to the other PC and the lobby set both PCs play.

#include "Emu/PBD/emulator/rollback/pbd_rollback_engine.h"
#include "Emu/PBD/emulator/session/pbd_optional_worker.h"
#include "Emu/PBD/platform/pbd_socket.h"
#include "Emu/PBD/core/peer/pbd_confirmed_hash.h"
#include "Emu/PBD/core/peer/pbd_peer_key_pipe.h"
#include "Emu/PBD/core/peer/pbd_peer_log.h"
#include "Emu/PBD/core/peer/pbd_set_delay.h"
#include "Emu/PBD/core/peer/pbd_auto_delay.h"
#include "Emu/PBD/core/peer/pbd_peer_recovery.h"
#include "Emu/PBD/platform/pbd_peer_local_route.h"
#include "Emu/PBD/core/peer/pbd_prediction_limit.h"
#include "Emu/PBD/core/match/pbd_set_leave.h"
#include "Emu/PBD/core/util/pbd_numbered_files.h"
#include "Emu/PBD/emulator/customs/pbd_costume_select.h"
#include "Emu/PBD/core/match/pbd_player_plates.h"
#include "Emu/PBD/core/session/pbd_session_wait.h"
#include "Emu/PBD/core/game/pbd_game_profile.h"
#include "Emu/PBD/core/match/pbd_lobby_set_driver.h"
#include "Emu/PBD/core/match/pbd_select_timer.h"
#include "Emu/PBD/core/peer/pbd_peer_endpoint.h"
#include "Emu/PBD/emulator/match/pbd_hidden_selection.h"
#include "Emu/PBD/emulator/match/pbd_rematch_native.h"
#include "Emu/PBD/platform/pbd_peer_endpoint.h"

#include <chrono>
#include <functional>
#include <stop_token>
#include <thread>
#include <vector>

namespace pbd::session_runtime
{
	struct rx_packet
	{
		u64 arrival_us = 0;
		u64 auth_epoch = 0;
		u64 proposal = 0;
		pbd::peer_endpoint::endpoint source{};
		u16 size = 0;
		bool backlog = false;
		std::array<char, pbd::peer_auth::maximum_bytes> bytes{};

		bool by_path(const pbd::peer_recovery::state& recovery)
		{
			return recovery.allows(source, auth_epoch, arrival_us, &proposal);
		}
	};
	// The opening input delay. configured: the launched delay stands. deciding: the delay is chosen automatically and not yet in
	// effect. decided: that choice is in effect.
	enum class delay_opening : u8
	{
		configured,
		deciding,
		decided
	};
	// The peer link: transport, pacing, confirmed hashes and input delay. The game thread owns every field but three parts:
	// link, which says of its fields who uses them, rx, which the receive thread fills, and the records (file), which another
	// thread writes to disk.
	struct peer_state
	{
		// This process owns port peer.role; the other port arrives over UDP, used after peer.prediction.arrival_delay from
		// window_begin and in lockstep before.
		bool enabled = false;
		u32 window_begin = 0;
		u32 session = 0; // PBD_PEER_SESSION: transport messages carry it; another session's packets fail the run.
		u32 role = 0;
		// How far this PC runs ahead of the other one's inputs: which of them a boundary may use, how long it waits and holds
		// for them, and the corrections that follow.
		struct prediction_state
		{
			u32 arrival_delay = 0;
			bool use_arrived = false; // an arrived remote value is usable at once; off only by PBD_PEER_USE_ARRIVED=0
			u64 wait_ns = 0;          // PBD_PEER_WAIT_MS, 10 without it: wait this long for the current tick's remote input before predicting
			u32 wait_skipped = 0;
			std::optional<u32> wait_corrected_at; // boundary whose peer correction was triggered: its post-correction pass does not wait
			std::optional<u32> held_at;           // The last boundary that held for the other peer.
			u32 max_prediction = 0;               // Hold once index - first_unusable reaches this (PBD_PEER_MAX_PREDICTION; default ring - 1).
			// The limit in force: max_prediction, or nearer while this peer leads a slower one.
			// Stepped once per boundary (limit_at); limit_waited says whether the last boundary waited at it.
			pbd::prediction_limit::state limit{};
			pbd::session_wait::input_stall stall;
			u32 limit_now = 0;
			std::optional<u32> limit_at;
			bool limit_waited = false;
			u64 hold_ns = 0;
			u32 holds = 0, corrections = 0;
			// This PC's deepest correction over the current and the previous 120 boundaries, reported to the other seat.
			u32 depth_current = 0, depth_previous = 0, depth_window = 0;
		} prediction;
		// This seat's input delay and the other's: how each is chosen, announced and changed, and what a locked set counts.
		struct delay_state
		{
			pbd::set_delay::choice choice;
			pbd::set_delay::measurements samples;
			pbd::set_delay::round_exchange round;
			u32 input_delay = 0; // PBD_PEER_INPUT_DELAY: owned input of tick t = device read of tick t-1-D, published D ahead
			// Automatic delay uses the smallest opening round trip plus a jitter allowance, announced by role 0.
			// Sessions decide/apply at start + 30/+40; other runs at window_begin - 20/-4, before prediction begins.
			delay_opening opening = delay_opening::configured;
			bool allow_auto_zero = false; // PBD_PEER_ALLOW_AUTO_ZERO: the launcher measured sufficient rollback capacity on both PCs
			// Fixed delays below set_delay::opening_delay open at it, then switch through the same announcement as automatic delay.
			s32 forced = -1;
			u32 announce = 0; // decided delay + 1; 0 = not decided / not received
			// Named only with per-seat delay (PBD_PEER_OPPONENT_DELAY, or the bind's delayRules): each PC opens at its own delay
			// and the other's is known to both from the handshake, so nothing is adopted. It starts at the other seat's opening
			// delay and changes with subsequent agreements. Local steps above the agreed lookahead only change the report.
			std::optional<u32> opponent_delay;
			// The lowest delay this seat may change to (PBD_PEER_DELAY_FLOOR). choice.locked holds whether the set is locked against
			// manual changes (Ranked, PBD_PEER_DELAY_LOCKED=1).
			u32 floor = 0;
			// The other seat's newest reported delay + 1 and recent rollback + 1 (0 until one arrives), and the send time that
			// ordered them.
			u32 remote_reported = 0, remote_rollback = 0;
			u64 remote_reported_us = 0;
			// Reports can cross the agreement in either direction. Compare a report from the new interval only
			// after its first tick is reached here, and do not replace it with one from the previous interval.
			u32 remote_reported_at = 0, reports_from = 0;
			// A locked set's checks of the other seat once its delay applies: reports of another delay than the agreed one, and
			// rollback boundaries whose observed lead was short of it twice in a row. Counted only.
			u32 mismatch = 0, lead_short = 0, lead_short_run = 0;
			std::optional<u32> lead_checked; // the boundary last checked
			// Changes this seat made after the opening.
			u32 steps = 0;
		} delay;
		// The phase of play as the delay sees it: the lockstep phase and its floor, and where a fight or a round starts.
		struct phase_state
		{
			// The phase delay is on with the live controller (live.enabled): docs/design/netcode-phase-delay.md.
			u32 lock_delay = 0; // floor of L within the current lockstep phase (0 outside one)
			// The lockstep phase of the last assigned sample; character select caps its transit allowance at 30.
			enum class lockstep_phase : u8
			{
				none,
				select,
				other
			} lock = lockstep_phase::none;
			// Predicted fight start (PBD_PEER_FIGHT_START) under the phase delay: docs/design/netcode-fight-start-prediction.md.
			u32 fight_start = 0;
			// A live set with no input delay: the round's first fight tick as the game's round call names it (0 = none in
			// sight), used like fight_start. Written on first-run lockstep boundaries only.
			u32 round_start = 0;
		} phase;
		// What each PC has of the other's ticks: received, confirmed here and there, and the state hashes compared.
		struct confirmation_state
		{
			s32 remote_newest = -1;      // newest remote tick received so far
			s32 remote_confirmed = -1;   // Newest tick the OTHER peer reports as confirmed (it holds all of this peer's ticks up to it)
			u64 remote_confirmed_us = 0; // when that report last moved (or the first datagram arrived)
			pbd::peer_recovery::input_windows windows;
			u32 scan_from = 0;
			// Contiguous neutral rows without a remote read ahead, half open. A jump starts another run.
			u32 neutral_from = 0, neutral_end = 0;
			void read_ahead(u32 index) noexcept
			{
				// A fighter can read after the input update returns, including on a corrected tick.
				if (index >= neutral_from && index < neutral_end)
					neutral_from = index + 1;
			}
			bool only_neutral_before(u32 end) const noexcept
			{
				return scan_from == end || (scan_from >= neutral_from && end <= neutral_end);
			}
			s32 confirmed = -1, hash_checked = -1;
			// Received hashes for ticks not yet confirmed here, by tick, checked once confirmed. Such a tick is less than
			// pending_hash_window past the boundary and no more than one correction behind it, so the ring keeps every one until then.
			// The other PC may have confirmed the inputs that this one has fixed ahead, at most the lead of a character select.
			static constexpr u32 pending_hash_window = 48;
			std::array<u32, 64> pending_hash_tick{};
			std::array<std::array<u64, 3>, 64> pending_hash{};
			u32 hash_deferred = 0;
			// The ticks compared lately, each plus one, by tick. Datagrams overtake each other, so a hash may come for a tick
			// behind hash_checked: it is compared unless this ring names the tick or no longer reaches back to it.
			std::array<u32, pbd::confirmed_hash::late_ticks> compared_tick{};
			// Ticks that compared unequal and may still differ (state_comparison::decide).
			pbd::confirmed_hash::difference_watch differences;
			u32 segment_first = 0; // the running segment's first tick; nothing before it is compared any more
			// Confirmed ticks whose state was compared with the other PC's, and those that went by without its report of them. A
			// tick with nothing to compare (hash_mask) counts as neither.
			struct state_counts
			{
				u32 compared = 0, missing = 0;
			};
			state_counts segment_states, session_states; // the running segment's, and those of the segments before it
		} confirmation;
		const char* fault = nullptr;
		pbd::peer_log::buffered_file<pbd::peer_log::diagnostic_file> file;
		// The transport: socket, addresses, authentication and the endpoint it learns. The fields are grouped by the thread
		// that uses them.
		struct link_state
		{
			// Set before the receive thread starts and only read while it runs.
			// PBD_PEER_ROUTE: whether the datagrams go through the relay. The connection line shows it, and require_peer_key asks
			// whether a loopback address is the other game's own.
			pbd::peer_endpoint::route route = pbd::peer_endpoint::route::unstated;
			// LAN/internet: the other peer's IPv4 address or IPv6 literal, ASCII. Default loopback.
			std::array<char, 64> address{'1', '2', '7', '.', '0', '.', '0', '.', '1'};
			u32 local_port = 0, remote_port = 0;
			u16 relay_local_port = 0;
			u64 socket_handle = ~u64{0};
			// The first quit and the later burst of end notices use the same clock, independent of the gameplay clock.
			std::function<u64()> end_time_us = []
			{
				return session_us();
			};
			std::function<void(std::chrono::milliseconds)> wait_between_notices = [](std::chrono::milliseconds interval)
			{
				std::this_thread::sleep_for(interval);
			};
#if defined(_WIN32) || defined(__linux__)
			std::optional<pbd::peer_key_pipe::descriptor> key_pipe;
			bool socket_started = false;
			pbd::peer_local_route::socket relay_socket;
			std::mutex socket_mutex;
			// If supplied, this transport receives the same authenticated end datagrams as the socket.
			std::function<void(std::span<const u8>, const pbd::peer_endpoint::endpoint&)> end_transport;
			// Call only after the receiver and accepted owner callbacks have drained. End notices share this lock with close.
			void release_transport() noexcept;
#endif
			// Used by the game thread and the receive thread. Each has its own lock or is atomic.
			pbd::peer_auth::state auth;
			pbd::peer_endpoint::shared_endpoint target; // current send target, IPv4 or IPv6 (network byte order)
			pbd::peer_recovery::state recovery;
#if defined(_WIN32) || defined(__linux__)
			// Sends one datagram by the socket for that address and tells the recovery how it went.
			void send(std::span<const u8> datagram, const pbd::peer_endpoint::endpoint& to)
			{
				const auto sender = relay_socket.sender(static_cast<pbd::socket::handle>(socket_handle), pbd::peer_endpoint::is_loopback(to));
				const int result = pbd::peer_transport::send(sender, datagram, to);
				recovery.send_result(result == static_cast<int>(datagram.size()), pbd::socket::send_error(result));
			}
#endif
			// Datagrams not from the current send target are dropped (and counted) before anything in them is read; learning
			// adopts a new address:port only until the first valid message from the target, or once the target is silent (accepts).
			std::atomic<bool> target_confirmed{false};
			// The next key can receive packets before the owner finishes acknowledging the new set.
			std::atomic<u64> terminal_epoch{~u64{0}};
			bool terminal_idle(u64 epoch) const noexcept
			{
				return terminal_epoch.load(std::memory_order_acquire) == epoch;
			}
			// Written by the receive thread, its view of the other PC: its last valid datagram (session_clock microseconds) and
			// whether it ended or fell silent (peer_notice). Only the failstop receiver keeps them, and writes both times through
			// the two calls below.
			std::atomic<u64> last_valid_us{0};
			// The same time while a key is watched, zero while none is (between keys, retired key, finished set). The silence and
			// stall watches read this one; a quit's leave rule keeps the last datagram time above.
			std::atomic<u64> watched_valid_us{0};
			void heard(u64 at_us) noexcept
			{
				last_valid_us.store(at_us, std::memory_order_release);
				watched_valid_us.store(at_us, std::memory_order_release);
			}
			void watch_no_key() noexcept
			{
				watched_valid_us.store(0, std::memory_order_release);
			}
			std::atomic<bool> stop_noticed{false};
			// session-peer-stop.json is written once, by the receiver's watches or the record writer's stall watch, so the
			// host reads a single stop reason; the first record stands (write_peer_stop).
			std::mutex stop_mutex;
			std::atomic<bool> stop_recorded{false};
			std::atomic<bool> stop_failure_logged{false};
			// The game thread's newest input message of a fight, empty outside one. The receive thread repeats it while the game
			// stands still (peer_receiver::answer_for_a_still_game).
			struct last_input
			{
				std::mutex mutex;
				std::array<u8, pbd::peer_message::max_input_bytes> bytes{};
				usz size = 0;
				u64 epoch = 0, sent_us = 0, answered_us = 0;

				void keep(std::span<const u8> message, u64 key_epoch, u64 now_us)
				{
					std::lock_guard lock(mutex);
					size = message.size();
					std::copy(message.begin(), message.end(), bytes.begin());
					epoch = key_epoch;
					sent_us = now_us;
					answered_us = 0;
				}
			} last_input;
			// Used by the game thread alone.
			std::string auth_set_id;
			u32 endpoint_changes = 0;
			u32 dropped_foreign = 0;
			u64 sent = 0, received = 0, duplicates = 0;
			// The newest message the game has taken: its sender's clock and its arrival here, for the echo this PC returns. The
			// receiver hears a message before the game takes it and keeps its own times (heard, above).
			u64 last_recv_send_us = 0, last_recv_at_us = 0;
			bool last_recv_backlog = false;
			// When the send target itself was last heard, or was chosen by a path command. A message by another path does not count.
			u64 target_heard_us = 0;
			std::unique_ptr<pbd::numbered_files::background_reader> path_reader;
			u64 path_poll_us = 0;
			// The game follows the peer to a new address. Recovery keeps its own copy of the target for the launcher's commands.
			void learn(const pbd::peer_endpoint::endpoint& from, u64 arrival_us)
			{
				target.store(from);
				recovery.learned(from, arrival_us);
				endpoint_changes++;
			}
			// Only an independent address may move the target. Each thread passes its own time of the target's last
			// valid message: the receiver knows it before the game reads it.
			bool may_learn(const pbd::peer_endpoint::endpoint& from, const pbd::peer_endpoint::endpoint& current, u64 valid_us, u64 arrival_us) const
			{
				return pbd::peer_endpoint::may_learn(from, current,
					{.learns = auth.can_learn(),
						.protected_link = recovery.traffic().enabled,
						.confirmed = target_confirmed.load(std::memory_order_relaxed),
						.last_valid_us = valid_us},
					arrival_us);
			}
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
			static constexpr u32 needed = 8; // no error is judged and no delay is chosen on fewer samples
			u64 last_us = 0, min_us = ~u64{0}, max_us = 0, sum_us = 0;
			u32 count = 0, logged = 0;
			std::array<u32, 128> ring{};
			u32 ring_count = 0;

			// The smallest of the last 32 round trips limits path jitter for pacing. Receive stamps
			// and echo age already exclude both game queues from every sample.
			u32 smallest_recent() const noexcept
			{
				u32 smallest = ~u32{0};
				for (u32 back = 1; back <= std::min(ring_count, 32u); back++)
					smallest = std::min(smallest, ring[(ring_count - back) % ring.size()]);
				return smallest;
			}
		} rtt;
		// Time sync, frame advantage and their stalls.
		struct sync_state
		{
			u32 catchups = 0;
			// Advantage smooths own boundary minus the remote boundary advanced by message age and half the round trip. It holds a
			// measurement once adv_sampled_at names a boundary.
			double adv_ewma = 0.0;
			// Time sync: docs/design/netcode-time-sync.md.
			std::optional<s32> remote_adv_milli; // the other peer's smoothed advantage (its sign: + = IT is ahead), from its newest message
			u32 evaluated = 0, slews = 0;
			std::optional<u32> adv_sampled_at; // the boundary that last sampled the advantage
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
			std::optional<u32> entry_consumed_through;
			std::optional<u32> assigned_through; // newest tick whose owned value is fixed by the push model
			u32 fills = 0, redundant = 0, deferred = 0, forced = 0;
			u32 bootstrap_withheld = 0, bootstrap_admitted = 0;
			u16 suppress = 0;
			u32 predrops = 0, predrops_changed = 0, suppressed_values = 0;
			// Edges of buttons released inside the dropped window: docs/design/netcode-fight-start-prediction.md.
			u16 released = 0, edge_carry = 0;
			u32 edges_deferred = 0, beyond_script = 0;
			u32 entry_merged = 0;
		} live;
		// A named fight start is predicted only under the phase delay.
		bool predicts_fight_start() const noexcept
		{
			return live.enabled && phase.fight_start;
		}
		// The number the peer records print for the fight-start policy: 2 predicts, 0 does not.
		u32 fight_policy_number() const noexcept
		{
			return predicts_fight_start() ? 2 : 0;
		}
	};
	// A lobby set: its channel, selection, select countdown, VS cards and standby.
	struct lobby_state
	{
		std::optional<std::filesystem::path> match_standby;
		std::optional<bool> match_spectator_from_start;
		// Only the owner installs the return watcher. Shutdown signals a source that exists even
		// before activation, so it never touches a thread object the owner is still assigning.
		std::stop_source return_stop;
		std::jthread return_watch;

		bool start_return_watch(const auto& watch, const auto&... args)
		{
			return pbd::start_optional_worker([&]
				{
					return_watch = std::jthread(watch, return_stop.get_token(), args...);
				});
		}

		~lobby_state()
		{
			return_stop.request_stop();
		}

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
		bool game_replay = false, vs_seen = false, fight_seen = false, ignored_logged = false, unreadable_command_logged = false;
		bool output_failure_logged = false;
		bool refusal_logged = false;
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
		// The first finish() publishes the termination facts with the reason. Only competing finish calls take this lock.
		std::mutex end_mutex;
		pbd::lobby_set::end_facts end;
		std::atomic<bool> leave_decided{false};
	};
	struct peer_match
	{
		peer_state peer;
		lobby_state lobby;

		// Once the opening is in effect, a live player can request a change in a lobby set or with per-seat delay
		// (in friend rooms too). The lock and the next safe point for applying it are checked separately.
		bool delay_changes() const noexcept
		{
			return (lobby.set || peer.delay.opponent_delay) && peer.live.enabled && peer.delay.opening != delay_opening::deciding;
		}
	};

	// Shared steps have no per-seat offer. They must stay at or above the active throw lookahead.
	inline void refresh_delay_floor(peer_state::delay_state& delay, u32 role, const pbd::throw_break::session_state& rule) noexcept
	{
		delay.choice.floor = set_delay::selectable_floor(delay.floor, delay.opponent_delay.has_value(), rule.on ? rule.peer_lookahead[role & 1] : 0u);
	}

	// What the in-game menu and the status line show of this seat's delay.
	inline void publish_delay_board(const peer_match& match) noexcept
	{
		const auto& choice = match.peer.delay.choice;
		pbd::set_delay::publish({match.peer.delay.input_delay, choice.target(match.peer.delay.input_delay),
			choice.floor, match.delay_changes() || (choice.locked && match.peer.live.enabled), choice.locked,
			match.peer.delay.opponent_delay.has_value(), match.peer.role & 1});
	}

	// The rows the record writer and the history may drop: a peer holds published rows until their hashes are checked, or
	// no longer waited for (state_comparison::stop_waiting);
	// without a peer, as for a watcher, they are final once published.
	inline u32 history_retired(const tick_rows& rows, const std::atomic<u32>& written_through, bool traced, const peer_state& peer) noexcept
	{
		const u32 settled = peer.enabled ? static_cast<u32>(peer.confirmation.hash_checked + 1) : rows.published.load(std::memory_order_acquire);
		if (traced)
			return settled;
		return std::min(written_through.load(std::memory_order_acquire), settled);
	}
} // namespace pbd::session_runtime
