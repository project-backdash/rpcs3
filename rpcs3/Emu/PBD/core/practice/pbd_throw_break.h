#pragma once

#include "Emu/PBD/core/practice/pbd_throw_break_rule.h"

#include <array>
#include <optional>
#include <string_view>

// Throw breaks and other escapes at offline timing online: only the held fighter's escape presses are read ahead, by the L
// ticks of the port's input delay. Each fires once, and presses outside every window keep the delay.
namespace pbd::throw_break
{
	// PBD_THROW_BREAK turns the rule on in Practice and peer sessions; replays and watchers follow the recording.
	// PBD_THROW_BREAK_TECH_ROLLS also reads tech rolls ahead.
	enum class setting : u8
	{
		unset,
		on,
		off,
		invalid,
	};

	constexpr setting read_setting(const char* text) noexcept
	{
		if (!text || !*text)
			return setting::unset;
		const std::string_view value(text);
		return value == "1" ? setting::on : value == "0" ? setting::off :
		                                                   setting::invalid;
	}

	// The session's side of the rule.
	struct session_state
	{
		// `playback`: a replay or a watched game, whose rows carry each tick's L from the recording or the stream.
		bool on = false, peer = false, playback = false;
		// Landing options count as escapes; this match's movesets were compared.
		bool tech_rolls = false, movesets_checked = false;
		// Peer sessions: whether the words L ticks ahead are at hand (the push model fixes each local word D ticks ahead, and
		// the other PC's words count once they arrive), L per port once the agreed delay is applied, and whether it is.
		bool ahead_known = false, applied = false;
		std::array<u32, 2> peer_lookahead{};
		// The tick whose input update completed last and whose battle update runs now, whether its row is the verification
		// side row, and the boundary its remote words are read as of. Cleared at every boundary.
		std::optional<u32> executing;
		bool side_row = false;
		u32 now = 0;
		span_cache spans;

		// A delay fixed at configure applies at once; an automatic one, or a fixed one below 4 (which opens at 4), applies
		// at input_delay_applied. Local words beyond the applied delay are not fixed before that.
		void configure_peer(setting value, setting tech, bool fixed_ahead, std::optional<u32> fixed_delay) noexcept;
		void configure_practice(setting value, setting tech) noexcept;
		// A replay or watch takes L and the tech-roll switch per tick from the recording or stream, so no local switch
		// changes it.
		void configure_playback(bool recorded) noexcept;
		void apply_delay(u32 delay) noexcept;
		// Each seat at its own delay: both PCs know both from the handshake, so both set the same pair.
		void apply_delays(u32 role, u32 own, u32 opponent) noexcept;
		// L per port at the executing tick. Practice delays only the player's port, by what the tick's word waited.
		std::array<u32, 2> lookahead_of(const std::array<port_record, 2>& row) const noexcept;
		// What a peer session's recording and its watchers' stream carry from here on: L per side once the agreed delay is
		// applied, and the tech-roll switch. Nothing with the rule off or L 0, which record and stream as before the rule.
		lookahead_setting recorded() const noexcept;
		// A match start or end. A peer match that starts before the delay is applied would run with a provisional L.
		const char* match_changed(bool started) noexcept;
		// Mixed into the options digest both peers compare at each match start while some port has L, with the rule's
		// version, so builds that move inputs differently refuse at the start.
		u32 options_digest(u32 digest) const noexcept;
	};
} // namespace pbd::throw_break
