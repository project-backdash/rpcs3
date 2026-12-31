#pragma once

#include "Emu/PBD/core/peer/pbd_set_delay.h"
#include "Emu/PBD/core/peer/pbd_peer_message.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <utility>

namespace pbd::set_delay
{
	// Only a launch that identifies the numeric delay as Auto supplies this. The depth is the other PC's
	// per seat, the pair's for shared delay. Both depths must be measured for a manual zero.
	struct auto_policy
	{
		u32 extra = 0;
		std::optional<u32> depth;
		bool both_measured = false;
		bool operator==(const auto_policy&) const = default;

		constexpr bool valid(u32 opening_value) const noexcept
		{
			return extra <= 2 && extra < opening_value && opening_value <= auto_top && (!depth || *depth <= 8) && (!both_measured || depth);
		}
	};

	struct requirement
	{
		u32 delay, floor;
		bool operator==(const requirement&) const = default;
	};

	// Match rollbackCapacityFrom in the launcher, using a moving window here so the last part
	// of a game can disprove the first. Only the restore and completed replay enter this sample.
	class replay_cost
	{
		static constexpr u32 count = 30;
		static constexpr double budget_ns = 14'000'000;
		static constexpr double rise_margin_ns = 1'000'000;
		using costs = std::array<double, count>;
		costs restores{}, ticks{};
		u32 next = 0;
		bool full = false;
		u32 this_game = 0;
		bool started_at_zero = false;
		std::optional<u32> measured;

		static double median(costs values) noexcept
		{
			std::sort(values.begin(), values.end());
			return (values[count / 2 - 1] + values[count / 2]) / 2;
		}

	public:
		void completed(u32 depth, std::uint64_t restore_ns, std::uint64_t wall_ns) noexcept
		{
			if (!depth || restore_ns > wall_ns)
				return;
			++this_game;
			restores[next] = static_cast<double>(restore_ns);
			ticks[next] = static_cast<double>(wall_ns - restore_ns) / depth;
			next = (next + 1) % count;
			full |= next == 0;
			if (!full)
				return;
			const double restore = median(restores), tick = median(ticks);
			u32 fits = 0;
			while (fits < 8 && restore + (fits + 1) * tick <= budget_ns)
				++fits;
			// Only losing the last tick can add an Auto frame. In the margin keep
			// that tick's previous verdict (including unknown) on both PCs. Recovery
			// and the deeper ticks still use the launcher's ordinary budget.
			if (!fits && restore + tick <= budget_ns + rise_margin_ns)
			{
				if (!measured)
					return;
				fits = std::min(*measured, 1u);
			}
			measured = fits;
		}

		std::optional<u32> depth() const noexcept
		{
			return measured;
		}

		bool end_game(bool can_expire) noexcept
		{
			// An extra frame can prevent the majority of fresh corrections needed to disprove a zero.
			// Keep a newly measured zero for a whole game. On expiry start the entire window afresh.
			if (can_expire && started_at_zero && measured == 0u && this_game <= count / 2)
			{
				*this = {};
				return true;
			}
			this_game = 0;
			started_at_zero = measured == 0u;
			return false;
		}
	};

