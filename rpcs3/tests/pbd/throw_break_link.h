#pragma once

// Two PCs play one hold over a lossy link. The game, checkpoints and packet delivery are local to the
// fixture. Each PC runs the session's input loop with a hold yielding to the other PC instead of sleeping.
#include "throw_break_cases.h"
#include "Emu/PBD/core/peer/pbd_peer_recovery.h"
#include "Emu/PBD/core/peer/pbd_peer_inputs.h"

namespace throw_fixture
{
	namespace peer_inputs = pbd::peer_inputs;

	// Each PC owns one port, fixes its word D ticks ahead and sends on every frame, even while held.
	// The session's input windows choose the fixed words to send and when to fill a gap.
	// It holds while its first unconfirmed row is max_prediction behind, or in lockstep until every earlier row is confirmed
	// and this tick's word is in, with every possible word L past it; runs a missing word as the last one received,
	// except in lockstep, which waits before execution; corrects from the first row that ran on a wrong word, from a ring
	// of 9 checkpoints; publishes only what it confirmed; and at the end waits at a segment barrier, where a misprediction is fatal. A PC past the barrier has
	// left the segment: its words from there count as neutral (remote_left), but a word read ahead counts only once it arrives. Both PCs read the held
	// fighter's port L = D ahead. `confirm_reads_ahead` off confirms as if no row read ahead, `lockstep_waits_ahead` off runs a lockstep row without the word L
	// past it, and `read_ahead_needs_arrival` off counts a word read ahead past the other PC's exit as it counts the row's own.
	struct link_profile
	{
		u32 latency = 1, jitter = 0, drop = 0; // frames one way, up to that many more at random, percent of datagrams lost
		u32 outage_from = 0, outage_to = 0;    // frames in which every datagram from the PC of port 0 is lost
	};

	struct pair_setup
	{
		scenario c;                              // the held fighter: world, port, actor and the ticks before the barrier
		u32 delay = 0;                           // D, and L on both PCs
		std::array<std::vector<u16>, 2> samples; // raw words by the boundary at which each port's pad was read
		link_profile link;
		u32 max_prediction = 5; // the launcher's prediction bound
		u32 lockstep_from = 0;  // the first boundary that runs in lockstep (the stretch after the fight)
		u64 seed = 1;
		bool confirm_reads_ahead = true, lockstep_waits_ahead = true, read_ahead_needs_arrival = true;
		std::optional<std::array<session_state, 2>> policies;
	};

	struct pair_result
	{
		const char* fault = nullptr;
		std::array<std::vector<std::pair<u32, int>>, 2> commits;
		u32 corrections = 0, read_ahead_corrections = 0, deepest = 0, holds = 0;
		// What both PCs confirmed, tick by tick: the words each port ran (a replay's input rows and a watcher's frames), the
		// state after the tick and the rule's record of it.
		std::vector<std::array<u16, 2>> words;
		std::vector<u64> digests;
		std::vector<std::array<port_record, 2>> rows;
		std::vector<std::vector<u8>> proofs;
	};

	inline constexpr u32 checkpoint_ring = 9, replay_slots = 8;

	struct datagram
	{
		u32 arrives = 0;
		std::int32_t confirmed = -1; // the newest of the receiver's ticks the sender has confirmed
		std::vector<std::pair<u32, u16>> words;
	};

	struct peer_side
	{
		u32 role = 0;
		fighter now; // the state before tick `next`
		std::array<std::optional<std::pair<u32, fighter>>, checkpoint_ring> checkpoints;
		std::vector<std::array<port_record, 2>> rows;
		std::vector<std::array<u16, 2>> ran, published_words;
		std::vector<u8> arrived;
		std::vector<u16> received;
		std::vector<u64> digests; // after each tick, as last run
		std::vector<std::vector<u8>> proofs;
		std::vector<std::optional<u64>> confirmed, published;
		std::vector<datagram> inbox;
		span_cache spans;
		u32 next = 0, scan_from = 0, confirmed_through = 0, published_through = 0;
		std::int32_t remote_confirmed = -1;
		u64 remote_confirmed_us = 0;
		pbd::peer_recovery::input_windows windows;
		bool done = false;
	};

