#pragma once

#include "Emu/PBD/core/game/pbd_code_digest.h"
#include "Emu/PBD/core/replay/pbd_replay_carry_types.h"
#include <algorithm>
#include <bit>
#include <cmath>

namespace pbd::replay_carry
{
	constexpr bool valid_projection_distance(std::uint32_t bits) noexcept
	{
		return bits > 0 && bits < 0x7f800000;
	}

	template <typename Read, typename Tangent>
	std::optional<stage_projection> match_start_projection(const game_values& carry, Read read, Tangent tangent)
	{
		if (carry.projection || !carry.camera || !carry.history || !carry.history->completed_games)
			return carry.projection;

		// The two camera records are 0x1f0 bytes apart. Their matrices keep a distance the game computes from the same
		// viewport and guest tangent as the projection distance, with the angle's multiplications reversed.
		const auto word = [&](std::size_t offset)
		{
			const auto& bytes = carry.camera->bytes;
			return std::uint32_t{bytes[offset]} << 24 | std::uint32_t{bytes[offset + 1]} << 16 |
			       std::uint32_t{bytes[offset + 2]} << 8 | std::uint32_t{bytes[offset + 3]};
		};
		const auto matrix_distance = word(0xd0);
		const auto view_fov = word(0x1b4), distance_fov = word(0x3a4), aspect = word(0x274);
		if (!valid_projection_distance(matrix_distance) || matrix_distance != word(0x2c0) ||
			!valid_projection_distance(view_fov) || !valid_projection_distance(distance_fov) ||
			!valid_projection_distance(aspect))
			return {};

		namespace mem = replay_memory;
		std::uint32_t radians{}, mode_threshold{}, wide_multiplier{}, scales[2]{}, minimum{}, width_factor{};
		if (!read(mem::toc - 0x6cb0, radians) || !read(mem::toc - 0x6ce4, mode_threshold) ||
			!read(mem::toc - 0x6c34, wide_multiplier) || !read(mem::toc - 0x6c38, scales[0]) ||
			!read(mem::toc - 0x6c3c, scales[1]) || !read(mem::toc - 0x6efc, minimum) ||
			!read(mem::toc - 0x6cb4, width_factor) || !valid_projection_distance(width_factor) ||
			!valid_projection_distance(radians) || !valid_projection_distance(mode_threshold) ||
			!valid_projection_distance(wide_multiplier) || !valid_projection_distance(minimum))
			return {};
		const bool wide = aspect > mode_threshold;
		const auto rad = std::bit_cast<float>(radians);
		const auto factor = std::bit_cast<float>(width_factor);
		const auto cached = std::bit_cast<float>(matrix_distance);
		std::optional<stage_projection> recovered;
		// The saved quotient determines the prior integral viewport width for each possible scale.
		// Use the stock tangent and forward division to verify the width before computing the other angle.
		for (const auto bits : scales)
		{
			if (!valid_projection_distance(bits))
				return {};
			const float base = std::bit_cast<float>(bits);
			const float scale = wide ? base * std::bit_cast<float>(wide_multiplier) : base;
			const float view_scaled = std::bit_cast<float>(view_fov) * scale;
			const float distance_rad = std::bit_cast<float>(distance_fov) * rad;
			const float view_angle = view_scaled * rad, distance_angle = distance_rad * scale;
			const auto view_tan = tangent(view_angle);
			if (!view_tan)
				return {};
			const double width = std::round(double{cached} * *view_tan / factor);
			if (width < 1 || width > 0xffff)
				continue;
			const float numerator = static_cast<float>(width) * factor;
			if (numerator / *view_tan != cached)
				continue;
			const auto distance_tan = view_angle == distance_angle ? view_tan : tangent(distance_angle);
			if (!distance_tan)
				return {};
			const auto distance = std::bit_cast<std::uint32_t>(numerator / *distance_tan);
			if (!valid_projection_distance(distance))
				return {};
			const stage_projection candidate{std::max(distance, minimum)};
			if (recovered && *recovered != candidate)
				return {};
			recovered = candidate;
		}
		return recovered;
	}

	// The supported executable reads this scalar from a fixed slot of its constant table, uses it for both frusta, then
	// replaces it. `code` names the words at those uses.
	template <typename Read>
	bool projection_context(Read& read, const code_digest::site<4>& code)
	{
		namespace mem = replay_memory;
		std::uint32_t value = 0;
		if (!read(mem::projection_distance_toc_slot, value) || value != mem::projection_distance)
			return false;
		return code_digest::matches(code, read);
	}
	template <typename Read>
	bool capture_projection(Read read, stage_projection& out, const code_digest::site<4>& code = replay_memory::projection_code)
	{
		std::uint32_t value = 0;
		if (!projection_context(read, code) || !read(replay_memory::projection_distance, value) || !valid_projection_distance(value))
			return false;
		out.distance_bits = value;
		return true;
	}
	// An absent value does no IO. Only the prior distance is written, before stock builds the first frustum;
	// stock still replaces it normally, with no guest call, float arithmetic, random draw or clock change here.
	template <typename Read, typename Write>
	bool restore_projection(const std::optional<stage_projection>& saved, Read read, Write write,
		const code_digest::site<4>& code = replay_memory::projection_code)
	{
		if (!saved)
			return true;
		std::uint32_t held = 0;
		return valid_projection_distance(saved->distance_bits) && projection_context(read, code) &&
		       read(replay_memory::projection_distance, held) &&
		       write(replay_memory::projection_distance, saved->distance_bits) &&
		       read(replay_memory::projection_distance, held) && held == saved->distance_bits;
	}
} // namespace pbd::replay_carry
