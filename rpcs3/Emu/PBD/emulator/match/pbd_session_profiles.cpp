// Guest player profiles, costume records and agreed rank screens.
#include "stdafx.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/match/pbd_profile_steps.h"
#include "Emu/PBD/emulator/match/pbd_rank_screens.h"
#include "Emu/PBD/emulator/customs/pbd_custom_catalogue_native.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/util/pbd_bytes.h"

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
	if (!lobby.channel)
		return {};
	if (pbd::set_channel::in_game(lobby.channel->identity()) && !lobby.channel->knows_characters())
	{
		constexpr u32 stride = pbd::game_address::character_row_stride;
		std::array<u8, (pbd::set_channel::max_character_row + 1) * stride> table{};
		if (host.access(pbd::game_address::character_rows, table.data(), static_cast<u32>(table.size()), false))
		{
			// A row naming no base character stands for itself alone.
			pbd::set_channel::row_characters characters{};
			for (u32 row = 0; row < characters.size(); ++row)
			{
				const u32 character = pbd::bytes::be16(table.data() + row * stride);
				characters[row] = static_cast<u16>(character <= pbd::character_rule::jinpachi ? character : 0x8000u | row);
			}
			lobby.channel->hold_characters(characters);
		}
	}
	std::array<u32, 2> rows{~0u, ~0u};
	if (!host.read_word(game_address::selected_rows[0], rows[0]) || !host.read_word(game_address::selected_rows[1], rows[1]))
		rows = {~0u, ~0u};
	return lobby.channel->shown_records(rows);
}

pbd::player_plates::plan pbd::session_runtime::profile_steps::shown_friend_plates()
{
	std::array<u32, 2> rows{~0u, ~0u};
	if (!host.read_word(game_address::selected_rows[0], rows[0]) || !host.read_word(game_address::selected_rows[1], rows[1]))
		rows = {~0u, ~0u};
	return lobby.friend_plates ? pbd::player_plates::selected(*lobby.friend_plates, rows) : pbd::player_plates::plan{};
}

// Plan the selected character's table rank before announcing the display word to the peer.
std::array<std::optional<u32>, 2> pbd::session_runtime::profile_steps::shown_game_ranks()
{
	if (!lobby.channel)
		return {};
	std::array<u32, 2> rows{~0u, ~0u};
	if (!host.read_word(game_address::selected_rows[0], rows[0]) || !host.read_word(game_address::selected_rows[1], rows[1]))
		rows = {~0u, ~0u};
	return lobby.channel->shown_ranks(rows);
}

// The PLAYER DATA numbers the bars change to: at a scene barrier only numbers both PCs announced, so both always write
// the same bytes.
std::array<std::optional<pbd::game_profile::record>, 2> pbd::session_runtime::profile_steps::agreed_game_records(std::optional<u32> segment)
{
	if (!peer_enabled)
		return shown_game_records();
	if (!segment)
		return {};
	const u32 own = session.segments.records, other = session.segments.peer.slot(*segment).records;
	const bool agreed = own == other;
	if (agreed != lobby.records_agreed)
		host.log.notice("Lobby set: from segment %u the PLAYER DATA bars show %s (0x%x here, 0x%x on the other PC).", *segment,
			agreed ? "the numbers both PCs hold" : "zeros", own, other);
	lobby.records_agreed = agreed;
	return agreed ? lobby.records_plan : std::array<std::optional<pbd::game_profile::record>, 2>{};
}