	// Two records of one step read the same words ahead.
	inline bool same_use(const lookahead_use& a, const lookahead_use& b)
	{
		return a.mask == b.mask && a.no_fresh == b.no_fresh && a.source == b.source && a.word == b.word &&
		       a.uses_previous == b.uses_previous && a.previous_source == b.previous_source && a.previous_word == b.previous_word;
	}

	inline pair_result play_pair(const pair_setup& s)
	{
		const scenario& c = s.c;
		const u32 ticks = c.ticks, extent = ticks + s.delay + 1;
		pair_result result;
		u64 random = s.seed * 0x9e3779b97f4a7c15ull | 1;
		const auto next_random = [&]
		{
			random ^= random << 13;
			random ^= random >> 7;
			random ^= random << 17;
			return random;
		};
		// Port p's word at tick t: its pad read at boundary t - D.
		const auto word = [&](u32 port, u32 t) -> u16
		{
			return t >= s.delay && t - s.delay < s.samples[port].size() ? s.samples[port][t - s.delay] : u16{0};
		};
		std::array<peer_side, 2> pcs;
		for (u32 role = 0; role < 2; ++role)
		{
			peer_side& p = pcs[role];
			p.role = role;
			p.now = start(c);
			p.rows.resize(extent);
			p.ran.resize(extent);
			p.published_words.resize(extent);
			p.arrived.resize(extent);
			p.received.resize(extent);
			p.digests.resize(extent);
			if (s.policies)
				p.proofs.resize(extent);
			p.confirmed.resize(extent);
			p.published.resize(extent);
		}
		// The other PC has left the segment once it is past the barrier at `ticks`: its words from there count as neutral.
		const auto peer_left = [&](const peer_side& p, u32 t)
		{
			return pcs[1 - p.role].done && t >= ticks;
		};
		const auto usable = [&](const peer_side& p, u32 t)
		{
			return t < extent && (p.arrived[t] != 0 || peer_left(p, t));
		};
		const auto usable_ahead = [&](const peer_side& p, u32 t)
		{
			return t < extent && (p.arrived[t] != 0 || (!s.read_ahead_needs_arrival && peer_left(p, t)));
		};
		const auto remote_for = [&](const peer_side& p, u32 t) -> u16
		{
			return peer_inputs::predict(std::min(t, extent - 1), [&](u32 at) { return usable(p, at); }, [&](u32 at) { return p.received[at]; });
		};
		const auto remote_use = [](const peer_side& p, u32 t) -> const lookahead_use&
		{
			return p.rows[t][1 - p.role].use;
		};
		const auto execute = [&](peer_side& p, u32 t, u32 boundary)
		{
			p.checkpoints[t % checkpoint_ring] = std::pair{t, p.now};
			auto& row = p.rows[t];
			row = {};
			for (u32 port = 0; port < 2; ++port)
				carry(row[port], t ? &p.rows[t - 1][port] : nullptr, t);
			auto& words = p.ran[t];
			words[p.role] = word(p.role, t);
			words[1 - p.role] = remote_for(p, t);
			// The own port's words are fixed through the boundary + D; the other port's are what has arrived, or the prediction,
			// which a lockstep row never runs.
			const auto held_at = [&](u16 port, u32 source) -> std::optional<u16>
			{
				if (port == p.role)
					return source <= boundary + s.delay ? std::optional<u16>{held_mask(word(port, source))} : std::nullopt;
				if (t >= s.lockstep_from && !(source < extent && p.arrived[source]))
					return std::nullopt;
				return held_mask(remote_for(p, source));
			};
			scenario run = c;
			if (s.policies)
				run.hooks = (*s.policies)[p.role].on ? hook::rule : hook::none;
			const auto ahead = s.policies ? (*s.policies)[p.role].lookahead_of(row) : std::array<u32, 2>{s.delay, s.delay};
			tick(run, p.now, p.spans, row, t, words[c.port], ahead, held_at, words[1 - c.port]);
			p.digests[t] = p.now.digest();
			if (s.policies)
				p.proofs[t] = p.now.proof_bytes();
		};
		const auto confirm = [](peer_side& p, u32 through)
		{
			for (; p.confirmed_through < through; ++p.confirmed_through)
				p.confirmed[p.confirmed_through] = p.digests[p.confirmed_through];
		};
		const auto publish = [](peer_side& p, u32 through)
		{
			for (; p.published_through < through; ++p.published_through)
			{
				const auto t = p.published_through;
				p.published[t] = p.digests[t];
				p.published_words[t] = p.ran[t];
			}
		};
		// The boundary's scan: the first row from scan_from this PC cannot confirm, and the first that ran on a wrong word of
		// the other PC (`end` when none).
		const auto first_unconfirmed_row = [&](const peer_side& p, u32 end)
		{
			return peer_inputs::first_unconfirmed(p.scan_from, end, [&](u32 t) { return usable(p, t); }, s.confirm_reads_ahead,
				[&](u32 t) -> const lookahead_use&
				{
					return remote_use(p, t);
				},
				[&](u32 t)
				{
					return usable_ahead(p, t);
				});
		};
		const auto first_wrong_row = [&](const peer_side& p, u32 end, bool& read_ahead)
		{
			const auto received = [&](u32 t) -> std::optional<u16>
			{
				return usable_ahead(p, t) ? std::optional<u16>{held_mask(p.received[t])} : std::nullopt;
			};
			return peer_inputs::first_mispredicted(p.scan_from, end, [&](u32 t)
				{
					read_ahead = s.confirm_reads_ahead && known_misprediction(remote_use(p, t), received);
					return read_ahead;
				},
				[&](u32 t) { return usable(p, t) && p.ran[t][1 - p.role] != p.received[t]; });
		};
		const auto boundary = [&](peer_side& p, peer_side& other, u32 step)
		{
			const u64 now_us = 1 + u64{step} * 1'000'000 / 60;
			for (auto at = p.inbox.begin(); at != p.inbox.end();)
			{
				if (at->arrives > step)
				{
					++at;
					continue;
				}
				if (at->confirmed > p.remote_confirmed || !p.remote_confirmed_us)
				{
					p.remote_confirmed = at->confirmed;
					p.remote_confirmed_us = now_us;
				}
				for (const auto& [t, value] : at->words)
				{
					if (!p.arrived[t])
					{
						p.arrived[t] = 1;
						p.received[t] = value;
					}
					else if (p.received[t] != value)
						result.fault = "peer_conflicting_duplicate";
				}
				at = p.inbox.erase(at);
			}
			const u32 index = p.next;
			datagram sent;
			sent.arrives = step + s.link.latency + (s.link.jitter ? static_cast<u32>(next_random() % (s.link.jitter + 1)) : 0u);
			sent.confirmed = static_cast<std::int32_t>(p.confirmed_through) - 1;
			const auto [first, last] = p.windows.choose(index, std::min(index + s.delay, extent - 1),
				p.remote_confirmed, p.remote_confirmed_us, now_us);
			for (u32 t = first; t <= last; ++t)
				sent.words.push_back({t, word(p.role, t)});
			const bool outage = p.role == 0 && step >= s.link.outage_from && step < s.link.outage_to;
			if (next_random() % 100 >= s.link.drop && !outage)
				other.inbox.push_back(std::move(sent));
			if (p.done)
				return;
			const u32 u = first_unconfirmed_row(p, index);
			bool read_ahead = false;
			if (index == ticks)
			{
				// The segment barrier: nothing before it can run again.
				if (!peer_inputs::barrier(index, ticks, u, first_wrong_row(p, index, read_ahead), result.fault))
					++result.holds;
				else
				{
					p.scan_from = index;
					confirm(p, index);
					publish(p, index);
					p.done = true;
				}
				return;
			}
			const auto ready = [&]
			{
				return usable(p, index) && (!s.lockstep_waits_ahead || !index ||
					lookahead_arrived(p.rows[index - 1][1 - p.role], index, s.delay, [&](u32 source)
					{
						return source >= extent || p.arrived[source];
					}));
			};
			if (!peer_inputs::wait(index, index >= s.lockstep_from, s.max_prediction,
					[&] { return std::optional{peer_inputs::sample{u}}; }, ready, [](u32) { return false; },
					[&](bool) { ++result.holds; return true; }))
				return;
			std::optional<u32> correction;
			const auto fault = peer_inputs::resolve(index, u, first_wrong_row(p, index, read_ahead), p.checkpoints.size(),
				[&](u32 first_wrong) { correction = first_wrong; },
				[&](u32 end) { p.scan_from = end; confirm(p, end); },
				[&](u32 end) { publish(p, end); });
			if (fault)
			{
				result.fault = fault;
				return;
			}
			if (correction)
			{
				const u32 m = *correction;
				const u32 depth = index - m;
				const auto& saved = p.checkpoints[m % checkpoint_ring];
				if (depth > replay_slots || !saved || saved->first != m)
				{
					result.fault = "peer_correction_beyond_ring";
					return;
				}
				if (depth > s.max_prediction)
					result.fault = "a correction deeper than the prediction bound";
				if (m < p.published_through)
					result.fault = "a correction runs a published row again";
				if (m >= s.lockstep_from)
					result.fault = "a correction runs a lockstep row again";
				p.now = saved->second;
				for (u32 t = m; t < index; ++t)
					execute(p, t, index);
				publish(p, peer_inputs::corrected_end(m, first_unconfirmed_row(p, index)));
				++result.corrections;
				result.read_ahead_corrections += read_ahead;
				result.deepest = std::max(result.deepest, depth);
			}
			execute(p, index, index);
			if (p.now.refusal)
				result.fault = p.now.refusal;
			++p.next;
		};
		for (u32 step = 0; !(pcs[0].done && pcs[1].done) && !result.fault; ++step)
		{
			if (step == 40 * (ticks + 50))
				result.fault = "the pair stalled";
			for (u32 k = 0; k < 2 && !result.fault; ++k)
			{
				const u32 role = (step + k) % 2;
				boundary(pcs[role], pcs[1 - role], step);
			}
		}
		for (u32 t = 0; t < ticks && !result.fault; ++t)
		{
			for (const peer_side& p : pcs)
				if (p.confirmed[t] != p.digests[t] || p.published[t] != p.digests[t])
					result.fault = "a confirmed or published row ran again";
				else if (p.published_words[t] != std::array<u16, 2>{word(0, t), word(1, t)})
					result.fault = "a published input differs from the delayed pad word";
			const lookahead_use &left = pcs[0].rows[t][c.port].use, &right = pcs[1].rows[t][c.port].use;
			if (pcs[0].digests[t] != pcs[1].digests[t])
				result.fault = "the PCs differ at a confirmed tick";
			else if (!same_use(left, right))
				result.fault = "the PCs read different words ahead";
			else if (s.policies && pcs[0].proofs[t] != pcs[1].proofs[t])
				result.fault = "the PCs differ in state bytes";
		}
		for (u32 role = 0; role < 2; ++role)
			result.commits[role] = pcs[role].now.commits;
		for (u32 t = 0; t < ticks; ++t)
		{
			result.words.push_back(pcs[0].published_words[t]);
			result.digests.push_back(pcs[0].digests[t]);
			result.rows.push_back(pcs[0].rows[t]);
			if (s.policies)
				result.proofs.push_back(pcs[0].proofs[t]);
		}
		return result;
	}

