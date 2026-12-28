#include "Emu/PBD/core/practice/pbd_throw_break.h"

#include "Emu/PBD/core/util/pbd_fnv1a.h"

#include <cstdint>

namespace pbd::throw_break
{
	void session_state::configure_peer(setting value, setting tech, bool fixed_ahead, std::optional<u32> fixed_delay) noexcept
	{
		on = value == setting::on;
		peer = true;
		tech_rolls = tech == setting::on;
		ahead_known = fixed_ahead;
		if (fixed_delay)
			apply_delay(*fixed_delay);
	}

	void session_state::configure_practice(setting value, setting tech) noexcept
	{
		on = value == setting::on;
		peer = false;
		tech_rolls = tech == setting::on;
	}

	void session_state::configure_playback(bool recorded) noexcept
	{
		on = recorded;
		peer = false;
		playback = true;
		tech_rolls = false;
	}

	void session_state::apply_delay(u32 delay) noexcept
	{
		const u32 ahead = lookahead(on, ahead_known, delay);
		peer_lookahead = {ahead, ahead};
		applied = true;
	}

	void session_state::apply_delays(u32 role, u32 own, u32 opponent) noexcept
	{
		peer_lookahead[role & 1] = lookahead(on, ahead_known, own);
		peer_lookahead[(role & 1) ^ 1] = lookahead(on, ahead_known, opponent);
		applied = true;
	}

	std::array<u32, 2> session_state::lookahead_of(const std::array<port_record, 2>& row) const noexcept
	{
		if (!on)
			return {};
		if (peer)
			return peer_lookahead;
		if (playback)
			return {row[0].lookahead, row[1].lookahead};
		return {lookahead(true, true, row[0].practice_delay), 0};
	}

	lookahead_setting session_state::recorded() const noexcept
	{
		if (!on || !peer || !applied || !(peer_lookahead[0] | peer_lookahead[1]))
			return {};
		return {peer_lookahead, tech_rolls};
	}

	const char* session_state::match_changed(bool started) noexcept
	{
		spans.clear();
		movesets_checked = false;
		return started && on && peer && !applied ? "throw_break_lookahead_unset" : nullptr;
	}

	u32 session_state::options_digest(u32 digest) const noexcept
	{
		if (!on || !peer || !(peer_lookahead[0] | peer_lookahead[1]))
			return digest;
		fnv1a32 with_rule(digest);
		for (const u32 byte : {0x54u, 0x42u, rule_version, peer_lookahead[0], peer_lookahead[1]})
			with_rule.add_byte(static_cast<std::uint8_t>(byte));
		if (tech_rolls)
			with_rule.add_byte(0x55);
		return with_rule.value();
	}
} // namespace pbd::throw_break
