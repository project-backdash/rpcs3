#include "stdafx.h"
#include "pbd_practice_reset_internal.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/practice/pbd_practice_floor.h"
#include "Emu/PBD/emulator/practice/pbd_practice_position.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>

namespace pbd::game_lifecycle::detail
{
	static bool collision_span_valid(u32 address, u64 bytes)
	{
		return address && !(address & 3) && bytes && bytes <= 2 * 1024 * 1024 &&
		       static_cast<u64>(address) + bytes <= 0x100000000ull;
	}

	// Finds the imported collection. Returns why it cannot be read, or nullptr.
	static const char* find_collision(collision_view& out)
	{
		using pbd::guest_memory::word;
		static constexpr code_digest::site<4> collection_code{
			{0x6db80, 0x77b34, 0x78d04, 0x78d08}, code_digest::parse("5b8666c331a3a81b26a9c1b7e7dd7bb05b6000ccd454ffbeddc221db7cf67bf4")};
		if (word(game_address::collision_source_toc_slot) != game_address::collision_source ||
			word(game_address::collision_shapes_toc_slot) != game_address::collision_shapes ||
			word(game_address::collision_pairs_toc_slot) != game_address::collision_pairs ||
			!pbd::guest_code::matches(collection_code))
			return "collection_code_mismatch";
		out.source = word(game_address::collision_source);
		out.query = word(game_address::collision_query);
		// The import sets the imported flag at +10, just after the format string's terminator. Read the same byte as the
		// importer and the paused collection observer before treating its pointers as relocated.
		if (!collision_span_valid(out.source, 0x40) || !collision_span_valid(out.query, 0x60) ||
			pbd::guest_memory::byte(out.source + 0x10) != 1 || word(out.source + 0x30) != out.query)
			return "collection_not_imported";
		out.count = word(out.source + 0x34);
		out.objects = word(out.source + 0x38);
		if (!out.count || out.count > 2048 || !collision_span_valid(out.objects, out.count * 0x60ull) || word(out.query + 0x40) != 5)
			return "collection_shape";
		const u32 grid = word(out.query + 0x44);
		if (!collision_span_valid(grid, 12))
			return "collection_grid";
		const u32 width = word(grid), height = word(grid + 4);
		const float cell = std::bit_cast<float>(word(grid + 8));
		if (!width || width > 256 || !height || height > 256 || !std::isfinite(cell) || cell <= 0)
			return "collection_grid";
		return nullptr;
	}

	static bool collision_unchanged(const collision_view& read)
	{
		using pbd::guest_memory::word;
		return word(game_address::collision_source) == read.source && word(game_address::collision_query) == read.query &&
		       word(read.source + 0x30) == read.query && word(read.source + 0x34) == read.count &&
		       word(read.source + 0x38) == read.objects;
	}

	static const char* read_collision_polygons(collision_view& out, std::vector<pbd::practice::walls::polygon>& polygons)
	{
		using pbd::guest_memory::word;
		using namespace pbd::practice::walls;
		for (u32 index = 0; index < out.count; ++index)
		{
			std::array<be_t<u32>, 24> object{};
			const u32 address = out.objects + index * 0x60;
			if (!vm::try_access(address, object.data(), sizeof(object), false))
				return "object_unreadable";
			const u32 kind = object[16], payload = object[17];
			out.digest.add_word(address);
			out.digest.add_word(kind);
			out.digest.add_word(payload);
			out.digest.add_word(active_polygon(object[23]) ? 1u : 0u);
			if (kind != 3 && kind != 5 && kind != 6 && kind != 9)
				return "object_kind";
			if (kind != 3 && kind != 9)
				continue;
			const u32 count_offset = kind == 3 ? 0x10 : 0;
			const u32 record_offset = kind == 3 ? 0x20 : 0x10;
			if (!collision_span_valid(payload, record_offset))
				return "polygon_payload";
			const u32 count = word(payload + count_offset);
			if (count > 4096 || polygons.size() + count > 8192)
				return "polygon_budget";
			if (count && !collision_span_valid(payload, record_offset + count * 0x50ull))
				return "polygon_payload";
			out.digest.add_word(count);
			for (u32 record = 0; record < count; ++record)
			{
				std::array<be_t<u32>, 20> words{};
				if (!vm::try_access(payload + record_offset + record * 0x50, words.data(), sizeof(words), false))
					return "polygon_unreadable";
				polygon polygon;
				for (u32 at = 0; at < words.size(); ++at)
				{
					const u32 bits = words[at];
					out.digest.add_word(bits);
					if (at < 16)
						polygon.vertices[at / 4][at % 4] = std::bit_cast<float>(bits);
					else
						polygon.normal[at - 16] = std::bit_cast<float>(bits);
				}
				polygon.active = active_polygon(object[23]);
				polygons.push_back(polygon);
			}
		}
		return nullptr;
	}