	// The same hold offline: each player's words on the ticks they pressed them.
	inline std::vector<std::pair<u32, int>> offline_commits(const scenario& c, const std::vector<u16>& held, const std::vector<u16>& thrower)
	{
		scenario offline = c;
		offline.hooks = hook::none;
		fighter f = start(offline);
		span_cache spans;
		std::vector<std::array<port_record, 2>> rows(c.ticks);
		const auto at = [](const std::vector<u16>& words, u32 t)
		{
			return t < words.size() ? words[t] : u16{0};
		};
		const auto nothing = [](u16, u32) -> std::optional<u16>
		{
			return std::nullopt;
		};
		for (u32 t = 0; t < c.ticks && !f.ended; ++t)
			tick(offline, f, spans, rows[t], t, at(held, t), {}, nothing, at(thrower, t));
		return f.commits;
	}

	// A held player's or a thrower's words in executed ticks, with directions that change every `every` ticks over
	// [from, to) and the presses on top.
	inline std::vector<u16> words_with(u32 length, const std::vector<press>& presses, u32 from = 0, u32 to = 0, u32 every = 4)
	{
		std::vector<u16> words = timeline(presses, length);
		for (u32 t = from; t < to && t < length; ++t)
			if (!(words[t] & (forward | pad_back)))
				words[t] |= (t - from) / every % 2 ? pad_back : forward;
		return words;
	}

