#pragma once

#include "Emu/PBD/core/practice/pbd_throw_break_rule.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

// Throw breaks and other escapes at offline timing online: only the held fighter's escape presses read L ticks ahead,
// each fires once, and presses outside every window keep the input delay.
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
		// A replay's round jump: the tick from which nothing carries from the rows before, which belong to another point of
		// the game.
		std::optional<u32> restart;
		span_cache spans;

		// A delay fixed at configure applies at once; an automatic one, or a fixed one below 4 (which opens at 4), applies
		// at input_delay_applied. Local words beyond the applied delay are not fixed before that.
		void configure_peer(setting value, setting tech, bool fixed_ahead, std::optional<u32> fixed_delay,
			std::optional<bool> agreed_rule = std::nullopt) noexcept
		{
			// The agreed rule replaces the boot switches and disables landing-option escapes.
			if (agreed_rule)
			{
				value = *agreed_rule ? setting::on : setting::off;
				tech = setting::off;
			}
			on = value == setting::on;
			peer = true;
			tech_rolls = tech == setting::on;
			ahead_known = fixed_ahead;
			if (fixed_delay)
				apply_delay(*fixed_delay);
		}
		void configure_practice(setting value, setting tech) noexcept
		{
			on = value == setting::on;
			peer = false;
			tech_rolls = tech == setting::on;
		}
		// A replay or watch takes L and the tech-roll switch per tick from the recording or stream, so no local switch
		// changes it.
		void configure_playback(bool recorded) noexcept
		{
			on = recorded;
			peer = false;
			playback = true;
			tech_rolls = false;
		}
		void apply_delay(u32 delay) noexcept
		{
			const u32 ahead = lookahead(on, ahead_known, delay);
			peer_lookahead = {ahead, ahead};
			applied = true;
		}
		// Each seat at its own delay: both PCs know both from the handshake, so both set the same pair.
		void apply_delays(u32 role, u32 own, u32 opponent) noexcept
		{
			peer_lookahead[role & 1] = lookahead(on, ahead_known, own);
			peer_lookahead[(role & 1) ^ 1] = lookahead(on, ahead_known, opponent);
			applied = true;
		}
		// L per port at the executing tick. Practice delays only the player's port, by what the tick's word waited.
		std::array<u32, 2> lookahead_of(const std::array<port_record, 2>& row) const noexcept
		{
			if (!on)
				return {};
			if (peer)
				return peer_lookahead;
			if (playback)
				return {row[0].lookahead, row[1].lookahead};
			return {lookahead(true, true, row[0].practice_delay), 0};
		}
		// What a peer session's recording and its watchers' stream carry from here on: L per side once the agreed delay is
		// applied, and the tech-roll switch. Nothing with the rule off or L 0, which record and stream as before the rule.
		lookahead_setting recorded() const noexcept
		{
			if (!on || !peer || !applied || !(peer_lookahead[0] | peer_lookahead[1]))
				return {};
			return {peer_lookahead, tech_rolls};
		}
		// A match start or end. A peer match that starts before the delay is applied would run with a provisional L.
		const char* match_changed(bool started) noexcept
		{
			spans.clear();
			movesets_checked = false;
			return started && on && peer && !applied ? "throw_break_lookahead_unset" : nullptr;
		}
		// Mixed into the options digest both peers compare at each match start while some port has L, with the rule's
		// version, so builds that move inputs differently refuse at the start.
		u32 options_digest(u32 digest) const noexcept
		{
			if (!on || !peer || !(peer_lookahead[0] | peer_lookahead[1]))
				return digest;
			for (const u32 byte : {0x54u, 0x42u, rule_version, peer_lookahead[0], peer_lookahead[1]})
				digest = (digest ^ (byte & 0xffu)) * 0x01000193u;
			if (tech_rolls)
				digest = (digest ^ 0x55u) * 0x01000193u;
			return digest;
		}
	};
} // namespace pbd::throw_break
