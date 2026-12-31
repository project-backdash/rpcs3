// The function hooks' experiments and test controls. Only diagnostic builds compile this file.
#include "stdafx.h"
#include "Emu/PBD/emulator/game/pbd_function_hook_event.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/util/pbd_env_parse.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/emulator/match/pbd_hidden_selection.h"
#include "Emu/Cell/lv2/sys_timer.h"

#include <algorithm>

namespace pbd::fn_hook::detail
{
	namespace random_core = pbd::supported_game::random_core;
	namespace random_tls = pbd::supported_game::random_tls;
	using pbd::guest_memory::read_word;

	skip_experiments& hook_experiments::skipping() noexcept
	{
		static skip_experiments instance;
		return instance;
	}

	// Dispatch slot byte offsets are scalars, not code addresses; retain their documented hex syntax.
	static std::vector<u32> parse_slots(const char* name)
	{
		std::vector<u32> out;
		const auto text = env_text(name);
		for (usz pos = text.find_first_not_of(",; "); pos != text.npos;)
		{
			const auto end = text.find_first_of(",; ", pos);
			const auto token = std::string_view(text).substr(pos, end == text.npos ? end : end - pos);
			u64 value = 0;
			if (!pbd::env::parse_unsigned(token, value, 0xfffc, 16) || value % 4)
				configuration_errors.emplace_back(std::string(name) + ": invalid aligned slot offset");
			else
				out.push_back(static_cast<u32>(value));
			pos = end == text.npos ? end : text.find_first_not_of(",; ", end);
		}
		return out;
	}

	void hook_experiments::add_probes(config& c)
	{
		auto& e = skipping();
		e.guard = parse_number("PBD_SKIP_GUARD", 0) == 1;
		e.guard_record = e.guard || parse_number("PBD_SKIP_GUARD_RECORD", 0) == 1;
		c.test.skip_guard_taint = parse_number("PBD_TEST_SKIP_GUARD_TAINT", 0) == 1;
		c.test.skip_guard_missing = parse_number("PBD_TEST_SKIP_GUARD_MISSING", 0) == 1;
		if (e.guard_record)
		{
			c.skippable.insert(c.skippable.end(), universal_skip_entries.begin(), universal_skip_entries.end());
			sort_unique(c.skippable);
			// Three generator cores and all observed return sites. Unknown return sites refuse the skip.
			c.observed_sites.insert(c.observed_sites.end(), {random_core::c_library, random_core::passed_state, random_core::twister});
			c.observed_sites.insert(c.observed_sites.end(), guard_returns.begin(), guard_returns.end());
			sort_unique(c.observed_sites);
		}
	}

	// PBD_FN_SKIP_GATE: per-call gates (player_draw, effects_draw, stage_camera); other nonempty tokens are setup errors.
	static void configure_gates(config& c, skip_experiments& e)
	{
		const std::string gates = env_text("PBD_FN_SKIP_GATE");
		for (usz pos = 0; pos < gates.size();)
		{
			const usz end = std::min(gates.find(',', pos), gates.size());
			const std::string g = gates.substr(pos, end - pos);
			if (g == "player_draw")
				c.gate_player_draw = true;
			else if (g == "effects_draw")
				e.gate_effects_draw = true;
			else if (g == "stage_camera")
				c.gate_stage_camera = true;
			else if (!g.empty())
				configuration_errors.push_back(fmt::format("PBD_FN_SKIP_GATE: unknown gate '%s'", g));
			pos = end + 1;
		}
	}

	void hook_experiments::add_skips(config& c)
	{
		const auto requested = parse_list("PBD_FN_SKIP");
		c.skip.insert(c.skip.end(), requested.begin(), requested.end());
		configure_gates(c, skipping());
	}

	static void configure_registers(skip_experiments& e)
	{
		const auto text = env_text("PBD_FN_REGS");
		if (text.empty())
			return;
		std::string_view rest(text);
		for (int& index : e.registers)
		{
			const auto comma = rest.find(',');
			u64 value = 0;
			if (!pbd::env::parse_unsigned(rest.substr(0, comma), value, 32, 10) || (&index == &e.registers.back() && comma != rest.npos))
			{
				configuration_errors.emplace_back("PBD_FN_REGS: expected one or two decimal register indices (0..32)");
				return;
			}
			index = static_cast<int>(value);
			if (comma == rest.npos)
				return;
			rest.remove_prefix(comma + 1);
		}
	}

