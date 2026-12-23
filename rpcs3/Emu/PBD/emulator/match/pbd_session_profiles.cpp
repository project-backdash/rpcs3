// Guest player profiles, costume records and agreed rank screens.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/match/pbd_spectator_standby.h"
#include "Emu/PBD/emulator/replay/pbd_replay_standby.h"
#include "Emu/PBD/emulator/match/pbd_spectator_boundary_steps.h"
#include "Emu/PBD/emulator/match/pbd_lobby_command_steps.h"
#include "Emu/PBD/emulator/match/pbd_rank_screens.h"
#include "Emu/PBD/emulator/customs/pbd_custom_catalogue_native.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

// Writes both players' names and ranks into the stock player records, only the bytes that differ. False when a record
// fails.
bool pbd::session_runtime::profile_steps::store_game_profiles(const std::array<std::string_view, 2>& names,
	const std::array<u32, 2>& ranks)
{
	bool ok = true;
	for (u32 side = 0; side < 2; side++)
	{
		auto name = pbd::game_profile::encode_name(names[side]);
		auto held = name;
		u8 rank = pbd::game_profile::rank_byte(ranks[side]), held_rank = rank;
		const u32 name_at = pbd::game_profile::name_address(side), rank_at = pbd::game_profile::rank_address(side);
		if (!host.access(name_at, held.data(), static_cast<u32>(held.size()), false) || !host.access(rank_at, &held_rank, 1, false))
		{
			ok = false;
			continue;
		}
		if (held != name && !host.access(name_at, name.data(), static_cast<u32>(name.size()), true))
			ok = false;
		if (held_rank != rank && !host.access(rank_at, &rank, 1, true))
			ok = false;
	}
	return ok;
}

// Writes both players' PLAYER DATA numbers, apart from names so a failure here never stops those. False when a record
// fails.
bool pbd::session_runtime::profile_steps::store_game_records(const std::array<pbd::game_profile::record, 2>& records)
{
	bool ok = true;
	for (u32 side = 0; side < 2; side++)
	{
		auto words = pbd::game_profile::encode_record(records[side]);
		auto held = words;
		const u32 at = pbd::game_profile::wins_address(side);
		if (!host.access(at, held.data(), static_cast<u32>(held.size()), false))
		{
			ok = false;
			continue;
		}
		if (held != words && !host.access(at, words.data(), static_cast<u32>(words.size()), true))
			ok = false;
	}
	return ok;
}

// What a lobby set's bar would show at this boundary; an in-game set maps each row to its base character first.
std::array<std::optional<pbd::game_profile::record>, 2> pbd::session_runtime::profile_steps::shown_game_records()
{
	if (!match.lobby.channel)
		return {};
	if (pbd::set_channel::in_game(match.lobby.channel->identity()) && !match.lobby.channel->knows_characters())
	{
		std::array<u8, (pbd::set_channel::max_character_row + 1) * 0x24> table{};
		if (host.access(0x4403c0, table.data(), static_cast<u32>(table.size()), false))
		{
			// A row naming no base character stands for itself alone.
			pbd::set_channel::row_characters characters{};
			for (u32 row = 0; row < characters.size(); ++row)
			{
				const u32 character = u32{table[row * 0x24]} << 8 | table[row * 0x24 + 1];
				characters[row] = static_cast<u16>(character <= pbd::character_rule::jinpachi ? character : 0x8000u | row);
			}
			match.lobby.channel->hold_characters(characters);
		}
	}
	std::array<u32, 2> rows{~0u, ~0u};
	if (!host.read_word(game_address::selected_rows[0], rows[0]) || !host.read_word(game_address::selected_rows[1], rows[1]))
		rows = {~0u, ~0u};
	return match.lobby.channel->shown_records(rows);
}

pbd::player_plates::plan pbd::session_runtime::profile_steps::shown_friend_plates()
{
	std::array<u32, 2> rows{~0u, ~0u};
	if (!host.read_word(game_address::selected_rows[0], rows[0]) || !host.read_word(game_address::selected_rows[1], rows[1]))
		rows = {~0u, ~0u};
	return match.lobby.friend_plates ? pbd::player_plates::selected(*match.lobby.friend_plates, rows) : pbd::player_plates::plan{};
}