	std::optional<collision_view> read_collision(const scope& lifetime, wall_report* report, bool check_floor)
	{
		using namespace pbd::practice::walls;
		const auto refuse = [&](const char* reason) -> std::optional<collision_view>
		{
			if (report)
				report->reason = reason;
			return std::nullopt;
		};
		if (!same_scope(lifetime))
			return refuse("stale_scope");
		collision_view out;
		if (const auto* error = find_collision(out))
			return refuse(error);
		// Read the persistent imported collection, never the last actor's transient nearby-query results. Its complete
		// records also become the placement lifetime signature, so changed flags or relocated payloads invalidate a reset.
		std::vector<polygon> polygons;
		if (const auto* error = read_collision_polygons(out, polygons))
			return refuse(error);
		if (!same_scope(lifetime) || !collision_unchanged(out))
			return refuse("collection_changed");
		// The strict closed-convex reading is used where it fits; otherwise the general reading, which tolerates gaps, slight
		// concavity and stray polygons.
		auto surveyed = survey(polygons);
		if (check_floor && surveyed.path == wall_path::none)
		{
			const auto floor = pbd::practice::floor_boundary(polygons);
			if (floor)
			{
				out.geometry = *floor;
				out.floor_only = true;
			}
		}
		if (report)
		{
			report->read = true;
			report->reason = surveyed.refusal;
			report->path = path_name(surveyed.path);
			report->objects = out.count;
			report->digest = out.digest.value();
			report->counts = surveyed.counts;
			report->raw = std::move(polygons);
		}
		if (surveyed.path == wall_path::none && !out.floor_only)
			return {};
		if (!out.floor_only)
			out.geometry = std::move(surveyed.arena);
		return out;
	}
	bool same_collision(const collision_view& a, const collision_view& b) noexcept
	{
		return a.source == b.source && a.query == b.query && a.objects == b.objects && a.count == b.count && a.digest.value() == b.digest.value();
	}
	pbd::practice::walls::position wall_position(placement target) noexcept
	{
		return static_cast<pbd::practice::walls::position>(static_cast<u32>(target) - static_cast<u32>(placement::left_wall));
	}
	// One of the spheres a fighter collides with walls by, relative to the fighter's own position.
	struct body_sample
	{
		pbd::practice::walls::point offset;
		float radius = 0;
	};
	using body_samples = std::array<body_sample, 6>;
	static std::optional<body_samples> collision_body(u32 actor)
	{
		using pbd::guest_memory::word;
		// The supported layout points to adjacent radius and bone-index arrays. Take one snapshot:
		// the values used below must be the very bytes whose identity we have verified.
		constexpr std::size_t count = std::tuple_size_v<body_samples>;
		std::array<be_t<u32>, 2 * count> table{};
		const u32 radii = word(game_address::collision_radii_toc_slot), bones = word(game_address::collision_bones_toc_slot);
		if (radii != game_address::collision_radii || bones != radii + count * sizeof(u32) ||
			!vm::try_access(radii, table.data(), sizeof(table), false))
			return {};
		static constexpr auto expected = code_digest::parse("3143ac70def0609a5d57734ea4bd1f92b8c673c26cb0d92480fbdfed6b3922a0");
		if (!code_digest::matches({reinterpret_cast<const std::uint8_t*>(table.data()), sizeof(table)}, expected))
			return {};
		actor_placement centre;
		if (!read_position(actor, centre))
			return {};
		const u32 owner = word(actor + actor_field::model);
		if (!owner || (owner & 3) || owner > 0xfffffff0u)
			return {};
		const u32 matrices = word(owner + 0x10);
		if (!matrices || (matrices & 15))
			return {};
		body_samples out;
		for (std::size_t at = 0; at < count; ++at)
		{
			const u32 bone = table[count + at];
			const u64 matrix = static_cast<u64>(matrices) + static_cast<u64>(bone) * 0x90;
			if (matrix + 0x90 > 0x100000000ull)
				return {};
			std::array<be_t<u32>, 4> position{};
			if (!vm::try_access(static_cast<u32>(matrix + 0x70), position.data(), sizeof(position), false))
				return {};
			for (u32 bits : position)
				if (!coordinate_valid(bits))
					return {};
			if (std::abs(std::bit_cast<float>(u32{position[3]}) - 1.f) > .001f)
				return {};
			out[at] = {{std::bit_cast<float>(u32{position[0]}) - std::bit_cast<float>(static_cast<u32>(centre.x)),
						   std::bit_cast<float>(u32{position[2]}) - std::bit_cast<float>(static_cast<u32>(centre.z))},
				std::bit_cast<float>(u32{table[at]})};
			if (std::hypot(out[at].offset.x, out[at].offset.z) > 5000.f)
				return {};
		}
		if (word(actor + actor_field::model) != owner || word(owner + 0x10) != matrices)
			return {};
		return out;
	}
	// The fighter's spheres turned to the way it will face, with offsets from its new spot.
	static std::optional<body_samples> turned_body(u32 actor, const actor_placement& facing)
	{
		auto body = collision_body(actor);
		actor_placement initial;
		if (!body || !read_position(actor, initial))
			return {};
		const float delta = std::bit_cast<float>(facing.yaw_bits) - std::bit_cast<float>(initial.yaw_bits);
		const float cosine = std::cos(delta), sine = std::sin(delta);
		for (auto& sample : *body)
		{
			const auto offset = sample.offset;
			sample.offset = {cosine * offset.x + sine * offset.z, -sine * offset.x + cosine * offset.z};
		}
		return body;
	}
	// Each fighter as it will stand: its spot and facing in the pair, after Restart Settings' variant.
	static std::array<actor_placement, 2> standing(const pbd::practice::walls::pair_placement& pair, placement_variant variant)
	{
		const pbd::practice::walls::point back{-pair.forward.x, -pair.forward.z};
		return pbd::practice::arranged({pbd::practice::facing_placement(pair.actors[0], pair.forward),
										   pbd::practice::facing_placement(pair.actors[1], back)},
			variant);
	}
	// The pair the menu offered this wall for.
	static std::optional<pbd::practice::walls::pair_placement> menu_pair(const collision_view& arena, placement target)
	{
		return pbd::practice::walls::place(arena.geometry, wall_position(target), wall_menu_clearance, wall_pair_separation);
	}
	std::optional<placement_token> wall_destination(const collision_view& arena, const practice_reset& command)
	{
		using namespace pbd::practice::walls;
		const auto target = wall_position(command.target);
		// Runs inside the native reset, where a refusal ends Practice. The facings come from the pair the menu offered,
		// because a pair that fits at the menu's clearance may not fit nearer the wall. The variant only trades the two
		// spots or turns the dummy along the pair's line, so every pair tried below has these facings.
		const auto offered = menu_pair(arena, command.target);
		if (!offered)
			return {};
		placement_token out;
		out.lifetime = command.lifetime;
		out.actors = actors();
		const auto facings = standing(*offered, command.variant);
		std::array<body_samples, 2> bodies;
		// How far each body reaches from its own centre toward the wall.
		std::array<float, 2> reach{};
		const auto hit = intersect(arena.geometry, wall_ray(target));
		if (!hit)
			return {};
		for (u32 side = 0; side < 2; ++side)
		{
			const auto body = turned_body(out.actors[side], facings[side]);
			if (!body)
				return {};
			bodies[side] = *body;
			for (const auto& sample : bodies[side])
				reach[side] = std::max(reach[side], sample.radius - dot(hit->inward, sample.offset));
		}
		const float clearance = anchor_clearance(target, command.variant.switched, wall_pair_separation, reach);
		// Fresh pose spheres must fit the walls and stay reachable from the origin; on a neighbouring wall retry in
		// 25-unit insets up to 300, then the menu's 750-unit clearance.
		constexpr u32 retries = 13;
		for (u32 retry = 0; retry <= retries; ++retry)
		{
			const float wanted = retry == retries ? wall_menu_clearance : clearance + 50.f + static_cast<float>(retry) * 25.f;
			// Each centre needs its own reach at a neighbouring panel. Keep the shared normal
			// inset and verify every oriented sphere below, including at the adjoining wall.
			auto spots = reach;
			if (command.variant.switched)
				std::swap(spots[0], spots[1]);
			for (auto& spot : spots)
				spot = retry == retries ? wanted : spot + (wanted - clearance);
			const auto placed = place(arena.geometry, target, wanted, wall_pair_separation, spots);
			if (!placed)
				continue;
			const auto pair = standing(*placed, command.variant);
			const auto fits = [&](u32 side)
			{
				const point at{std::bit_cast<float>(static_cast<u32>(pair[side].x)),
					std::bit_cast<float>(static_cast<u32>(pair[side].z))};
				return std::all_of(bodies[side].begin(), bodies[side].end(), [&](const body_sample& sample)
					{
						return contains(arena.geometry, {at.x + sample.offset.x, at.z + sample.offset.z}, sample.radius + 25.f);
					});
			};
			if (!fits(0) || !fits(1))
				continue;
			out.positions = pair;
			return out;
		}
		return {};
	}
	// The rough pair a wall restart writes before the pose pass: the menu's own placement, on the same line and facing
	// as the exact pair.
	std::optional<placement_token> rough_wall_pair(const collision_view& arena, const practice_reset& command)
	{
		const auto rough = menu_pair(arena, command.target);
		if (!rough)
			return {};
		placement_token out;
		out.lifetime = command.lifetime;
		out.actors = actors();
		out.positions = standing(*rough, command.variant);
		return out;
	}
	bool wall_choice_available(placement target, const scope& lifetime)
	{
		using pbd::guest_memory::word;
		struct menu_cache
		{
			scope lifetime;
			std::chrono::steady_clock::time_point expires{};
			std::array<u32, 4> identity{};
			std::optional<collision_view> collision;
		};
		thread_local menu_cache cache;
		const u32 source = word(game_address::collision_source);
		if (!source || source > 0xffffffc0u)
			return false;
		const std::array identity{source, word(game_address::collision_query), word(source + 0x34), word(source + 0x38)};
		const auto now = std::chrono::steady_clock::now();
		// Menu labels can share a short read-only cache. Execute and the placement phase always read the full collection
		// independently, so a relocated or modified wall cannot be used just because the previous label was available.
		if (cache.lifetime != lifetime || cache.identity != identity || now >= cache.expires)
		{
			cache.lifetime = lifetime;
			cache.identity = identity;
			cache.expires = now + std::chrono::seconds(1);
			cache.collision = read_collision(lifetime, nullptr, true);
		}
		if (!cache.collision)
			return false;
		if (target == placement::random)
		{
			practice_reset command;
			command.lifetime = lifetime;
			return centre_basis_matches() &&
			       pbd::practice::random_destination(cache.collision->geometry, command, actors()).has_value();
		}
		if (cache.collision->floor_only)
			return false;
		return menu_pair(*cache.collision, target).has_value();
	}
} // namespace pbd::game_lifecycle::detail
