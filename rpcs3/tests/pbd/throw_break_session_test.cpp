// A throw break between two PCs in the session's own loop. The pairs of throw_break_link.h run a model of that loop, which
// tries many delays and links; here the session itself predicts, corrects and confirms, and its probes run the rule.
#include "stand_in_fight.h"
#include "throw_break_link.h"

#include "Emu/PBD/core/game/pbd_supported_game.h"

#include <cstring>
#include <set>
#include <string>

using namespace throw_fixture;
using pbd::session_runtime::trace_snapshot;
using pbd::test::same_row;
using pbd::test::stand_in_fight;

namespace
{
	constexpr u32 delay = 3, last_tick = 79, extent = 100;

	// The pages with the two fighters and with the ports' slots.
	constexpr std::array<u32, 3> state_pages{0x10090000, 0x10091000, 0x10099000};

	memory load_state(const stand_in_fight& fight)
	{
		memory state;
		for (const u32 page : state_pages)
			std::memcpy(state.pages.emplace_back(page >> 12, std::array<u8, 4096>{}).second.data(), vm::get_super_ptr<const u8>(page), 4096);
		return state;
	}

	void store_pages(stand_in_fight& fight, const memory& pages)
	{
		for (const auto& [page, bytes] : pages.pages)
			fight.store_bytes(page << 12, bytes);
	}

	// What the model's fighter keeps beside its pages goes through guest memory too, so that a correction takes it back.
	struct kept_words
	{
		stand_in_fight& fight;
		const bool loading;
		u32 at = stand_in_fight::own_block;

		template <typename Value>
		void operator()(Value& value)
		{
			if (loading)
				value = static_cast<Value>(fight.load<u32>(at));
			else
				fight.store(at, static_cast<u32>(value));
			at += 4;
		}
		template <typename Item, typename Each>
		void list(std::vector<Item>& items, Each each)
		{
			u32 count = static_cast<u32>(items.size());
			(*this)(count);
			items.resize(count);
			for (Item& item : items)
				each(item);
		}

		void run(fighter& f)
		{
			bool queued = f.queued.has_value();
			queued_move next = f.queued.value_or(queued_move{});
			(*this)(queued);
			(*this)(next.target);
			(*this)(next.at);
			(*this)(next.entry);
			f.queued = queued ? std::optional{next} : std::nullopt;
			(*this)(f.current);
			(*this)(f.guess);
			(*this)(f.thrower_last);
			(*this)(f.thrower_before);
			(*this)(f.ended);
			(*this)(f.slot_changed);
			list(f.commits, [this](auto& commit)
				{
					(*this)(commit.first);
					(*this)(commit.second);
				});
			list(f.history, [this](step_fields& step)
				{
					(*this)(step.fresh);
					(*this)(step.held);
					(*this)(step.direction);
					(*this)(step.changed);
				});
		}
	};

	fighter load_fighter(stand_in_fight& fight, const world& w)
	{
		fighter f;
		f.g.banks = &w.lay.banks;
		f.g.state = load_state(fight);
		kept_words{fight, true}.run(f);
		return f;
	}

	void store_fighter(stand_in_fight& fight, fighter& f)
	{
		store_pages(fight, f.g.state);
		kept_words{fight, false}.run(f);
	}

	// The rule at the four probes as the game's code meets them: the fighter is in guest memory, and the step's values are in
	// the registers.
	struct session_probes
	{
		stand_in_fight& fight;
		const scenario& c;
		u32 changed_port_at = 0;
		u16 stock_buttons = 0;

		void load_word(fighter& f)
		{
			fight.thread().gpr[30] = c.port;
			// Give the probe a neutral interval ending at this input update. Only an actual remote
			// read in the later battle step can shorten it, on the first pass or during correction.
			auto& peer = fight.session.match().peer;
			auto& run = peer.confirmation;
			const auto index = fight.engine().throw_break.executing.value();
			const auto from = run.neutral_from, end = run.neutral_end;
			run.neutral_from = index;
			run.neutral_end = index + 1;
			call(f, word_load);
			const auto& use = fight.engine().rows.sample_at(index).throw_break[c.port].use;
			check(run.neutral_from == index + (c.port != peer.role && use.reads() ? 1u : 0u));
			run.neutral_from = from;
			run.neutral_end = end;
		}
		void latch(fighter& f, u16 held, u16 pressed)
		{
			fight.thread().gpr[7] = held;
			fight.thread().gpr[6] = pressed;
			call(f, latch_entry);
		}
		void enter_scan(fighter& f)
		{
			stock_buttons = read16(f.g, c.actor + actor_field::buttons);
			call(f, scan_entry);
		}
		void leave_scan(fighter& f)
		{
			call(f, scan_exit);
			check(read16(f.g, c.actor + actor_field::buttons) == stock_buttons, "the scan left a substituted button word");
		}