// Plan the selected character's table rank before announcing the display word to the peer.
std::array<std::optional<u32>, 2> pbd::session_runtime::profile_steps::shown_game_ranks()
{
	if (!match.lobby.channel)
		return {};
	std::array<u32, 2> rows{~0u, ~0u};
	if (!host.read_word(game_address::selected_rows[0], rows[0]) || !host.read_word(game_address::selected_rows[1], rows[1]))
		rows = {~0u, ~0u};
	return match.lobby.channel->shown_ranks(rows);
}

// The PLAYER DATA numbers the bars change to: at a scene barrier only numbers both PCs announced, so both always write
// the same bytes.
std::array<std::optional<pbd::game_profile::record>, 2> pbd::session_runtime::profile_steps::agreed_game_records(std::optional<u32> segment)
{
	if (!match.peer.enabled)
		return shown_game_records();
	if (!segment)
		return {};
	const u32 own = engine.session.segments.records, other = engine.session.segments.peer_records[*segment % 8];
	const bool agreed = own == other;
	if (agreed != match.lobby.records_agreed)
		host.log.notice("Lobby set: from segment %u the PLAYER DATA bars show %s (0x%x here, 0x%x on the other PC).", *segment,
			agreed ? "the numbers both PCs hold" : "zeros", own, other);
	match.lobby.records_agreed = agreed;
	return agreed ? match.lobby.records_plan : std::array<std::optional<pbd::game_profile::record>, 2>{};
}

// Write agreed player records only at a shared boundary with no pending re-execution.
// See docs/design/lobby-presentation.md.
void pbd::session_runtime::profile_steps::write_game_profiles(u32 boundary, u32 scene, std::optional<u32> segment)
{
	write_custom_looks(boundary, scene);
	if (!match.lobby.channel)
	{
		if (match.lobby.friend_plates)
		{
			if (pbd::game_profile::records_may_change(scene))
			{
				const bool same = !match.peer.enabled || (segment && engine.session.segments.records == engine.session.segments.peer_records[*segment % 8]);
				match.lobby.friend_shown = pbd::player_plates::agreed(match.peer.enabled ? match.lobby.friend_plan : shown_friend_plates(), same);
			}
			const auto& shown = match.lobby.friend_shown;
			const bool named = store_game_profiles({shown.names[0], shown.names[1]}, shown.ranks);
			const bool counted = store_game_records({});
			if (!named || !counted)
				host.log.warning("Friend player profiles could not be written at boundary %u.", boundary);
			if (scene == 16u || scene == 17u)
				host.log.notice("Friend game: %s (rank %u) and %s (rank %u), both 0 W 0 L, from boundary %u.",
					shown.names[0], u32{pbd::game_profile::rank_byte(shown.ranks[0])},
					shown.names[1], u32{pbd::game_profile::rank_byte(shown.ranks[1])}, boundary);
		}
		return;
	}
	if (pbd::game_profile::records_may_change(scene))
	{
		const bool agreed = !match.peer.enabled || (segment && engine.session.segments.records == engine.session.segments.peer_records[*segment % 8]);
		match.lobby.ranks_shown = pbd::game_profile::agreed_ranks(match.peer.enabled ? match.lobby.ranks_plan : shown_game_ranks(), agreed);
		for (u32 side = 0; side < 2; ++side)
			if (match.lobby.ranks_shown[side])
				match.lobby.channel->hold_rank(side == 0 ? pbd::set_channel::side::left : pbd::set_channel::side::right, *match.lobby.ranks_shown[side]);
	}
	keep_promoted_ranks(boundary);
	const auto& set = match.lobby.channel->identity();
	const bool named = store_game_profiles({set.left.name, set.right.name}, {set.left.rank, set.right.rank});
	bool counted = true;
	if (pbd::game_profile::records_may_change(scene))
	{
		match.lobby.records_shown = agreed_game_records(segment);
		const auto& shown = match.lobby.records_shown;
		counted = store_game_records({shown[0].value_or(pbd::game_profile::record{}), shown[1].value_or(pbd::game_profile::record{})});
	}
	if (!named)
	{
		host.log.error("Lobby set: the players' names could not be written into the game's records at boundary %u.", boundary);
		return;
	}
	if (!counted)
		host.log.warning("Lobby set: the PLAYER DATA numbers could not be written into the game's records at boundary %u.", boundary);
	if (scene != 16u && scene != 17u)
		return;
	const auto& shown = match.lobby.records_shown;
	u32 mode = 0, players = 0, humans = 0;
	const bool words_read = host.read_word(pbd::supported_game::game_mode_address, mode) && host.read_word(game_address::player_count, players) && host.read_word(game_address::human_mask, humans);
	const auto plate = [&](u32 side)
	{
		return words_read && pbd::game_profile::plate_drawn(mode, players, humans, side) ? "drawn" : "not drawn";
	};
	const auto numbers = [&](u32 side)
	{
		return shown[side] ? fmt::format("%u W %u L", shown[side]->wins, shown[side]->losses) : std::string("no record");
	};
	host.log.notice("Lobby set: game %u shows %s (rank %u, %s, plate %s) and %s (rank %u, %s, plate %s) under the life bars from boundary %u.",
		set.game_number, set.left.name, u32{pbd::game_profile::rank_byte(set.left.rank)}, numbers(0), plate(0),
		set.right.name, u32{pbd::game_profile::rank_byte(set.right.rank)}, numbers(1), plate(1), boundary);
}

