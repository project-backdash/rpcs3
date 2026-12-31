#include "Emu/PBD/core/match/pbd_select_steering.h"

#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/match/pbd_character_rule.h"
#include "Emu/PBD/core/match/pbd_select_timer.h"
#include "Emu/PBD/core/match/pbd_stage_rule.h"

#include <algorithm>

namespace pbd::hidden_selection
{
	bool cursor_available(const tables& value, u32 cursor)
	{
		return pbd::character_rule::cursor_available(value.ban_jinpachi ? pbd::character_rule::rule::ban_jinpachi :
																		  pbd::character_rule::rule::stock,
			value, cursor);
	}

	std::optional<u32> directional_neighbor(const tables& value, u32 source, std::size_t direction)
	{
		if (!value.verified || !supported_availability(value.availability) || source >= value.grid.size() || direction >= directions.size())
			return {};
		auto cursor = source;
		// Like the stock select, follow the same directional neighbor until the fighter there is available.
		for (std::size_t skipped = 0; skipped < value.grid.size(); ++skipped)
		{
			cursor = value.grid[cursor].neighbor[direction];
			if (cursor >= value.grid.size())
				return {};
			if (cursor_available(value, cursor))
				return cursor;
		}
		return {};
	}

	std::optional<plan> resolve(const tables& value, u32 wanted)
	{
		if (!value.verified || wanted >= value.characters.size() || !supported_availability(value.availability))
			return {};
		const auto base = value.characters[wanted].character;
		if (value.ban_jinpachi && base == pbd::character_rule::jinpachi)
			return {};
		if (base >= value.costumes.size() || !(value.availability & (std::uint64_t{1} << base)))
			return {};
		const auto& rows = value.costumes[base].rows;
		if (rows.empty() || rows.size() > 5)
			return {};
		const auto count = rows.size();
		const auto offset = count <= 2 ? 0u : count == 3 && base == 7 ? 5u :
		                                  count == 3                  ? 10u :
		                                  count == 4                  ? 15u :
		                                                                20u;
		u16 button = 0;
		for (std::size_t i = 0; i < confirms.size(); ++i)
			if (value.buttons[offset + i] < count && rows[value.buttons[offset + i]] == wanted)
			{
				button = confirms[i];
				break;
			}
		if (!button)
			return {};
		std::optional<u32> cursor;
		for (u32 i = 0; i < value.grid.size(); ++i)
		{
			for (const auto next : value.grid[i].neighbor)
				if (next >= value.grid.size())
					return {};
			if (value.grid[i].character == base)
			{
				if (cursor)
					return {};
				cursor = i;
			}
		}
		if (!cursor || *cursor == pbd::character_rule::random_cursor)
			return {};
		return plan{*cursor, base, wanted, button};
	}

	std::optional<u16> move_toward(const tables& value, u32 source, u32 wanted)
	{
		if (!value.verified || !supported_availability(value.availability) || source >= value.grid.size() || !cursor_available(value, wanted))
			return {};
		if (source == wanted)
			return u16{0};
		std::array<int, 36> first{};
		first.fill(-1);
		first[source] = 4;
		std::array<u32, 36> queue{};
		std::size_t head = 0, tail = 1;
		queue[0] = source;
		while (head < tail)
		{
			const auto cursor = queue[head++];
			for (int direction = 0; direction < 4; ++direction)
			{
				const auto next = directional_neighbor(value, cursor, static_cast<std::size_t>(direction));
				if (!next)
					return {};
				if (first[*next] >= 0)
					continue;
				first[*next] = cursor == source ? direction : first[cursor];
				queue[tail++] = *next;
				if (*next == wanted)
					return directions[static_cast<std::size_t>(first[*next])];
			}
		}
		return {};
	}

	u16 driver::choose_character(const observation& now, bool press, const tables* live)
	{
		if (now.cursor >= mapping.grid.size())
			return reject("selection_cursor_unverified");
		if (now.cursor != local.cursor)
		{
			const auto direction = move_toward(mapping, now.cursor, local.cursor);
			if (!direction)
				return reject("selection_cursor_unreachable");
			return press ? *direction : 0;
		}
		// Resolve the live metadata again at confirmation; cached row arithmetic cannot bless a costume.
		const auto current = live ? resolve(*live, local.row) : std::optional<plan>{};
		if (!current || current->cursor != local.cursor || current->confirm != local.confirm || now.base_character != local.character)
			return reject("selection_costume_unverified");
		return press ? local.confirm : 0;
	}

