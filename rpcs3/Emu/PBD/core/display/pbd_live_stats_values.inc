// Every live value: its type, name and value before anything is published. pbd_live_stats_state.h (the published block),
// pbd_live_stats_publisher.h (a new session's reset) and pbd_live_stats.h (the overlay's copy) each include this list
// with their own meaning for PBD_LIVE_VALUE.
PBD_LIVE_VALUE(std::uint32_t, mode, mode_idle)
PBD_LIVE_VALUE(std::uint32_t, input_delay, 0) // D: configured or negotiated input delay (rolling: roll_delay)
// delay + 1, zero while unknown or unchanged
PBD_LIVE_VALUE(std::uint32_t, peer_delay, 0)
PBD_LIVE_VALUE(std::uint32_t, next_delay, 0)
PBD_LIVE_VALUE(std::uint32_t, peer_rollback, 0) // the other seat's recent deepest rollback + 1, zero while unreported
PBD_LIVE_VALUE(std::uint32_t, rtt_avg_us, 0)
PBD_LIVE_VALUE(std::uint32_t, rtt_jitter_us, 0)
PBD_LIVE_VALUE(std::uint32_t, rtt_samples, 0)
// Whether the newest boundary is in a match, the largest recent rollback depth, and the share of lost first
// datagrams.
PBD_LIVE_VALUE(std::uint32_t, in_match, 0)
PBD_LIVE_VALUE(std::uint32_t, depth_recent, 0)
PBD_LIVE_VALUE(std::uint32_t, loss_permille, 0)
// A completed two-second window of live fight frames ran below 90% speed; cleared outside fighting.
PBD_LIVE_VALUE(std::uint32_t, game_slow, 0)
// 1 when the session's datagrams go through the relay (PBD_PEER_ROUTE=relay): the connection line shows a Relay tag.
PBD_LIVE_VALUE(std::uint32_t, relayed, 0)
// Leaving a session in game: 1 while this PC's player holds Select (the game never sees it in a session), and how long
// Start + Select have been held together (the hold that ends the session), in milliseconds.
PBD_LIVE_VALUE(std::uint32_t, leave_select, 0)
PBD_LIVE_VALUE(std::uint32_t, leave_hold_ms, 0)
PBD_LIVE_VALUE(const char*, end_reason, nullptr) // reason_text literal once the session finished