	private:
		void call(fighter& f, u32 pc)
		{
			// Present the other port only to the selected probe. It still belongs to the same actor's step.
			if (pc == changed_port_at)
				f.g.state.put16(c.actor + actor_field::port, static_cast<u16>(1 - c.port));
			store_pages(fight, f.g.state);
			fight.thread().gpr[31] = c.actor;
			fight.session.runtime.throw_break_probe(fight.thread(), pc);
			fight.check_alive();
			f.g.state = load_state(fight);
			if (pc == changed_port_at)
				f.g.state.put16(c.actor + actor_field::port, c.port);
		}
	};

	struct pc_result
	{
		std::vector<std::pair<u32, int>> commits;
		std::vector<stand_in_fight::played_tick> played;
		std::vector<trace_snapshot> rows;
		std::vector<u8> memory;
		s32 compared_through = -1;
	};

	// The hold on the PC of port `role`. The other PC's words come three to four ticks after the tick that runs them until the
	// throw is over, and in time from then on.
	pc_result play(const scenario& c, u32 role, const std::array<std::vector<u16>, 2>& words, const std::vector<trace_snapshot>* reported, bool single_restart = false,
		u32 changed_port_at = 0)
	{
		constexpr u32 needed_at_once = stand_in_fight::first_predicted + delay, over = 60;
		stand_in_fight::setup setup{.role = role, .fight_ticks = extent, .delay = delay, .words = words, .reported = reported};
		for (u32 t = 0; t < extent; ++t)
		{
			const u32 late = t + 3 + (t % 5 == 0), in_time = t <= needed_at_once ? 0 : t - delay;
			if (single_restart)
			{
				// A late direction rewinds just the first tick of the hold. The punch comes after this correction.
				const u32 arrival = t == 41 ? 42u : t >= 42 && t <= 44 ? 43u :
				                                                         in_time;
				setup.arrivals.push_back({t, arrival});
			}
			else
				setup.arrivals.push_back({t, t > needed_at_once && t < over ? late : in_time});
		}
		stand_in_fight fight(std::move(setup));
		fight.engine().throw_break.configure_peer(setting::on, true, delay);
		std::set<u32> blocks;
		for (const auto& [page, bytes] : c.w->lay.banks.pages)
			blocks.insert(page >> 4 << 16);
		for (const u32 block : blocks)
			fight.add_block(block);
		store_pages(fight, c.w->lay.banks);
		fighter first = start(c);
		store_fighter(fight, first);

		fight.play(last_tick, [&](const auto& held, const auto&)
			{
				if (single_restart && fight.tick() == 41)
					check(fight.engine().rows.published.load() <= 41, "the battle step can still read a predicted punch");
				fighter f = load_fighter(fight, *c.w);
				tick(c, f, session_probes{fight, c, changed_port_at}, fight.tick(), static_cast<u16>(held[c.port]), static_cast<u16>(held[1 - c.port]));
				store_fighter(fight, f);
			});
		const fighter last = load_fighter(fight, *c.w);
		check(!last.slot_changed, "a step left the slot other than the input update stored it");
		return {last.commits, std::move(fight.played), std::move(fight.published), fight.memory(), fight.session.match().peer.confirmation.hash_checked};
	}

	// The first tick that a correction ran again; none without a correction.
	std::optional<u32> first_restart(const std::vector<stand_in_fight::played_tick>& played)
	{
		for (const auto& [tick, again] : played)
			if (again)
				return tick;
		return std::nullopt;
	}
} // namespace