	u16 driver::choose_stage(const observation& now, bool press)
	{
		if (now.stage_owner != wanted.local_role || now.stage_mode > 2 || now.new_stages.size() > 21 || now.old_stages.size() > 21)
			return reject("selection_stage_unverified");
		// The boss stage can keep its listed number when Jinpachi fights.
		const auto listed = [&](u32 stage)
		{
			return stage == wanted.stage || stage_rule::played(stage) == wanted.stage;
		};
		const auto find = [&](const std::vector<u32>& list)
		{
			return std::find_if(list.begin(), list.end(), listed);
		};
		const auto fresh = find(now.new_stages), old = find(now.old_stages);
		if (fresh == now.new_stages.end() && old == now.old_stages.end())
			return reject("selection_stage_unavailable");
		const auto mode = fresh != now.new_stages.end() ? 0u : 2u;
		if (now.stage_mode != mode)
			return press ? pad_bits::up : 0;
		const auto& list = mode ? now.old_stages : now.new_stages;
		if (now.stage_cursor >= list.size())
			return reject("selection_stage_cursor_unverified");
		if (listed(list[now.stage_cursor]))
			return press ? pad_bits::cross : 0;
		return press ? pad_bits::right : 0;
	}

	u16 driver::choose(u32 source, const observation& now, u16 physical, const tables* live)
	{
		if (complete_)
			return physical;
		// A repick still samples neutral words at both gates around the VS screen.
		const std::uint64_t loading = wanted.repick ? gates.observe(source, now.scene, false) : 0;
		// The last permitted input can have reached battle. Check its result before timing out a still pending selection.
		if (source < origin || (now.scene != supported_game::scene::round_play && source - origin > wanted.limit + loading))
			return reject("selection_timeout");
		if (!now.verified || now.mode != supported_game::versus_mode || now.grid_mode != game_address::fighter_grid ||
			now.subscene != supported_game::scene::nothing_pending)
			return reject("selection_state_unverified");
		if (now.scene == supported_game::scene::round_play)
		{
			if (!now.applied_verified || (wanted.repick != 0u && now.applied_left != wanted.left_row) ||
				(wanted.repick != 1u && now.applied_right != wanted.right_row) ||
				(wanted.repick ? stage_rule::played(now.applied_stage) : now.applied_stage) != wanted.stage || now.applied_rounds != wanted.rounds)
				return reject("selection_applied_mismatch");
			complete_ = true;
			return 0; // Release starts with a neutral sample; held confirmation cannot become a combat input.
		}
		// Scenes the VS continuation passes without selector input stay neutral under the same checks and timeout;
		// completion still needs the agreed battle readback.
		if (now.scene <= supported_game::scene::resource_load ||
			(now.scene >= supported_game::scene::select_exit && now.scene <= supported_game::scene::last_before_battle) ||
			now.scene == supported_game::scene::round_load)
			return 0;
		if (now.scene != supported_game::scene::character_select || now.pad_role != wanted.local_role)
			return reject("selection_state_unsupported");
		const bool press = (source - origin) % pbd::select_timer::cadence_samples < pbd::select_timer::press_samples;
		// A repick chooser's own word reaches its select except in the stage state; its L1 never does, as that
		// would load this PC's save into its side.
		if (wanted.repick == wanted.local_role && now.state != pbd::select_timer::state_stage)
			return static_cast<u16>(physical & ~pbd::select_timer::save_load);
		if (now.state == pbd::select_timer::state_character)
			return choose_character(now, press, live);
		if (now.state == pbd::select_timer::state_handicap)
		{
			if (now.handicap != pbd::select_timer::even_handicap || now.committed_row != local.row)
				return reject("selection_handicap_unsupported");
			return press ? pad_bits::cross : 0;
		}
		if (now.state == pbd::select_timer::state_stage)
			return choose_stage(now, press);
		return pbd::select_timer::waiting_state(now.state) ? 0 : reject("selection_state_unsupported");
	}

	bool driver::begin(request value, tables native, u32 first_source)
	{
		if (mapping.verified || value.local_role > 1 || value.rounds != 3 || value.stage > supported_game::max_stage_id || (value.repick && *value.repick > 1) ||
			!value.limit)
		{
			reject("selection_request_unsupported");
			return false;
		}
		const auto left = resolve(native, value.left_row), right = resolve(native, value.right_row);
		if ((value.repick != 0u && !left) || (value.repick != 1u && !right))
		{
			reject("selection_row_unavailable");
			return false;
		}
		wanted = value;
		mapping = std::move(native);
		origin = first_source;
		if (value.repick != value.local_role)
			local = value.local_role ? *right : *left;
		return true;
	}

	u16 driver::sample(u32 source, const observation& now, u16 physical, const tables* live)
	{
		if (!mapping.verified || error_)
			return 0;
		if (last && source == last->first)
			return last->second;
		if (last && source < last->first)
			return reject("selection_source_rewound");
		last.emplace(source, choose(source, now, physical, live));
		return last->second;
	}
} // namespace pbd::hidden_selection