	// autoInputDelay and seatDelayFloor in the launcher. The table counts a 16.667 ms frame with 4 ms
	// jitter. The PC test counts 16.7 ms frames, so expected depth uses a different divisor deliberately.
	constexpr requirement required(u32 us, const auto_policy& policy) noexcept
	{
		const u32 band = us <= 58'668 ? 1 : us <= 92'002 ? 2 :
		                                                   3;
		const u32 frames = us / 33'400 + (us % 33'400 != 0);
		const u32 low = policy.both_measured && us < 50'000 ? 0 : 1;
		const u32 floor = !policy.depth ? 1 : std::clamp(frames - std::min(frames, *policy.depth), low, auto_top);
		return {std::max(floor, std::min(auto_top, band + policy.extra)), floor};
	}

	// All three quantities are monotone in RTT. The lower median of the resulting bins is exactly the
	// bin of the lower median RTT, including at an edge. No sort or unbounded history on the game thread.
	// Keep ping separate from depth. A recovery just before the vote applies to the whole stretch.
	class measurements
	{
		static constexpr u32 margin = 3'000;
		// Inclusive upper edges of every ping band, zero eligibility and expected depth (up
		// to eight replayed ticks plus the Auto cap). Include the raised bands at the margin.
		static constexpr auto edges = []
		{
			std::array<u32, 28> result{0, 49'999, 58'668, 58'668 + margin, 92'002, 92'002 + margin, UINT32_MAX, margin};
			for (u32 i = 1; i <= 10; ++i)
			{
				result[6 + 2 * i] = 33'400 * i;
				result[7 + 2 * i] = 33'400 * i + margin;
			}
			std::sort(result.begin(), result.end());
			return result;
		}();
		template <typename Count>
		struct counts
		{
			std::array<Count, edges.size()> bins{};

			u32 median(u32 size) const noexcept
			{
				u32 through = 0;
				for (u32 i = 0; i < bins.size(); ++i)
					if ((through += bins[i]) > (size - 1) / 2)
						return edges[i];
				return 0;
			}
		};
		struct stretch
		{
			u32 size = 0;
			counts<u32> ping;
		} recent;

		// A raise must have been needed in EVERY running six-second sample of the last battle. In
		// particular neither a spike at the end of it nor a bad load can earn a raise.
		struct raise_limit
		{
			u32 ping = 0, ceiling = auto_top;
		};
		struct battle_samples
		{
			static constexpr u32 window = 61;
			// Each slot names one bin and each rolling bin holds at most one window.
			static_assert(edges.size() <= UINT8_MAX && window <= UINT8_MAX);
			std::array<std::uint8_t, window> slots{};
			counts<std::uint8_t> rolling;
			counts<u32> whole;
			u32 seen = 0;
			raise_limit limit{UINT32_MAX, auto_top};

			std::optional<u32> add(u32 bin) noexcept
			{
				++whole.bins[bin];
				auto& slot = slots[seen % window];
				if (seen >= window)
					--rolling.bins[slot];
				slot = static_cast<std::uint8_t>(bin);
				++rolling.bins[slot];
				if (++seen < window)
					return {};
				const u32 ping = rolling.median(window);
				limit.ping = std::min(limit.ping, ping);
				return ping;
			}

			raise_limit finish() noexcept
			{
				const auto result = seen >= window ? limit : raise_limit{};
				*this = {};
				return result;
			}
		} battle;
		raise_limit previous;
		std::uint64_t last_echo = 0, last_arrival = 0;
		std::optional<u32> peer_depth;
		std::uint64_t depth_stamp = 0;
		bool per_seat_game = false, seed_retired = false;
		u32 expirations = 0;
		bool expired_this_game = false;

		void count_expiry() noexcept
		{
			// In shared play either or both PCs can retire a zero at the same game boundary.
			if (!expired_this_game)
				++expirations;
			expired_this_game = true;
		}

	public:
		std::optional<auto_policy> policy;
		replay_cost replays;

		void observe_capacity(std::uint64_t sent, u32 word) noexcept
		{
			if (sent <= depth_stamp)
				return;
			const auto depth = capacity(word);
			if (!depth && (word & 0xf000u))
				return; // Reserved capacity codes cannot withdraw a measurement.
			depth_stamp = sent;
			if (depth)
				peer_depth = depth;
			else if (peer_depth == 0u)
			{
				// The sender repeats unknown until it has a complete fresh window.
				peer_depth.reset();
				seed_retired = true;
				if (!per_seat_game)
					count_expiry();
			}
		}

		auto_policy effective(bool per_seat) const noexcept
		{
			auto result = policy.value_or(auto_policy{});
			const auto own = replays.depth();
			// This seat's input causes the other PC's replay. A shared opening carries
			// one pair estimate. Replace it with the shallower of the live measurements.
			if (seed_retired)
				result.depth.reset(); // Expiry must not bring back the launcher's older floor.
			if (peer_depth)
				result.depth = peer_depth;
			if (!per_seat && own)
				result.depth = std::min(*own, peer_depth.value_or(*own));
			result.both_measured |= own && peer_depth;
			return result;
		}

		void observe(std::uint64_t arrival, std::uint64_t echo, u32 us, bool fighting, bool per_seat = false) noexcept
		{
			// One fresh echo at most every 100 ms. Holds, retransmits and both routes can repeat one probe.
			if ((!policy && !per_seat) || echo <= last_echo || arrival < last_arrival)
				return;
			// Remember even a skipped echo. Otherwise a delayed copy on another route can qualify
			// after the spacing interval and turn a fast first arrival into a slow sample.
			const bool skip = last_echo && arrival - last_arrival < 100'000;
			last_echo = echo;
			if (skip)
				return;
			last_arrival = arrival;
			const u32 bin = static_cast<u32>(std::lower_bound(edges.begin(), edges.end(), us) - edges.begin());
			if (policy)
			{
				++recent.size;
				++recent.ping.bins[bin];
			}
			if (!fighting)
				return;
			// Even a Custom seat measures the replay pressure it puts on the other seat.
			if (!battle.seen)
			{
				per_seat_game = per_seat;
				expired_this_game = false;
			}
			const auto ping = battle.add(bin);
			// A slow ending cannot retroactively turn a healthy window into grounds for
			// a raise. Only a live measurement of every relevant PC can establish this.
			if (ping && peer_depth && (per_seat || replays.depth()))
				battle.limit.ceiling = std::min(battle.limit.ceiling, required(*ping - std::min(*ping, margin), effective(per_seat)).delay);
		}

		void next_set() noexcept
		{
			// A continuation keeps the connection, measurements and manual choices.
			expirations = 0;
			expired_this_game = false;
		}

		void end_game() noexcept
		{
			// Only depth zero can push Auto one frame above the ping table. Per seat the
			// other PC applies its own steps. Shared play knows the agreed steps here.
			const u32 ping = battle.seen ? battle.whole.median(battle.seen) : 0;
			const u32 extra = !per_seat_game && policy ? policy->extra : 0;
			const bool adds_frame = required(ping, {extra, 0, false}).delay > required(ping, {extra, {}, false}).delay;
			if (replays.end_game(adds_frame && (expirations < 2 || expired_this_game)))
			{
				if (!per_seat_game)
					seed_retired = true;
				count_expiry();
			}
			previous = battle.finish();
		}

		std::optional<requirement> decide(u32 current, bool game_start, bool per_seat = false) noexcept
		{
			const auto whole_game = game_start ? std::exchange(previous, raise_limit{}) : raise_limit{};
			// Keep a short stretch to combine with the next one. On a fast pick even two seconds can
			// disprove a high opening value. No amount of loading alone can raise it.
			if (!policy || recent.size < 21)
				return {};
			const auto now = effective(per_seat);
			const u32 typical = recent.ping.median(recent.size);
			recent = {};
			auto target = required(typical, now);
			if (target.delay > current)
			{
				const u32 supported = std::min(typical, whole_game.ping);
				// The launcher may have opened high for a PC. It cannot add a new
				// hardware frame here without replay evidence from this session.
				auto raising = now;
				if (!peer_depth && (per_seat || !replays.depth()))
					raising.depth.reset();
				const auto raise = required(supported - std::min(supported, margin), raising);
				target.delay = whole_game.ping ? std::max(current, std::min(raise.delay, whole_game.ceiling)) : current;
			}
			target.floor = std::min(target.delay, target.floor);
			return target;
		}
	};

	// The upper byte of delay_announce carries two four-bit offers. Zero is no agreement, 1..3
	// propose this seat's delay, 4 preserves a fixed seat's L and 5..7 propose a shared delay.
	// No other code can affect a delay. The low three bytes hold the opening and live reports.
	inline constexpr u32 keep_seat = 4;

	constexpr u32 with_offers(u32 report_word, u32 current_offer, u32 previous_offer) noexcept
	{
		return (report_word & 0xffffff) | ((current_offer & 15) << 24) | ((previous_offer & 15) << 28);
	}

	constexpr u32 offer_of(u32 word, bool previous = false) noexcept
	{
		return (word >> (previous ? 28 : 24)) & 15;
	}

	struct offer
	{
		u32 code = 0, floor = 0;
		bool manual = false; // local only, so an agreed hand step retires its request
	};

	// Left steps one frame at a time. Below the active lookahead each step must have a seat code.
	// Zero abstains and four means keep, so a seat at L > 4 has no first step down.
	constexpr u32 selectable_floor(u32 floor, bool per_seat, u32 ahead) noexcept
	{
		return std::max(floor, per_seat && ahead && ahead <= keep_seat ? 1u : ahead);
	}

	// Only called at a settled game start. An ordinary step above or back to L stays on the local queue.
	inline offer manual_seat_offer(const choice& seat, u32 delay, u32 ahead) noexcept
	{
		const u32 target = seat.target(delay);
		if (!seat.locked && seat.pending && target && target < keep_seat && target < ahead)
			return {target, seat.floor, true};
		return {keep_seat, 0};
	}

	inline offer propose(measurements& samples, u32 delay, bool per_seat, bool manual, bool game_start) noexcept
	{
		if (manual || !samples.policy)
			return {per_seat ? keep_seat : 0, 0};
		const auto value = samples.decide(delay, game_start, per_seat);
		if (!value)
			return {};
		return {value->delay + (per_seat ? 0 : keep_seat), value->floor};
	}

	struct agreement
	{
		// Zero leaves that seat's existing delay and lookahead alone, including after a manual step.
		u32 own, other;
		bool operator==(const agreement&) const = default;
	};

	// With no L to record, the next round can use a lockstep input as its agreement point. One window
	// (including a stall resend) carries at most one multiple of max_inputs. A missed schedule or
	// different carrier therefore means a zero vote at the other PC's tick.
	struct round_exchange
	{
		static constexpr u32 call_count = 16, lead = 80;
		u32 ordinal = 0, carrier = 0;
		offer local;
		std::optional<u32> remote;
		bool applied = false;

		static constexpr u32 carrier_at(u32 at) noexcept
		{
			constexpr u32 span = peer_message::max_inputs;
			return (at + lead + span - 1) / span * span;
		}

		// Lockstep now is insufficient if it comes only from the opening window or a
		// configured fight prediction could make C optional or drop a pre-fight sample
		// at C+1. Only use a later call after that opening prediction has passed.
		static constexpr bool mandatory(u32 tick, u32 extent, bool lifecycle, u32 fight_start, u32 arrival_delay) noexcept
		{
			if (!lifecycle || tick >= extent || extent - tick <= 1 || arrival_delay >= lead)
				return false;
			return !fight_start || (tick >= fight_start && tick - fight_start >= 8);
		}

		u32 sending(const peer_message::input_message& packet) const noexcept
		{
			if (!carrier || !local.code)
				return 0;
			for (u32 i = 0; i < packet.count; ++i)
				if (packet.inputs[i].tick == carrier)
					return local.code;
			return 0;
		}

		void receive(u32 tick, u32 word) noexcept
		{
			if (carrier && tick == carrier && !remote && !applied)
				remote = offer_of(word);
		}

		bool due(u32 index) noexcept
		{
			if (!carrier || index != carrier + 1 || applied)
				return false;
			applied = true;
			// Even an abstention closes the interval for reports received ahead of this tick.
			return true;
		}
	};

	constexpr agreement agree(u32 own, u32 other, u32 delay, bool per_seat) noexcept
	{
		if (!own || !other)
			return {};
		if (per_seat)
		{
			if (own > keep_seat || other > keep_seat)
				return {};
			return {own == keep_seat ? 0 : own, other == keep_seat ? 0 : other};
		}
		if (own <= keep_seat || other <= keep_seat || own > keep_seat + auto_top || other > keep_seat + auto_top)
			return {};
		// Both must be able to lower, and both must have sustained evidence to raise.
		const u32 shared = std::clamp(delay, std::min(own, other) - keep_seat, std::max(own, other) - keep_seat);
		return {shared, shared};
	}
} // namespace pbd::set_delay
