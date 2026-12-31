#pragma once

// What the other PC's messages announce by number, and the digests that both PCs take at the same points of a session and
// compare. See docs/design/netcode-session-digests.md.

#include "Emu/PBD/core/peer/pbd_peer_message.h"
#include "Emu/PBD/core/session/pbd_setup_digest.h"

#include <array>
#include <cstdint>

namespace pbd::peer_announcements
{
	using u32 = std::uint32_t;

	// What the other peer announced for its newest numbers (segments, matches or options sequences), one slot per number % 8.
	// Each record keeps its number, so a reader can tell the number it asks about from a later one that took the slot.
	template <typename Record>
	struct peer_ring
	{
		std::array<Record, 8> slots{};
		Record& slot(u32 number) noexcept
		{
			return slots[number % slots.size()];
		}
		const Record& slot(u32 number) const noexcept
		{
			return slots[number % slots.size()];
		}
		bool known(u32 number) const noexcept
		{
			return slot(number).number == number;
		}
		// First-report retention lasts only while the number occupies its ring slot. Callers filter obsolete numbers.
		// What a PC announces for a number never changes, so the first record counts and no later one replaces it.
		void keep(const Record& announced) noexcept
		{
			if (!known(announced.number))
				slot(announced.number) = announced;
		}
	};
	// One word the other peer announced (a ready index, a digest) and the number it belongs to.
	struct announced_word
	{
		u32 number = 0, value = 0;
	};

	// One kind of digest. Either PC may be the first to reach a number, so the other PC's digests are kept by theirs.
	struct compared_digest
	{
		u32 number = 0, value = 0; // this PC's newest; number 0 = none yet
		peer_ring<announced_word> peer{};

		void take(u32 taken_number, u32 digest) noexcept
		{
			number = taken_number;
			value = digest;
		}
		void receive(u32 announced_number, u32 digest, u32 opening = 0) noexcept
		{
			// Once we have moved on, a late digest must not evict one still being compared in the same slot.
			// The opening options precede match one even though their number is larger.
			if (!announced_number || (number && number != opening && (announced_number == opening || announced_number < number)))
				return;
			peer.keep({.number = announced_number, .value = digest});
		}
		// Whether the other PC's digest for this PC's newest number has arrived.
		bool compared() const noexcept
		{
			return number && peer.known(number);
		}
		u32 peer_value() const noexcept
		{
			return peer.slot(number).value;
		}
		bool differs() const noexcept
		{
			return compared() && peer_value() != value;
		}
	};

	// The only owner of the comparison: whoever takes or receives a digest asks mismatch() afterwards.
	struct session_digests
	{
		// The synchronized menu state at every segment, by segment number + 1: a message reads 0 as "none yet". The first one, at the
		// session start, includes the save and the player records.
		compared_digest segment;
		// The VS options at the session start, whose number is start_options_seq, and at every match start, by match number.
		compared_digest options;
		static constexpr u32 start_options_seq = 0x10000;
		// The stage controllers' parameters at every match start, by match number, before their effects can diverge.
		compared_digest stage;
		bool peer_setup_recorded = false; // the records name the other PC's setup digest, once

		peer_message::digest_fields message() const noexcept
		{
			return {.stage_match = stage.number,
				.stage = stage.value,
				.options_seq = options.number,
				.options = options.value,
				.state_segment = segment.number,
				.state = segment.value};
		}
		void receive(const peer_message::digest_fields& fields) noexcept
		{
			segment.receive(fields.state_segment, fields.state);
			options.receive(fields.options_seq, fields.options, start_options_seq);
			stage.receive(fields.stage_match, fields.stage);
		}
		// The start wait releases on options alone. Only name comparisons that have actually taken place.
		const char* start_agreement() const noexcept
		{
			if (options.number != start_options_seq || !options.compared())
				return "Start options were not compared.";
			if (options.differs())
				return "Start options differ.";
			if (segment.number != 1 || !segment.compared())
				return "Start options match. Start state was not compared.";
			return segment.differs() ? "Start options match. Start state differs." : "Start options and state match.";
		}
		// The guard that ends the session, or nullptr while every digest that both PCs have taken is equal.
		const char* mismatch() const noexcept
		{
			return segment.differs() ? setup_digest::segment_mismatch_guard(segment.number) :
			       options.differs() ? "session_options_mismatch" :
			       stage.differs()   ? "session_stage_mismatch" :
			                           nullptr;
		}
	};
} // namespace pbd::peer_announcements
