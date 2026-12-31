#pragma once
#include "Emu/PBD/core/peer/pbd_peer_diagnostics.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

// Session datagrams carry inputs every frame or announce that one side has stopped.
// Every number is little-endian; receivers require the exact layout pinned by peer_message_test.
namespace pbd::peer_message
{
	using magic = std::array<char, 8>;

	inline constexpr magic input_magic{'P', 'B', 'D', '-', 'P', 'E', 'E', 'R'};
	inline constexpr magic end_magic{'P', 'B', 'D', '-', 'E', 'N', 'D', '!'};

	bool starts_with(const void* data, std::size_t size, const magic& expected) noexcept;

	// Ordinary sessions send version 14; version 15 adds two slot words after its tail only while a custom is picked.
	inline constexpr std::uint32_t input_version = 14;
	inline constexpr std::uint32_t custom_input_version = 15;
	inline constexpr std::size_t custom_slot_bytes = 8;
	// An input message carries at most this many of the sender's own inputs: one window of ticks, so a lost datagram's
	// inputs arrive in the next ones.
	inline constexpr std::uint32_t max_inputs = 16;
	// A custom slot word names one of the ten looks a player may keep for a fighter, from 1; 0 is a stock costume.
	inline constexpr std::uint32_t max_look_slot = 10;

	// The head of an input message, after the 8-byte magic. Its entries start at `entries`.
	namespace input_head
	{
		inline constexpr std::size_t version = 8;
		inline constexpr std::size_t role = 12;      // the sender's
		inline constexpr std::size_t confirmed = 16; // the sender's newest confirmed tick, -1 for none
		inline constexpr std::size_t combat = 20;    // that tick's three 64-bit combat hashes (zero for none)
		inline constexpr std::size_t count = 44;     // how many entries follow
		inline constexpr std::size_t entries = 48;
	} // namespace input_head

	// One input entry: the tick, then its 16-bit button word at +4 as a 32-bit value.
	inline constexpr std::size_t entry_bytes = 8;

	// The fields after the entries, at these offsets from the end of the last entry.
	namespace input_tail
	{
		inline constexpr std::size_t session = 0;         // the session tag
		inline constexpr std::size_t send_us = 4;         // 64-bit send time, microseconds
		inline constexpr std::size_t echo_us = 12;        // 64-bit, the other peer's newest send time, echoed
		inline constexpr std::size_t echo_held_us = 20;   // how long that echo was held
		inline constexpr std::size_t boundary = 24;       // the sender's boundary
		inline constexpr std::size_t delay_announce = 28; // opening, live delay, capacity, rollback, Auto offers (pbd_auto_delay.h)
		inline constexpr std::size_t advantage = 32;      // signed frame advantage, milliticks
		inline constexpr std::size_t advantage_valid = 36;
		inline constexpr std::size_t segment = 40; // the session segment, its first index and scene, then the one before
		inline constexpr std::size_t segment_first = 44;
		inline constexpr std::size_t segment_scene = 48;
		inline constexpr std::size_t prev_first = 52;
		inline constexpr std::size_t prev_scene = 56;
		inline constexpr std::size_t segment_counter = 60;
		inline constexpr std::size_t prev_counter = 64;
		inline constexpr std::size_t gate_segment = 68; // the exit gate
		inline constexpr std::size_t gate_ready = 72;
		inline constexpr std::size_t gate_through = 76;
		inline constexpr std::size_t stage_match = 80; // the newest match start's stage digest
		inline constexpr std::size_t stage_digest = 84;
		inline constexpr std::size_t options_seq = 88; // the newest options digest
		inline constexpr std::size_t options_digest = 92;
		inline constexpr std::size_t state_segment = 96; // the newest segment state digest
		inline constexpr std::size_t state_digest = 100;
		inline constexpr std::size_t rank_stakes = 104; // the Ranked stakes the sender held as the segment began, then the one before
		inline constexpr std::size_t prev_rank_stakes = 108;
		inline constexpr std::size_t records = 112; // the PLAYER DATA numbers the sender would write as the segment began, then the one before
		inline constexpr std::size_t prev_records = 116;
		inline constexpr std::size_t size = 120;
	} // namespace input_tail