// Fixed looks follow the shared profile barriers. Table picks wait for scene 2, after the selector refills both cards and
// before model loading. Rebuilding defaults too prevents the previous game's costume leaking into a repick.
void pbd::session_runtime::profile_steps::write_custom_looks(u32 boundary, u32 scene)
{
	bool active = false, selected_in_game = false;
	pbd::custom_wire::pair picks;
	if (match.lobby.channel)
	{
		const auto& set = match.lobby.channel->identity();
		active = set.left.custom_fields || set.right.custom_fields;
		selected_in_game = pbd::set_channel::in_game(set);
		picks = {set.left.look, set.right.look};
		if (selected_in_game)
		{
			const std::array<const pbd::set_channel::fighter*, 2> players{&set.left, &set.right};
			for (u32 side = 0; side < 2; ++side)
			{
				u32 row = 0;
				if (host.read_word(game_address::selected_rows[0] + side * 4, row))
					picks[side] = pbd::custom_wire::resolve({match.lobby.look_slots[side], players[side]->look_table}, row);
			}
		}
	}
	else if (engine.direct_match.owns_game())
	{
		picks = engine.direct_match.player_looks();
		active = picks[0] || picks[1];
	}
	else if (spectator.channel.get())
	{
		const auto& binding = spectator.channel.get()->identity();
		active = binding.custom_fields;
		selected_in_game = binding.in_game;
		picks = binding.looks;
		if (selected_in_game)
			for (u32 side = 0; side < 2; ++side)
			{
				u32 row = 0;
				if (host.read_word(game_address::selected_rows[0] + side * 4, row))
					picks[side] = pbd::custom_wire::resolve({match.lobby.look_slots[side], binding.look_tables[side]}, row);
			}
	}
	if (!active)
	{
		match.lobby.looks_shown = {};
		return;
	}
	if (!pbd::custom_catalogue::current())
		pbd::custom_catalogue::reject_missing();
	if (selected_in_game && scene != 2)
		return;
	match.lobby.looks_shown = {};
	for (u32 side = 0; side < 2; ++side)
	{
		u32 selected = 0;
		if (!host.read_word(game_address::selected_rows[0] + side * 4, selected) || selected >= 84)
			continue;
		if (!selected_in_game && picks[side])
			selected = picks[side]->value[0];
		pbd::custom_look::look wanted{selected};
		if (picks[side] && picks[side]->value[0] == selected)
			if (const auto decoded = pbd::custom_wire::unpack(picks[side]->value))
			{
				wanted = *decoded;
				match.lobby.looks_shown[side] = picks[side];
			}
		const auto worn = pbd::custom_look::shown(wanted);
		const auto* row = pbd::custom_look::catalogue_row(selected);
		if (!row)
			continue;
		std::array<u8, pbd::custom_look::blocks_size> saved{}, held{};
		bool written = host.access(pbd::custom_look::save_blocks_address(row->fighter), saved.data(), saved.size(), false);
		auto blocks = pbd::custom_look::record_blocks(saved, worn);
		written = written && host.access(pbd::custom_look::record_address(side), blocks.data(), blocks.size(), true) &&
		          host.access(pbd::custom_look::record_address(side), held.data(), held.size(), false) && held == blocks;
		host.log.notice("Custom look at resource boundary %u: side %u row %u slot %u; record %s; items %04x %04x %04x %04x.",
			boundary, side, selected, match.lobby.looks_shown[side] ? match.lobby.looks_shown[side]->slot : 0,
			written ? "written" : "not written", worn.items[0], worn.items[1], worn.items[2], worn.items[3]);
	}
}