// The thrower grabs with 1+3 on tick 40, so the hold starts at 41, and the held player breaks with 1 at frame 1, 8 or 15 of
// the window. Both PCs read the held fighter's word the delay ahead, so the break lands on the tick it lands on offline.
PBD_TEST(PbdThrowBreakSession, BothPcsAgreeOnAThrowBreak)
{
	const world w = throw_world({{1, 15, 15, break_class::one}});
	const auto thrower_words = words_with(extent, {{40, one | three, 1}}, 5, extent, 6);
	for (u16 side = 0; side < 2; ++side)
		for (const u32 frame : {0u, 7u, 14u})
		{
			const u32 pressed = 41 + frame;
			const std::string where = " (side " + std::to_string(side) + ", pressed on tick " + std::to_string(pressed) + ")";
			scenario c = base_of(w, last_tick + 1);
			c.grab = ~0u;
			c.thrower = {{0, held_mask(one | three), 1, 0xffff, 1, 1}};
			c.hooks = hook::rule;
			c.port = side;
			c.actor = side ? side_1 : side_0;
			const auto held_words = words_with(extent, {{pressed, one, 1}});
			const auto expected = offline_commits(c, held_words, thrower_words);
			check(expected == std::vector<std::pair<u32, int>>{{41, 1}, {56, 2}}, "offline: the break, at frame 15");

			// The held player's pad is read on the ticks it is offline, and its words run the delay later.
			std::array<std::vector<u16>, 2> words;
			words[1 - side] = thrower_words;
			words[side].assign(delay, 0);
			words[side].insert(words[side].end(), held_words.begin(), held_words.end() - delay);
			const pc_result held = play(c, side, words, nullptr), thrower = play(c, 1 - side, words, &held.rows);
			check(held.commits == expected && thrower.commits == expected, "a PC lands a move on another tick than offline" + where);
			check(held.rows.size() == last_tick && std::equal(held.rows.begin(), held.rows.end(), thrower.rows.begin(), thrower.rows.end(), same_row),
				"the PCs differ at a confirmed tick" + where);
			check(std::equal(held.rows.begin(), held.rows.end(), thrower.rows.begin(), [&](const auto& a, const auto& b)
					  {
						  return same_use(a.row.throw_break[side].use, b.row.throw_break[side].use);
					  }),
				"the PCs read different words ahead" + where);
			check(held.memory == thrower.memory && thrower.compared_through == static_cast<s32>(last_tick) - 1, "the PCs end on different states" + where);
			check(first_restart(held.played).has_value(), "the held player's PC never ran a wrong word of the thrower" + where);
			// The word itself runs the delay later: only the word read ahead takes the thrower's PC back this far.
			check(first_restart(thrower.played) == pressed, "the thrower's PC did not go back to the first tick that read the press ahead" + where);
		}
}

PBD_TEST(PbdThrowBreakSession, ACorrectedInputWaitsForItsBattleStepBeforePublication)
{
	const world w = throw_world({{1, 15, 15, break_class::one}});
	scenario c = base_of(w, last_tick + 1);
	c.grab = ~0u;
	c.thrower = {{0, held_mask(one | three), 1, 0xffff, 1, 1}};
	c.hooks = hook::rule;
	c.port = 1;
	c.actor = side_1;
	const std::array<std::vector<u16>, 2> words{
		words_with(extent, {{40, one | three, 1}}),
		words_with(extent, {{41, pad_back, 1}, {41 + delay, one, 1}})};
	const auto result = play(c, 0, words, nullptr, true);
	check(std::count(result.played.begin(), result.played.end(), stand_in_fight::played_tick{41, true}) == 2);
	check(result.rows.size() == last_tick);
	const auto& use = result.rows[41].row.throw_break[1].use;
	check(use.source == 41 + delay && (use.word & one));
}

PBD_TEST(PbdThrowBreakSession, BothScanProbesBelongToTheWordLoad)
{
	auto escape = on(0, 0x2003, 2, 3, 11, 12);
	escape.extra = pair_class;
	const world w = single_escape(escape, 14);
	auto c = base_of(w, last_tick + 1);
	c.grab = 41;
	c.hooks = hook::rule;
	c.port = 1;
	c.actor = side_1;
	const std::array<std::vector<u16>, 2> words{std::vector<u16>(extent), words_with(extent, {{c.grab + 10 + delay, both, 1}})};
	const auto clean = play(c, 1, words, nullptr);
	check(!clean.commits.empty() && clean.commits.back().second == 2);
	for (const u32 pc : {scan_entry, scan_exit})
	{
		const auto other = play(c, 1, words, nullptr, false, pc);
		check(other.commits == clean.commits && other.memory == clean.memory);
	}
}