// Write agreed player records only at a shared boundary with no pending re-execution.
// See docs/design/lobby-presentation.md.
bool pbd::session_runtime::profile_steps::write_game_profiles(u32 boundary, u32 scene, std::optional<u32> segment)
{
	if (!write_custom_looks(boundary, scene))
		return false;
	if (!lobby.channel)
	{
		if (lobby.friend_plates)
		{
			if (pbd::game_profile::records_may_change(scene))
			{
				const bool same = !peer_enabled || (segment && session.segments.records == session.segments.peer.slot(*segment).records);
				lobby.friend_shown = pbd::player_plates::agreed(peer_enabled ? lobby.friend_plan : shown_friend_plates(), same);
			}
			const auto& shown = lobby.friend_shown;
			const bool named = store_game_profiles({shown.names[0], shown.names[1]}, shown.ranks);
			const bool counted = store_game_records({});
			if (!named || !counted)
				host.log.warning("Friend player profiles could not be written at boundary %u.", boundary);
			if (pbd::supported_game::battle_scene(scene))
				host.log.notice("Friend game: %s (rank %u) and %s (rank %u), both 0 W 0 L, from boundary %u.",
					shown.names[0], u32{pbd::game_profile::rank_byte(shown.ranks[0])},
					shown.names[1], u32{pbd::game_profile::rank_byte(shown.ranks[1])}, boundary);
		}
		return true;
	}
	if (pbd::game_profile::records_may_change(scene))
	{
		const bool agreed = !peer_enabled || (segment && session.segments.records == session.segments.peer.slot(*segment).records);
		lobby.ranks_shown = pbd::game_profile::agreed_ranks(peer_enabled ? lobby.ranks_plan : shown_game_ranks(), agreed);
		for (u32 side = 0; side < 2; ++side)
			if (lobby.ranks_shown[side])
				lobby.channel->hold_rank(side == 0 ? pbd::set_channel::side::left : pbd::set_channel::side::right, *lobby.ranks_shown[side]);
		const auto& now = lobby.channel->identity();
		pbd::rank_screens::hold({now.left.rank, now.right.rank});
	}
	keep_promoted_ranks(boundary);
	const auto& set = lobby.channel->identity();
	const bool named = store_game_profiles({set.left.name, set.right.name}, {set.left.rank, set.right.rank});
	bool counted = true;
	if (pbd::game_profile::records_may_change(scene))
	{
		lobby.records_shown = agreed_game_records(segment);
		const auto& shown = lobby.records_shown;
		counted = store_game_records({shown[0].value_or(pbd::game_profile::record{}), shown[1].value_or(pbd::game_profile::record{})});
	}
	if (!named)
	{
		host.log.error("Lobby set: the players' names could not be written into the game's records at boundary %u.", boundary);
		return true;
	}
	if (!counted)
		host.log.warning("Lobby set: the PLAYER DATA numbers could not be written into the game's records at boundary %u.", boundary);
	if (!pbd::supported_game::battle_scene(scene))
		return true;
	const auto& shown = lobby.records_shown;
	u32 mode = 0, players = 0, humans = 0;
	const bool words_read = host.read_word(pbd::supported_game::game_mode_address, mode) && host.read_word(game_address::player_count, players) &&
	                        host.read_word(game_address::human_mask, humans);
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
	return true;
}

// Fixed looks follow the shared profile barriers. Table picks wait for the resource load, after the selector refills both
// cards and before model loading. Rebuilding defaults too prevents the previous game's costume leaking into a repick.
bool pbd::session_runtime::profile_steps::write_custom_looks(u32 boundary, u32 scene)
{
	using pbd::custom_look::record_result;
	bool active = false;
	pbd::custom_wire::pair picks;
	std::array<const std::vector<u8>*, 2> tables{};
	if (lobby.channel)
	{
		const auto& set = lobby.channel->identity();
		active = set.left.custom_fields || set.right.custom_fields;
		if (pbd::set_channel::in_game(set))
			tables = {&set.left.look_table, &set.right.look_table};
		else
			picks = {set.left.look, set.right.look};
	}
	else if (replay.owns_game())
	{
		picks = replay.player_looks();
		active = picks[0] || picks[1];
	}
	else if (watched)
	{
		const auto& binding = watched->identity();
		active = binding.custom_fields;
		if (binding.in_game)
			tables = {&binding.look_tables[0], &binding.look_tables[1]};
		else
			picks = binding.looks;
	}
	if (!active)
	{
		lobby.looks_shown = {};
		return true;
	}
	if (tables[0] && scene != pbd::supported_game::scene::resource_load)
		return true;
	// Each resource load starts a new pair of records. Later profile barriers may repeat the same fixed pick.
	if (scene == pbd::supported_game::scene::resource_load)
		lobby.looks_shown = {};
	for (u32 side = 0; side < 2; ++side)
	{
		auto& shown = lobby.looks_shown[side];
		auto& pick = picks[side];
		if (shown != pick)
			shown.reset();
		u32 selected = 0;
		if (!host.read_word(game_address::selected_rows[side], selected) ||
			selected >= pbd::custom_look::selectable_rows)
			continue;
		if (tables[side])
			pick = pbd::custom_wire::resolve(lobby.look_slots[side], *tables[side], selected);
		else if (pick)
			selected = pick->value[0];
		const auto decoded = pick ? pbd::custom_wire::unpack(pick->value) : std::nullopt;
		// A saved slot can be the row's default costume. Compare before normalisation could drop unverified equipment.
		if (pick && decoded != pbd::custom_look::look{selected} && !pbd::custom_catalogue::current())
			return false;
		const auto worn = pbd::custom_look::shown(decoded.value_or(pbd::custom_look::look{selected}));
		const auto result = pbd::custom_look::apply_record(host.access, side, worn);
		// A skipped rewrite leaves the earlier result intact. Only a successful read of different
		// equipment contradicts a completed write.
		if (result == record_result::different || !decoded)
			shown.reset();
		else if (result != record_result::skipped)
			shown = pick;
		const char* status = result == record_result::verified ? "written" : result == record_result::skipped ? "not written" :
		                                                                                                        "unverified";
		host.log.notice("Custom look at resource boundary %u: side %u row %u slot %u; record %s; items %04x %04x %04x %04x.",
			boundary, side, selected, pick ? pick->slot : 0, status, worn.items[0], worn.items[1], worn.items[2], worn.items[3]);
	}
	return true;
}