	inline constexpr std::size_t input_fixed_bytes = input_head::entries + input_tail::size;
	inline constexpr std::size_t max_input_bytes = input_fixed_bytes + entry_bytes * max_inputs + custom_slot_bytes;
	static_assert(input_fixed_bytes == 168 && max_input_bytes == 304);

	// The size of an input message with `count` entries.
	constexpr std::size_t input_bytes(std::uint32_t count) noexcept
	{
		return input_fixed_bytes + entry_bytes * count;
	}

	// The end message, after its magic; the last four of its 32 bytes are zero.
	inline constexpr std::uint32_t end_format = 1;
	inline constexpr std::size_t end_bytes = 32;
	namespace end_field
	{
		inline constexpr std::size_t format = 8;
		inline constexpr std::size_t role = 12; // the sender's
		inline constexpr std::size_t session = 16;
		inline constexpr std::size_t reason = 20; // the sender's finish reason
		inline constexpr std::size_t tick = 24;   // and the tick it stopped at
	} // namespace end_field

	struct input_entry
	{
		std::uint32_t tick = 0;
		std::uint16_t value = 0;
		bool operator==(const input_entry&) const = default;
	};

	// The clock echo for the round trip, plus the input delay and frame advantage the sender reports.
	struct sync_fields
	{
		std::uint32_t session = 0;
		std::uint64_t send_us = 0, echo_us = 0;
		std::uint32_t echo_held_us = 0, boundary = 0, delay_announce = 0;
		std::int32_t advantage_milli = 0;
		std::uint32_t advantage_valid = 0;
		bool operator==(const sync_fields&) const = default;
	};

	// The receiver stamps the packet before queuing it. The game thread can take it, then spend
	// several frames on a correction before sending the answer. Include both waits in the echo age.
	constexpr std::uint32_t echo_age(std::uint64_t sent, std::uint64_t received, std::uint64_t reply, bool backlog = false) noexcept
	{
		if (!sent)
			return 0;
		if (backlog || reply < received || reply - received > UINT32_MAX)
			return UINT32_MAX;
		return static_cast<std::uint32_t>(reply - received);
	}

	// Use the answer's receive stamp, never the time at which the game drains the queue. Each
	// difference is on one clock. Check before subtracting, even for an impossible future echo.
	constexpr std::optional<std::uint32_t> path_rtt(const sync_fields& reply, std::uint64_t arrival, bool backlog = false) noexcept
	{
		if (backlog || !reply.echo_us || reply.echo_us > arrival || reply.echo_held_us >= 1'000'000)
			return {};
		const auto elapsed = arrival - reply.echo_us;
		if (elapsed < reply.echo_held_us || elapsed - reply.echo_held_us >= 2'000'000)
			return {};
		return static_cast<std::uint32_t>(elapsed - reply.echo_held_us);
	}

	// recvfrom timestamps cannot distinguish a long path from time spent in a socket while
	// the receiver itself was paused. Ignore the whole backlog until this socket drains.
	struct receive_clock
	{
		std::uint64_t empty_us = 0;

		bool backlog(std::uint64_t arrival, std::uint32_t wait_ms) const noexcept
		{
			return !empty_us || arrival < empty_us || arrival - empty_us > 2'000ull * wait_ms;
		}
	};

	// The sender's session segment and the one before it, with the rank stakes and PLAYER DATA word it had at each.
	struct segment_fields
	{
		std::uint32_t number = 0, first_index = 0, scene = 0;
		std::uint32_t prev_first_index = 0, prev_scene = 0, counter = 0, prev_counter = 0;
		std::uint32_t rank_stakes = 0, prev_rank_stakes = 0;
		std::uint32_t records = 0, prev_records = 0;
		std::uint32_t look_slot = 0, prev_look_slot = 0;
		bool operator==(const segment_fields&) const = default;
	};

	// The exit gate: the gated segment, its first ready index + 1, and the index below which readiness is recorded.
	struct gate_fields
	{
		std::uint32_t segment = 0, ready = 0, through = 0;
		bool operator==(const gate_fields&) const = default;
	};