	// One hold played by two PCs at every D from 1 to 6, on every link, with the held fighter on either side: both PCs end
	// on the same state at every tick and escapes match their offline or delayed reference. The thrower's moves land on
	// the same ticks at every delay (its pad is read D ticks before the tick that runs it); the held player's pad is read on
	// the ticks it is offline. Returns the corrections the read-ahead words caused.
	struct pair_case
	{
		const world* w = nullptr;
		std::vector<thrower_cancel> thrower;
		std::vector<u16> thrower_words; // by executed tick
		std::vector<u16> held_words;    // by boundary, the same as executed offline
		u32 ticks = 0, lockstep_from = 0;
		bool delayed = false, shared = false;
	};

	// A LAN, a link that loses and reorders, a late and lossy one, and one whose datagrams from port 0's PC stop for 40 frames.
	inline const std::array<link_profile, 4> links{{{1, 0, 0}, {3, 3, 15}, {6, 6, 30}, {3, 2, 10, 70, 110}}};

	inline u32 play_pairs(const pair_case& p, std::vector<std::pair<u32, int>>* offline_out = nullptr)
	{
		u32 read_ahead = 0;
		for (u16 side = 0; side < 2; ++side)
		{
			scenario c = base_of(*p.w, p.ticks);
			c.grab = ~0u;
			c.thrower = p.thrower;
			c.shared = p.shared;
			c.hooks = hook::rule;
			c.port = side;
			c.actor = side ? side_1 : side_0;
			const auto offline = offline_commits(c, p.held_words, p.thrower_words);
			if (offline_out)
				*offline_out = offline;
			for (u32 delay = 1; delay <= 6; ++delay)
				for (u32 link = 0; link < links.size(); ++link)
				{
					pair_setup s;
					s.c = c;
					s.delay = delay;
					s.samples[side] = p.held_words;
					s.samples[1 - side].assign(p.thrower_words.size(), 0);
					for (std::size_t b = 0; b + delay < p.thrower_words.size(); ++b)
						s.samples[1 - side][b] = p.thrower_words[b + delay];
					s.link = links[link];
					s.max_prediction = link >= 2 ? 8 : 5;
					s.lockstep_from = p.lockstep_from;
					s.seed = (u64{side} << 40) ^ (u64{delay} << 32) ^ (u64{link} << 24) ^ p.ticks ^ p.held_words.size();
					const pair_result r = play_pair(s);
					const std::string where = " (side " + std::to_string(side) + ", D " + std::to_string(delay) + ", link " + std::to_string(link) + ")";
					check(!r.fault, (r.fault ? r.fault : "") + where);
					auto samples = p.held_words;
					if (p.delayed)
						samples.insert(samples.begin(), delay, 0);
					const auto expected = p.delayed ? offline_commits(c, samples, p.thrower_words) : offline;
					check(r.commits[0] == expected && r.commits[1] == expected, "both PCs agree with the reference" + where);
					read_ahead += r.read_ahead_corrections;
				}
		}
		return read_ahead;
	}

	// The mount chain: the thrower's tackle (1+3 on tick 40) mounts the held fighter at 41 and starts the arm lock at the
	// mount's frame 45 (tick 85); the held player mashes 2 from the mount's frame 32 into the lock, then 1+2, and reverses.
	inline pair_case mount_chain_case(const world& w)
	{
		pair_case p;
		p.w = &w;
		p.thrower = {{0, held_mask(one | three), 1, 0xffff, 1, 1, 9}, {1, 0, 44, 44, 2, 1, 11}};
		p.ticks = 200;
		p.lockstep_from = 180;
		p.thrower_words = words_with(240, {{40, one | three, 1}}, 5, 200, 7);
		p.held_words = words_with(240, {{72, two, 1}, {75, two, 1}, {78, two, 1}, {81, two, 1}, {84, two, 1}, {87, two, 1}, {90, both, 1}}, 30, 120, 4);
		return p;
	}
} // namespace throw_fixture