// Plan from stakes agreed at the preceding barrier (local launcher stakes without a peer), before game_preparing records
// the values for spectators and replays. A new set has no stakes until the command following next_set supplies them.
pbd::rank_stakes::game_values pbd::session_runtime::profile_steps::plan_rank_screens(const pbd::set_channel::command& command, bool next_set)
{
	pbd::rank_stakes::game_values values;
	if (!pbd::rank_screens::enabled() || !lobby.channel || !lobby.set)
		return values;
	const pbd::rank_stakes::score games{command.games.left, command.games.right};
	const u32 first_to = lobby.channel->identity().first_to_games;
	const auto& stakes = peer_enabled ? lobby.agreed_stakes : lobby.rank_stakes;
	if (stakes && !next_set)
		values = pbd::rank_stakes::plan(*stakes, games, first_to);
	else if (peer_enabled && lobby.rank_stakes && !next_set && pbd::rank_stakes::plan(*lobby.rank_stakes, games, first_to).any())
		host.log.warning("Lobby set: game %u has stakes here, but the two PCs did not hold the same stakes at the last scene "
						 "barrier; it is written without them.",
			command.game_number);
	lobby.set->rank_screens(values.any() ? std::optional(values) : std::nullopt);
	return values;
}

// Hold these values until the next game's command, using the manifest ranks after any next_set update.
void pbd::session_runtime::profile_steps::arm_rank_screens(const pbd::rank_stakes::game_values& values)
{
	if (!pbd::rank_screens::enabled() || !lobby.channel)
		return;
	const auto& set = lobby.channel->identity();
	pbd::rank_screens::arm(values, {set.left.rank, set.right.rank});
	if (values.any())
		host.log.notice("Lobby set: game %u is written with stakes %u/%u and rank-up ranks %d/%d.", set.game_number,
			values.stake[0], values.stake[1], values.promote[0], values.promote[1]);
}

// Launcher updates arrive independently; compare their announcements at the shared barrier so the next command plans
// identical rank screens on both peers. Mismatched announcements suppress stakes until they agree.
void pbd::session_runtime::profile_steps::settle_rank_stakes(u32 segment)
{
	if (!pbd::rank_screens::enabled() || !lobby.channel)
		return;
	const u32 own = session.segments.rank_stakes, other = session.segments.peer.slot(segment).rank_stakes;
	const auto agreed = pbd::rank_stakes::agreed_stakes(own, other);
	if (agreed != lobby.agreed_stakes)
		host.log.notice("Lobby set: from segment %u the next game is planned %s (stakes 0x%x here, 0x%x on the other PC).", segment,
			agreed ? "from the stakes both PCs hold" : "without stakes", own, other);
	lobby.agreed_stakes = agreed;
}

// Preserve promotions confirmed by the guest's rank and change fields when writing player records again.
std::array<u32, 2> pbd::session_runtime::profile_steps::with_kept_promotions(std::array<u32, 2> ranks)
{
	if (!pbd::rank_screens::enabled())
		return ranks;
	const auto values = pbd::rank_screens::armed();
	for (u32 side = 0; side < 2; ++side)
	{
		if (values.promote[side] < 0)
			continue;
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
	const auto& set = lobby.channel->identity();
	const std::array<u32, 2> held{set.left.rank, set.right.rank};
	const auto kept = with_kept_promotions(held);
	for (u32 side = 0; side < 2; ++side)
	{
		if (kept[side] == held[side])
			continue;
		lobby.channel->hold_rank(side ? pbd::set_channel::side::right : pbd::set_channel::side::left, kept[side]);
		host.log.notice("Lobby set: %s keeps the promoted rank %u from boundary %u.", side ? set.right.name : set.left.name,
			u32{pbd::game_profile::rank_byte(kept[side])}, boundary);
	}
}