	struct digest_fields
	{
		std::uint32_t stage_match = 0, stage = 0, options_seq = 0, options = 0;
		std::uint32_t state_segment = 0, state = 0;
		bool operator==(const digest_fields&) const = default;
	};

	struct input_message
	{
		std::uint32_t role = 0;
		std::int32_t confirmed = -1;
		std::array<std::uint64_t, 3> combat{};
		std::uint32_t count = 0;
		std::array<input_entry, max_inputs> inputs{}; // the first `count` are sent
		sync_fields sync;
		segment_fields segment;
		gate_fields gate;
		digest_fields digests;
		bool operator==(const input_message&) const = default;
	};

	struct end_message
	{
		std::uint32_t role = 0, session = 0, reason = 0, tick = 0;
		bool operator==(const end_message&) const = default;
	};

	// Version 14 writes input_bytes(m.count) bytes. Version 15 appends custom_slot_bytes more.
	// Returns the total written, or zero without writing when m.count exceeds max_inputs. The two bytes after each button word are zero.
	std::size_t encode_input(const input_message& m, std::span<std::uint8_t, max_input_bytes> out) noexcept;

	// How a receiver classifies a datagram as an input message, in the order it checks.
	enum class input_check
	{
		valid,
		bad_message,   // too short for the head, not the input magic, not from the other role, or (read_input) a button word or
		               // custom slot no sender writes
		other_version, // an input message of a version this build does not read
		bad_length,    // more than max_inputs entries, or a length that does not match the entry count
		other_session, // well formed, but tagged with another session
		bad_confirmed, // confirmed tick is outside the receiving session's retained/pending window
	};

	// Checks `in` as an input message to `receiver_role` (0 or 1) in the session tagged `session`, reading no other field.
	input_check check_input(std::span<const std::uint8_t> in, std::uint32_t receiver_role,
		std::uint32_t session) noexcept;

	// The version, length, role and session of an authenticated message, input or end. The receive thread counts the link as
	// alive only while this gives rejection::none; the words and slots inside are checked later, by read_input.
	pbd::peer_diagnostics::rejection check_message_form(std::span<const std::uint8_t> in, std::uint32_t role, std::uint32_t session) noexcept;

	// The sender's echo of the newest send time it has received from this receiver, read from a message
	// check_input accepted without decoding the rest: the receive thread reads it for every input.
	std::uint64_t input_echo_us(std::span<const std::uint8_t> in) noexcept;

	// Makes an encoded input message ready to be sent once more at `send_us`. It echoes nothing: its old echo would measure
	// the wait as a round trip.
	void renew_input(std::span<std::uint8_t> message, std::uint64_t send_us) noexcept;

	// check_input, and for a valid message its fields into `out` (left as it was otherwise).
	input_check read_input(std::span<const std::uint8_t> in, std::uint32_t receiver_role, std::uint32_t session,
		input_message& out) noexcept;

	struct confirmed_window
	{
		std::uint32_t first, end, boundary, pending;
		std::uint32_t segment = 0;
	};
	// The receive check, after authentication and before any message field changes session state.
	// `confirmed` is -1 for none. Any other tick must be one this side still holds, or lie at most `pending` ticks past
	// its own boundary: its hashes are kept until this side gets there.
	input_check read_session_input(std::span<const std::uint8_t> in, std::uint32_t receiver_role,
		std::uint32_t session, confirmed_window window, input_message& out) noexcept;

	std::array<std::uint8_t, end_bytes> encode_end(const end_message& m) noexcept;

	// Whether `in` has the end message's size and magic. Such a datagram is never read as inputs, whatever it holds.
	bool is_end_message(std::span<const std::uint8_t> in) noexcept;

	// The fields of an end message from the other role in the session tagged `session`; nothing for anything else.
	std::optional<end_message> read_end(std::span<const std::uint8_t> in, std::uint32_t receiver_role,
		std::uint32_t session) noexcept;
} // namespace pbd::peer_message