// Plan from stakes agreed at the preceding barrier (local launcher stakes without a peer), before game_preparing records
// the values for spectators and replays. A new set has no stakes until the command following next_set supplies them.
pbd::rank_stakes::game_values pbd::session_runtime::profile_steps::plan_rank_screens(const pbd::set_channel::command& command, bool next_set)
{
	pbd::rank_stakes::game_values values;
	if (!pbd::rank_screens::configured().screens || !match.lobby.channel || !match.lobby.set)
		return values;
	const pbd::rank_stakes::score games{command.games.left, command.games.right};
	const u32 first_to = match.lobby.channel->identity().first_to_games;
	const auto& stakes = match.peer.enabled ? match.lobby.agreed_stakes : match.lobby.rank_stakes;
	if (stakes && !next_set)
		values = pbd::rank_stakes::plan(*stakes, games, first_to);
	else if (match.peer.enabled && match.lobby.rank_stakes && !next_set && pbd::rank_stakes::plan(*match.lobby.rank_stakes, games, first_to).any())
		host.log.warning("Lobby set: game %u has stakes here, but the two PCs did not hold the same stakes at the last scene "
						 "barrier; it is written without them.",
			command.game_number);
	match.lobby.set->rank_screens(values.any() ? std::optional(values) : std::nullopt);
	return values;
}

// Hold these values until the next game's command, using the manifest ranks after any next_set update.
void pbd::session_runtime::profile_steps::arm_rank_screens(const pbd::rank_stakes::game_values& values)
{
	if (!pbd::rank_screens::configured().screens || !match.lobby.channel)
		return;
	const auto& set = match.lobby.channel->identity();
	pbd::rank_screens::arm(values, {set.left.rank, set.right.rank});
	if (values.any())
		host.log.notice("Lobby set: game %u is written with stakes %u/%u and rank-up ranks %d/%d.", set.game_number,
			values.stake[0], values.stake[1], values.promote[0], values.promote[1]);
}

// Launcher updates arrive independently; compare their announcements at the shared barrier so the next command plans
// identical rank screens on both peers. Mismatched announcements suppress stakes until they agree.
void pbd::session_runtime::profile_steps::settle_rank_stakes(u32 segment)
{
	if (!pbd::rank_screens::configured().screens || !match.lobby.channel)
		return;
	const u32 own = engine.session.segments.rank_stakes, other = engine.session.segments.peer_rank_stakes[segment % 8];
	const auto agreed = pbd::rank_stakes::agreed_stakes(own, other);
	if (agreed != match.lobby.agreed_stakes)
		host.log.notice("Lobby set: from segment %u the next game is planned %s (stakes 0x%x here, 0x%x on the other PC).", segment,
			agreed ? "from the stakes both PCs hold" : "without stakes", own, other);
	match.lobby.agreed_stakes = agreed;
}

// Preserve promotions confirmed by the guest's rank and change fields when writing player records again.
std::array<u32, 2> pbd::session_runtime::profile_steps::with_kept_promotions(std::array<u32, 2> ranks)
{
	if (!pbd::rank_screens::configured().screens)
		return ranks;
	const auto values = pbd::rank_screens::armed();
	for (u32 side = 0; side < 2; ++side)
	{
		u32 change = 0;
		u8 rank = 0;
		if (host.read_word(pbd::game_profile::change_address(side), change) && host.access(pbd::game_profile::rank_address(side), &rank, 1, false))
			if (const auto kept = pbd::rank_stakes::kept_promotion(values, side, change, rank))
				ranks[side] = *kept;
	}
	return ranks;
}

// At a confirmed scene boundary, retain guest-confirmed promotions in the manifest until next_set supplies settled ranks.
void pbd::session_runtime::profile_steps::keep_promoted_ranks(u32 boundary)
{
	const auto& set = match.lobby.channel->identity();
	const std::array<u32, 2> held{set.left.rank, set.right.rank};
	const auto kept = with_kept_promotions(held);
	for (u32 side = 0; side < 2; ++side)
	{
		if (kept[side] == held[side])
			continue;
		match.lobby.channel->hold_rank(side ? pbd::set_channel::side::right : pbd::set_channel::side::left, kept[side]);
		host.log.notice("Lobby set: %s keeps the promoted rank %u from boundary %u.", side ? set.right.name : set.left.name,
			u32{pbd::game_profile::rank_byte(kept[side])}, boundary);
	}
}
