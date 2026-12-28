#pragma once

// What the draw routines of the last live frames did, as the game's main thread saw it. A re-executed frame may leave a
// routine out only when the live frame's record shows that nothing would be missed.
#include "Emu/PBD/core/game/pbd_supported_game.h"

#include <array>
#include <cstdint>
#include <map>
#include <set>
#include <vector>

namespace pbd::fn_hook
{
	// Draw routines left out of a re-executed frame only when the live frame recorded exactly one matching call that
	// returned, drew no randomness and ran at the same depth.
	inline constexpr std::array<std::uint32_t, 14> universal_skip_entries{
		0x95d94, 0x9f8d0, 0xc24c8, 0x1118e0, 0x158cbc, 0x158d6c, 0x1ec6fc,
		0x1eed14, 0x26097c, 0x260b70, 0x260d44, 0x262ccc, 0x2649a8, 0x268778};
	// The return sites a guard record observes: the return addresses of the calls that run those draws. A dispatched task
	// returns at the first, the random-state restore's default exit.
	inline constexpr std::array<std::uint32_t, 3> guard_returns{0x25b5fc, 0x25b86c, 0x1f0b54};

	class skip_guard_history
	{
	public:
		using key = std::array<std::uint32_t, 3>; // routine, caller's return address, the task or object it was given
		using tls_state = std::array<std::uint8_t, supported_game::random_tls::packed_bytes>;
		enum refusal : std::uint32_t
		{
			allowed,
			missing_tick,
			unfinished_tick,
			missing_call,
			ambiguous_call,
			unmatched_return,
			generator_draw,
			unreadable_state,
			changed_stack,
			extra_call,
			count
		};
		inline static constexpr std::array<const char*, count> names{"allowed", "missing_tick", "unfinished_tick", "missing_call",
			"ambiguous_call", "unmatched_return", "generator_draw", "unreadable_state", "changed_stack", "extra_call"};
		std::array<std::uint64_t, count> decisions{};
		std::map<std::uint32_t, std::uint64_t> skipped_entries;
		std::uint64_t live_calls = 0, overflows = 0, abandoned = 0;

	private:
		struct call
		{
			std::uint32_t calls = 0, closes = 0, stack = 0, drew = 0;
			bool readable = true, matched = true;
		};
		struct tick_record
		{
			std::uint32_t tag = ~0u;
			bool sealed = false;
			std::map<key, call> calls;
		};
		struct frame
		{
			key identity{};
			std::uint32_t tick = 0, stack = 0, drew = 0;
			bool readable = false;
			tls_state tls{};
		};
		std::array<tick_record, 256> history{};
		std::vector<frame> stack;
		std::set<key> replay_seen;
		std::uint32_t current = ~0u;
		bool initialized = false, replaying = false;

		void close(const frame& f, bool matched, bool readable, const tls_state& tls);

	public:
		void boundary(std::uint32_t tick, bool replay);
		void observe(std::uint32_t pc, std::uint32_t lr, std::uint32_t node, std::uint32_t sp,
			bool candidate, std::uint32_t core, bool readable, const tls_state& tls);

		refusal allow(std::uint32_t tick, const key& identity, std::uint32_t sp);
	};
} // namespace pbd::fn_hook