	static void configure_dispatch(skip_experiments& e)
	{
		// parse_list sorts, so read the two lists in their raw order instead.
		const auto sites = parse_raw("PBD_FN_DISPATCH");
		const auto slots = parse_slots("PBD_FN_DISPATCH_SLOTS");
		for (usz i = 0; i < sites.size(); i++)
			e.dispatch_sites.emplace_back(sites[i], i < slots.size() ? slots[i] : 8u);
		e.skippable_tasks = parse_list("PBD_FN_SKIP_TASKS");
	}

	void hook_experiments::configure()
	{
		configure_registers(skipping());
		configure_dispatch(skipping());
	}

	std::vector<std::pair<const char*, u32>> hook_experiments::required_probes()
	{
		std::vector<std::pair<const char*, u32>> out;
		for (const auto& [entry, slot] : skipping().dispatch_sites)
			out.emplace_back("Task dispatch", entry);
		return out;
	}

	void hook_experiments::begin_boundary(u32 tick, bool replay) noexcept
	{
		if (auto& e = skipping(); e.guard_record)
			e.guard_history.boundary(tick, replay);
	}

	static void effects_draw_gate(hook_event& event, skip_experiments& e)
	{
		if (!event.skip || event.address != session_sites.effects_draw || !e.gate_effects_draw)
			return;
		const u32 self = static_cast<u32>(event.ppu.gpr[3]);
		u32 vptr = 0, i = 0, w1 = 0, w2 = 0;
		u32 verdict = 3;
		if (!read_word(self, vptr))
			verdict = 3;
		else if (vptr != game_address::effect_emitter_class)
			verdict = 2;
		else if (!read_word(self + 0x5c, i) || i > 15)
			verdict = 3;
		else if (!read_word(game_address::effect_emitter_rates + 16 * i, w1) || !read_word(game_address::effect_emitter_rates + 16 * i + 0x100, w2))
			verdict = 3;
		else
			verdict = (w1 == 2u || w2 == 2u) ? 1 : 0;
		if (!verdict)
		{
			e.gate_effects_skipped++;
			return;
		}
		event.skip = false;
		e.gate_effects_vetoed++;
		recorded.skip_vetoed++;
		e.gate_effects_veto_reason[verdict]++;
	}

	void hook_experiments::gates(hook_event& event)
	{
		effects_draw_gate(event, skipping());
	}

	// Resolve a task's function descriptor: the node's own entry for slot 8, otherwise that slot of the node's function table.
	// Return the descriptor's guest entry address, or zero if any required word is unreadable.
	static u32 resolve_task(u32 node, u32 slot) noexcept
	{
		if (!node || !vm::check_addr(node, vm::page_readable, 0x30))
			return 0;
		u32 descriptor = slot == 8 ? +vm::read32(node + 0x2c) : 0u;
		if (!descriptor)
		{
			const u32 table = vm::read32(node);
			if (!table || !vm::check_addr(table, vm::page_readable, slot + 4))
				return 0;
			descriptor = vm::read32(table + slot);
		}
		if (!descriptor || !vm::check_addr(descriptor, vm::page_readable, 8))
			return 0;
		return vm::read32(descriptor);
	}

	static void task_dispatch(hook_event& event, skip_experiments& e)
	{
		e.task = 0;
		for (const auto& [address, slot] : e.dispatch_sites)
		{
			if (address != event.address)
				continue;
			e.task = resolve_task(static_cast<u32>(event.ppu.gpr[3]), slot);
			if (!event.skip && event.replay && e.task && std::binary_search(e.skippable_tasks.begin(), e.skippable_tasks.end(), e.task))
			{
				if (event.can_skip)
					event.skip = true;
				else
					e.ignored_skips++;
			}
			break;
		}
	}

