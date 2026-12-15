#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

// Sample both fighters after controls; advancing dummy frames teach the resting stance, and move changes enter the capture.
void pbd::session_runtime::practice_steps::practice_read_moves(u32 index)
{
	namespace movement = pbd::practice::movement;
	practice.dummy.rest.reset();
	u32 p1_link = 0, p2_link = 0;
	const bool paired = engine.session.in_match && read_word(game_address::actor(0) + pbd::replay_memory::actor_opponent, p1_link) && p1_link == game_address::actor(1) &&
	                    read_word(game_address::actor(1) + pbd::replay_memory::actor_opponent, p2_link) && p2_link == game_address::actor(0);
	for (u32 side = 0; side < 2; ++side)
	{
		auto& sample = practice.movement.moves[side];
		sample.reset();
		if (!paired)
			continue;
		const u32 actor = side ? game_address::actor(1) : game_address::actor(0);
		u32 moveset = 0, table = 0, count = 0, entry = 0, other = 0;
		if (!read_word(actor + 0x50, moveset) || !moveset || !read_word(moveset + 0x1e0, table) || !read_word(moveset + 0x1e4, count) ||
			!read_word(actor + 0xc0, entry) || !read_word(actor + 0xc4, other))
			continue;
		const auto current = movement::move_index(table, count, entry);
		if (!current)
			continue;
		// A moveset allocation is reused across characters, so its table and count are part of the identity.
		sample = practice_move_sample{*current, movement::move_index(table, count, other).value_or(0xffffffffu),
			((u64{moveset} << 32) | table) ^ (u64{count} << 16)};
	}
	const auto& dummy = practice.movement.moves[1];
	if (dummy && dummy->identity != practice.movement.rest.identity)
	{
		practice.movement.rest.reset(dummy->identity);
		practice.dummy.caps = 0;
		practice.dummy.facing.caps = 0;
		practice.dummy.facing.proven = false;
	}
	read_dummy_facing(paired);
	learn_dummy_rest(index, dummy);
	if (!practice.inputs.active())
		return;
	for (u32 side = 0; side < 2; ++side)
	{
		const auto& sample = practice.movement.moves[side];
		const auto seen = sample ? std::optional<std::pair<u32, u32>>(std::pair<u32, u32>{sample->entry, sample->other}) : std::nullopt;
		if (seen == practice.movement.moves_logged[side])
			continue;
		practice.movement.moves_logged[side] = seen;
		const auto number = [](std::optional<u32> value)
		{
			return value && *value != 0xffffffffu ? std::to_string(*value) : std::string("null");
		};
		const std::string rest = side == 0 ? std::string() : fmt::format(",\"rest\":%s%s", practice.dummy.rest ? json_bool(*practice.dummy.rest) : "null", practice_facing_json());
		practice.inputs.append(fmt::format("{\"type\":\"move\",\"frame\":%u,\"boundary\":%u,\"port\":%u,\"move\":%s,\"move_c4\":%s%s}\n",
			practice.input_frame, index, side + 1, number(seen ? std::optional<u32>(seen->first) : std::nullopt),
			number(seen ? std::optional<u32>(seen->second) : std::nullopt), rest));
	}
}

