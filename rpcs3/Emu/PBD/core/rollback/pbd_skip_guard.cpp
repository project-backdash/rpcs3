#include "Emu/PBD/core/rollback/pbd_skip_guard.h"

namespace pbd::fn_hook
{
	void skip_guard_history::close(const frame& f, bool matched, bool readable, const tls_state& tls)
	{
		auto& t = history[f.tick % history.size()];
		if (t.tag != f.tick)
			return;
		auto& c = t.calls[f.identity];
		c.closes++;
		c.matched &= matched;
		c.readable &= f.readable && readable;
		c.drew |= f.drew;
		if (matched && f.readable && readable && f.tls != tls)
			c.drew |= 8;
	}

	void skip_guard_history::boundary(std::uint32_t tick, bool replay)
	{
		if (initialized && tick == current && replay == replaying)
			return;
		if (initialized && !replaying)
		{
			for (const auto& f : stack)
			{
				close(f, false, false, {});
				abandoned++;
			}
			stack.clear();
			auto& previous = history[current % history.size()];
			// A correction can begin before the live frame has ended. Only the next live frame shows that it did end.
			if (previous.tag == current && !replay && tick > current)
				previous.sealed = true;
		}
		initialized = true;
		current = tick;
		replaying = replay;
		replay_seen.clear();
		if (!replay)
		{
			auto& t = history[tick % history.size()];
			if (t.tag != tick)
			{
				t.calls.clear();
				t.tag = tick;
				t.sealed = false;
			}
			t.sealed = false;
		}
	}

	void skip_guard_history::observe(std::uint32_t pc, std::uint32_t lr, std::uint32_t node, std::uint32_t sp,
		bool candidate, std::uint32_t core, bool readable, const tls_state& tls)
	{
		if (!initialized || replaying)
			return;
		while (!stack.empty())
		{
			const auto& top = stack.back();
			if (pc == top.identity[1] && sp == top.stack)
			{
				close(top, true, readable, tls);
				stack.pop_back();
				break;
			}
			if (sp >= top.stack)
			{
				close(top, false, readable, tls);
				stack.pop_back();
				continue;
			}
			break;
		}
		if (core)
			for (auto& f : stack)
				f.drew |= core;
		if (!candidate)
			return;
		auto& t = history[current % history.size()];
		if (t.calls.size() >= 2048 || stack.size() >= 64)
		{
			// A truncated history authorizes nothing in this tick, including earlier calls.
			t.sealed = false;
			t.tag = ~0u;
			overflows++;
			stack.clear();
			return;
		}
		if (t.tag != current)
			return; // overflow poisoned this tick
		key identity{pc, lr, node};
		auto& c = t.calls[identity];
		c.calls++;
		c.stack = sp;
		c.readable &= readable && node != 0 && lr != 0;
		live_calls++;
		frame f{identity, current, sp, 0, readable, tls};
		stack.push_back(f);
	}

	skip_guard_history::refusal skip_guard_history::allow(std::uint32_t tick, const key& identity, std::uint32_t sp)
	{
		auto reason = missing_tick;
		const auto& t = history[tick % history.size()];
		if (initialized && replaying && tick == current && t.tag == tick)
		{
			const auto it = t.calls.find(identity);
			if (!t.sealed)
				reason = unfinished_tick;
			else if (it == t.calls.end())
				reason = missing_call;
			else
			{
				const auto& c = it->second;
				if (c.calls != 1)
					reason = ambiguous_call;
				else if (!c.matched || c.closes != 1)
					reason = unmatched_return;
				else if (c.drew)
					reason = generator_draw;
				else if (!c.readable)
					reason = unreadable_state;
				else if (c.stack != sp)
					reason = changed_stack;
				else if (!replay_seen.insert(identity).second)
					reason = extra_call;
				else
					reason = allowed;
			}
		}
		decisions[reason]++;
		if (reason == allowed)
			skipped_entries[identity[0]]++;
		return reason;
	}
} // namespace pbd::fn_hook