	static void skip_guard(hook_event& event, skip_experiments& e)
	{
		if (!e.guard_record)
			return;
		const auto& ppu = event.ppu;
		const u32 address = event.address;
		const bool candidate = std::binary_search(universal_skip_entries.begin(), universal_skip_entries.end(), address);
		const u32 sp = static_cast<u32>(ppu.gpr[1]), lr = static_cast<u32>(ppu.lr), node = static_cast<u32>(ppu.gpr[3]);
		if (!event.replay)
		{
			skip_guard_history::tls_state tls{};
			const u32 r13 = static_cast<u32>(ppu.gpr[13]);
			const bool read = pbd::guest_memory::access(r13 - random_tls::seed_before_r13, tls.data(), 4, false) &&
			                  pbd::guest_memory::access(r13 + random_tls::flag_after_r13, tls.data() + 4, 1, false) &&
			                  pbd::guest_memory::access(r13 + random_tls::words_after_r13, tls.data() + 5, random_tls::words_bytes, false) &&
			                  (!candidate || (node && vm::check_addr(node, vm::page_readable, 4)));
			const u32 core = address == random_core::c_library ? 1u : address == random_core::passed_state ? 2u :
			                                                      address == random_core::twister          ? 4u :
			                                                                                                 0u;
			// A test's false entry state reads as a call that drew: the return finds another one.
			if (candidate && event.c.test.skip_guard_taint)
				tls[0] ^= 1;
			e.guard_history.observe(address, lr, node, sp, candidate, core, read, tls);
		}
		if (e.guard)
		{
			// This mode authorizes ONLY its own guarded entry set, and never bypasses a refusal
			// through the FN_SKIP/FN_SKIP_TASKS lists. Live execution always stays unmodified.
			event.skip = false;
			if (event.replay && event.can_skip && candidate)
			{
				// A test asks for a tick the history does not hold.
				const u32 tick = current_tick.load() + (event.c.test.skip_guard_missing ? 1 : 0);
				event.skip = e.guard_history.allow(tick, {address, lr, node}, sp) == skip_guard_history::allowed;
			}
		}
	}

	void hook_experiments::skips(hook_event& event)
	{
		task_dispatch(event, skipping());
		// Last to change skip: while the guard is on it drops what the list and the tasks chose and decides alone.
		skip_guard(event, skipping());
	}

	std::array<u64, 2> hook_experiments::row_values(const ppu_thread& ppu) noexcept
	{
		const auto& e = skipping();
		const auto value = [&](int index) -> u64
		{
			return index < 0 ? 0 : index == 32 ? ppu.lr :
			                                     ppu.gpr[index];
		};
		return {e.task ? e.task : value(e.registers[0]), value(e.registers[1])};
	}

	void hook_experiments::write_summary(const config& c, pbd::json::object_writer& summary)
	{
		const auto& e = skipping();
		std::string dispatch;
		for (const auto& [address, slot] : e.dispatch_sites)
			fmt::append(dispatch, "%s\"0x%x:%x\"", dispatch.empty() ? "" : ",", address, slot);
		summary.integer("skip_ignored", e.ignored_skips)
			.integer("gate_effects_skipped", e.gate_effects_skipped)
			.integer("gate_effects_vetoed", e.gate_effects_vetoed)
			.value("gate_effects_veto_reason", verdict_counts(e.gate_effects_veto_reason))
			.value("skip_tasks", address_list(e.skippable_tasks))
			.value("dispatch", '[' + dispatch + ']')
			.string("task_dispatch", fmt::format("0x%x", e.dispatch_sites.empty() ? 0u : e.dispatch_sites[0].first))
			.value("regs", fmt::format("[%d,%d]", e.registers[0], e.registers[1]))
			.boolean("skip_guard", e.guard)
			.boolean("skip_guard_record", e.guard_record);
		const auto& t = c.test;
		summary.integer("voice_test_delay_us", t.voice_delay_us)
			.integer("voice_test_delays", t.voice_delays.load())
			.integer("voice_test_stale", t.voice_stale.load());
	}

	static std::string guard_report(const config& c, const skip_experiments& e)
	{
		pbd::json::object_writer decisions, entries;
		for (u32 i = 0; i < skip_guard_history::count; i++)
			decisions.integer(skip_guard_history::names[i], e.guard_history.decisions[i]);
		for (const auto& [entry, n] : e.guard_history.skipped_entries)
			entries.integer(fmt::format("0x%x", entry), n);
		return pbd::json::object_writer{}
		    .integer("schema", 1)
		    .boolean("enabled", e.guard)
		    .string("key", "tick,entry,LR,task_or_object_r3")
		    .integer("history_ticks", 256)
		    .value("eligible", address_list(universal_skip_entries))
		    .value("decisions", decisions.text())
		    .value("skipped_entries", entries.text())
		    .integer("live_calls", e.guard_history.live_calls)
		    .integer("overflows", e.guard_history.overflows)
		    .integer("abandoned", e.guard_history.abandoned)
		    .boolean("test_taint", c.test.skip_guard_taint)
		    .boolean("test_missing", c.test.skip_guard_missing)
		    .line();
	}