void pbd::session_runtime::practice_steps::read_dummy_facing(bool paired)
{
	namespace movement = pbd::practice::movement;
	// The dummy's facing toward P1 from its yaw and both world positions; an insane float leaves it unknown.
	constexpr u32 yaw = 0x74, facing_16 = 0x7a, world_x = 0x760, world_z = 0x768;
	practice.dummy.facing.verdict = movement::facing::unknown;
	practice.dummy.facing.error.reset();
	practice.dummy.facing.error16.reset();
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
		const auto x = coordinate(game_address::actor(1) + world_x), z = coordinate(game_address::actor(1) + world_z);
		const auto p1_x = coordinate(game_address::actor(0) + world_x), p1_z = coordinate(game_address::actor(0) + world_z);
		u32 yaw_bits = 0;
		be_t<s16> facing16{};
		if (x && z && p1_x && p1_z)
		{
			if (read_word(game_address::actor(1) + yaw, yaw_bits))
				practice.dummy.facing.error = movement::facing_error_degrees(std::bit_cast<float>(yaw_bits), *x, *z, *p1_x, *p1_z);
			if (vm::try_access(game_address::actor(1) + facing_16, &facing16, sizeof(facing16), false))
				practice.dummy.facing.error16 = movement::facing_error_degrees(movement::facing16_yaw(static_cast<s16>(facing16)), *x, *z, *p1_x, *p1_z);
		}
		if (practice.dummy.facing.caps < rollback_engine::settle_distrust_caps)
			practice.dummy.facing.verdict = movement::facing_verdict(practice.dummy.facing.error ?
																		 practice.dummy.facing.error :
																		 practice.dummy.facing.error16);
	}
}

void pbd::session_runtime::practice_steps::learn_dummy_rest(u32 index, const std::optional<practice_move_sample>& dummy)
{
	namespace movement = pbd::practice::movement;
	// Neutral port input teaches only an unhurt stance. A game-driven dummy teaches after the bounded get-up wait,
	// so a knockdown held on one move entry cannot become a resting stance.
	if (practice.frame_advanced)
	{
		if (practice.dummy.hit)
		{
			practice.dummy.since_hit = 0;
			practice.dummy.recovering = true;
		}
		else if (practice.dummy.since_hit < movement::settle_cap_frames)
			++practice.dummy.since_hit;
	}
	const u32 driver = practice.dummy.driver;
	const bool game_driven = driver < movement::dummy_action_controller;
	const bool contact = practice.contact.watching && practice.contact.tracker.pending;
	const bool hurt = practice.dummy.hit || practice.movement.pause.active || practice.dummy.recovering || contact;
	const bool port_watched = driver == movement::dummy_action_controller &&
	                          ((practice.native.route.controlled && !practice.native.route.getup) || practice.contact.watching);
	const auto teach = game_driven ?
	                       (practice.dummy.since_hit >= movement::settle_cap_frames && !contact ? movement::teacher::game : movement::teacher::none) :
	                   port_watched && !hurt ? movement::teacher::port :
	                                           movement::teacher::none;
	if (practice.frame_advanced && (game_driven || port_watched) &&
		practice.movement.rest.observe(dummy ? std::optional<u32>(dummy->entry) : std::nullopt,
			game_driven || practice.history_words[1] == 0, teach))
		practice_dummy_log(fmt::format("{\"type\":\"dummy_rest_learned\",\"boundary\":%u,\"move\":%u,\"entries\":%u,\"game\":%s}\n",
			index, dummy->entry, static_cast<u32>(practice.movement.rest.count), json_bool(game_driven)));
	// Once the reading is in use an unreadable sample is not rest, so a thrown fighter's foreign moves never end a gate
	// early; caps still bound the wait.
	if (practice.movement.rest.learned() && practice.dummy.caps < rollback_engine::settle_distrust_caps)
		practice.dummy.rest = dummy && practice.movement.rest.resting(dummy->entry, hurt);
	if (practice.dummy.rest != false)
		practice.dummy.recovering = false;
}

// The facing verdict and the yaw/16-bit facing errors toward P1, in degrees.
std::string pbd::session_runtime::practice_steps::practice_facing_json()
{
	const auto degrees = [](std::optional<float> value)
	{
		return value ? fmt::format("%.1f", static_cast<double>(*value)) : std::string("null");
	};
	const bool set_aside = practice.dummy.facing.caps >= rollback_engine::settle_distrust_caps;
	return fmt::format(",\"facing\":\"%s\",\"yaw_error\":%s,\"facing16_error\":%s",
		set_aside ? "set_aside" : pbd::practice::movement::facing_text(practice.dummy.facing.verdict),
		degrees(practice.dummy.facing.error), degrees(practice.dummy.facing.error16));
}
