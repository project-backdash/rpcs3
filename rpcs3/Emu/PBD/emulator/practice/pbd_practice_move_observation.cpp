#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/practice/pbd_practice_steps.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

namespace movement = pbd::practice::movement;

// Sample both fighters after controls; advancing dummy frames teach the resting stance, and move changes enter the capture.
void pbd::session_runtime::dummy_move_reader::read_moves(u32 index)
{
	dummy.rest.reset();
	const bool paired = in_match && fighters_linked();
	for (u32 side = 0; side < 2; ++side)
	{
		auto& sample = movement.moves[side];
		sample.reset();
		if (!paired)
			continue;
		const u32 actor = game_address::actor(side);
		u32 moveset = 0, table = 0, count = 0, entry = 0, other = 0;
		if (!read_word(actor + actor_field::moveset, moveset) || !moveset || !read_word(moveset + moveset_field::moves, table) ||
			!read_word(moveset + moveset_field::move_count, count) ||
			!read_word(actor + actor_field::move_entry, entry) || !read_word(actor + actor_field::move, other))
			continue;
		const auto current = movement::move_index(table, count, entry);
		if (!current)
			continue;
		// A moveset allocation is reused across characters, so its table and count are part of the identity.
		sample = practice_move_sample{*current, movement::move_index(table, count, other).value_or(0xffffffffu),
			((u64{moveset} << 32) | table) ^ (u64{count} << 16)};
	}
	const auto& dummy_sample = movement.moves[1];
	if (dummy_sample && dummy_sample->identity != movement.rest.identity)
	{
		movement.rest.reset(dummy_sample->identity);
		dummy.caps = 0;
		dummy.facing_caps = 0;
		dummy.facing_proven = false;
	}
	dummy.read_facing(paired);
	learn_dummy_rest(index, dummy_sample);
	if (!inputs.active())
		return;
	for (u32 side = 0; side < 2; ++side)
	{
		const auto& sample = movement.moves[side];
		const auto seen = sample ? std::optional<std::pair<u32, u32>>(std::pair<u32, u32>{sample->entry, sample->other}) : std::nullopt;
		if (seen == movement.moves_logged[side])
			continue;
		movement.moves_logged[side] = seen;
		const auto known = [](std::optional<u32> value)
		{
			return value && *value != 0xffffffffu ? value : std::nullopt;
		};
		inputs.write_row([&]
			{
				pbd::json::object_writer row;
				row.string("type", "move")
					.integer("frame", input_frame)
					.integer("boundary", index)
					.integer("port", side + 1)
					.integer("move", known(seen ? std::optional<u32>(seen->first) : std::nullopt))
					.integer("move_c4", known(seen ? std::optional<u32>(seen->second) : std::nullopt));
				if (side != 0)
					row.boolean("rest", dummy.rest)
						.fields(dummy.facing_fields());
				return row.line();
			});
	}
}

void pbd::session_runtime::dummy_move_reader::learn_dummy_rest(u32 index, const std::optional<practice_move_sample>& sample)
{
	// Neutral port input teaches only an unhurt stance. A game-driven dummy teaches after the bounded get-up wait,
	// so a knockdown held on one move entry cannot become a resting stance.
	if (frame_advanced)
	{
		if (dummy.hit)
		{
			dummy.since_hit = 0;
			dummy.recovering = true;
		}
		else if (dummy.since_hit < movement::settle_cap_frames)
			++dummy.since_hit;
	}
	const u32 driver = dummy.driver;
	const bool game_driven = driver < pbd::practice::dummy_action::controller;
	const bool contact = contacts.watching && contacts.tracker.pending;
	const bool hurt = dummy.hit || movement.pause.active || dummy.recovering || contact;
	const bool port_watched = driver == pbd::practice::dummy_action::controller &&
	                          (route.driving == practice_route_snapshot::drive::controlled || contacts.watching);
	const auto teach = game_driven ?
	                       (dummy.since_hit >= movement::settle_cap_frames && !contact ? movement::teacher::game : movement::teacher::none) :
	                   port_watched && !hurt ? movement::teacher::port :
	                                           movement::teacher::none;
	if (frame_advanced && (game_driven || port_watched) &&
		movement.rest.observe(sample ? std::optional<u32>(sample->entry) : std::nullopt,
			game_driven || completed.words[1] == 0, teach))
		dummy.log(practice_row("dummy_rest_learned", index)
				.integer("move", sample->entry)
				.integer("entries", static_cast<u32>(movement.rest.count))
				.boolean("game", game_driven)
				.line());
	// Once the reading is in use an unreadable sample is not rest, so a thrown fighter's foreign moves never end a gate
	// early; caps still bound the wait.
	if (movement.rest.learned() && dummy.caps < settle_distrust_caps)
		dummy.rest = sample && movement.rest.resting(sample->entry, hurt);
	if (dummy.rest != false)
		dummy.recovering = false;
}

void pbd::session_runtime::practice_dummy::read_facing(bool paired)
{
	// Ignore nonfinite and out-of-range positions. A bad coordinate would make the dummy turn on a bogus yaw.
	facing.verdict = movement::facing::unknown;
	facing.error.reset();
	facing.error16.reset();
	if (paired)
	{
		const auto coordinate = [&](u32 address) -> std::optional<float>
		{
			u32 bits = 0;
			if (!read_word(address, bits))
				return std::nullopt;
			const float value = std::bit_cast<float>(bits);
			return std::isfinite(value) && std::abs(value) <= 7000000.f ? std::optional<float>(value) : std::nullopt;
		};
		const auto x = coordinate(game_address::actor(1) + actor_field::world_x), z = coordinate(game_address::actor(1) + actor_field::world_z);
		const auto p1_x = coordinate(game_address::actor(0) + actor_field::world_x), p1_z = coordinate(game_address::actor(0) + actor_field::world_z);
		u32 yaw_bits = 0;
		if (x && z && p1_x && p1_z)
		{
			if (read_word(game_address::actor(1) + actor_field::yaw, yaw_bits))
				facing.error = movement::facing_error_degrees(std::bit_cast<float>(yaw_bits), *x, *z, *p1_x, *p1_z);
			if (const auto facing16 = pbd::guest_memory::read<s16>(game_address::actor(1) + actor_field::facing))
				facing.error16 = movement::facing_error_degrees(movement::facing16_yaw(*facing16), *x, *z, *p1_x, *p1_z);
		}
		if (facing_caps < settle_distrust_caps)
			facing.verdict = movement::facing_verdict(facing.error ? facing.error : facing.error16);
	}
}

// The facing verdict and the yaw/16-bit facing errors toward P1, in degrees, as fields the dummy's rows share.
pbd::json::object_writer pbd::session_runtime::practice_dummy::facing_fields() const
{
	const bool set_aside = facing_caps >= settle_distrust_caps;
	pbd::json::object_writer fields;
	const auto degrees = [&fields](std::string_view name, std::optional<float> value)
	{
		if (value)
			fields.fixed(name, *value, 1);
		else
			fields.null(name);
	};
	fields.string("facing", set_aside ? "set_aside" : pbd::practice::movement::facing_text(facing.verdict));
	degrees("yaw_error", facing.error);
	degrees("facing16_error", facing.error16);
	return fields;
}