	std::vector<std::pair<const char*, std::string>> hook_experiments::reports(const config& c)
	{
		std::vector<std::pair<const char*, std::string>> out;
		if (skipping().guard_record)
			out.emplace_back("fn-skip-guard.json", guard_report(c, skipping()));
		return out;
	}

	// Widens the game's free-check/claim window.
	void delay_free_check(ppu_thread& ppu, u32 address) noexcept
	{
		auto& t = cfg().test;
		if (address != game_code::voice_chosen || !t.voice_delay_us)
			return;
		const u32 voice = static_cast<u32>(ppu.gpr[3]);
		const auto n = t.voice_delays.fetch_add(1) + 1;
		// A guest-aware sleep releases the PPU scheduler slot; a host mutex/sleep alone can starve the other claimer.
		sys_timer_usleep(ppu, t.voice_delay_us);
		if (!ppu.check_state() && vm::check_addr(voice + 0x40, vm::page_readable, 1) && vm::read8(voice + 0x40))
		{
			t.voice_stale.fetch_add(1);
			pbd_fn_log.error(
				"stale voice claim: thread 0x%x voice 0x%x tick %u after free-check delay %u us", ppu.id, voice, current_tick.load(), t.voice_delay_us);
		}
		if (n <= 4)
			pbd_fn_log.warning("voice delay: thread 0x%x voice 0x%x tick %u (%u us)", ppu.id, voice, current_tick.load(), t.voice_delay_us);
	}

	// Stage steering reads the select screen's work and player records from its live input call.
	void note_select_screen(ppu_thread& ppu, u32 address, bool replay) noexcept
	{
		auto& t = cfg().test;
		if (t.steer_stage && !replay && address == pbd::hidden_selection::select_input &&
			static_cast<u32>(ppu.lr) == pbd::hidden_selection::select_input_return)
		{
			t.select_work = static_cast<u32>(ppu.gpr[3]);
			t.select_players = static_cast<u32>(ppu.gpr[4]);
		}
	}
} // namespace pbd::fn_hook::detail

namespace pbd::fn_hook
{
	u16 steer_stage_sample(u32 role, u32 tick, u16 raw) noexcept
	{
		auto& c = detail::cfg().test;
		if (!c.steer_stage || role > 1)
			return raw;
		// Test input starts neutral while the options handshake prepublishes its bootstrap ticks.
		if (tick == 0)
			return 0;
		if (role != 1 || !vm::check_addr(pbd::supported_game::scene_address, vm::page_readable, 4) ||
			vm::read32(pbd::supported_game::scene_address) != pbd::supported_game::scene::character_select)
			return raw;
		const u32 player = c.select_players + 0x78 * role;
		if (!c.select_work || !c.select_players || !vm::check_addr(player, vm::page_readable, 0x78) ||
			!vm::check_addr(c.select_work, vm::page_readable, 0x1b0) || vm::read8(player + 0x20) != 13)
			return raw;
		// State 13 dispatches to the stage choice input handler. Mode 1 is roulette,
		// mode 0 the new stages, mode 2 the old stages. Only published local button words change.
		const u32 work = c.select_work, mode = vm::read32(work + 0x104), cursor = vm::read32(work + 0xfc);
		const u32 count = vm::read32(work + 0x110);
		if (!count || count > 21 || mode > 2)
			return 0;
		u32 wanted = ~0u;
		for (u32 i = 0; i < count; i++)
			if (vm::read32(work + 0x118 + 4 * i) == c.steer_stage)
				wanted = i;
		// Final stage 0x23 normalizes to 0x25 in VS when the final boss is absent.
		if (wanted == ~0u && c.steer_stage == 0x25)
			for (u32 i = 0; i < count; i++)
				if (vm::read32(work + 0x118 + 4 * i) == 0x23u)
					wanted = i;
		if (cursor != c.steer_last_cursor || mode != c.steer_last_mode)
		{
			pbd_fn_log.warning(
				"Stage steering tick %u: target 0x%x work 0x%x mode %u cursor %u wanted %u count %u", tick, c.steer_stage, work, mode, cursor, wanted, count);
			c.steer_last_cursor = cursor;
			c.steer_last_mode = mode;
		}
		if (wanted == ~0u || tick % 24 >= 6)
			return 0; // fail closed; six-tick press, eighteen-tick release
		if (mode != 0)
			return pad_bits::up; // From roulette -> new list; repeats from old -> roulette -> new
		if (cursor >= count)
			return 0;
		if (cursor == wanted)
			return pad_bits::cross;
		return pad_bits::right; // Wraps through the stock list
	}
} // namespace pbd::fn_hook
