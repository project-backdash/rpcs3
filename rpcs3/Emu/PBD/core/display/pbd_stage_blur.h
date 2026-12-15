#pragma once

// Stage blur: with the option on, the stage's full-screen blur pass keeps only its centre sample. It changes this PC's
// picture only; the renderer swaps the pass's weights in a host copy of its ucode.

#include "Emu/PBD/core/game/pbd_supported_game.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <span>
#include "Emu/PBD/core/game/pbd_game_addresses.h"

namespace pbd::stage_blur
{
	// The guest words read at each frame end: the stage word and the scene word.
	inline constexpr std::uint32_t stage_address = pbd::supported_game::stage_address;
	struct frame_words
	{
		std::uint32_t stage = ~0u, scene = ~0u;
	};

	// The stages whose fight was captured drawing through the pass. Any other stage keeps the original picture.
	inline constexpr std::array<std::uint32_t, 7> blurred_stages{5, 7, 9, 24, 26, 28, 34};
	constexpr bool blurred_stage(std::uint32_t stage) noexcept
	{
		return std::find(blurred_stages.begin(), blurred_stages.end(), stage) != blurred_stages.end();
	}

	// The resolve pass: its fragment and vertex ucode hashes (the program cache's hashes, which skip inline constants),
	// its fragment ucode length, and where its four weight constants sit in that ucode.
	inline constexpr std::uint64_t resolve_fragment_hash = 0xb8956583871644f8ull;
	inline constexpr std::uint64_t resolve_vertex_hash = 0xbc37ef8fd683186aull;
	inline constexpr std::uint32_t resolve_ucode_length = 608;
	inline constexpr std::array<std::uint32_t, 4> weight_offsets{32, 80, 128, 208};

	// A weight constant as the ucode stores it: four big-endian floats with their 16-bit halves swapped.
	using constant = std::array<std::uint8_t, 16>;
	constexpr constant encode(float x, float y, float z, float w) noexcept
	{
		constant out{};
		const float values[4]{x, y, z, w};
		for (std::size_t i = 0; i < 4; ++i)
		{
			const auto bits = std::bit_cast<std::uint32_t>(values[i]);
			out[i * 4 + 0] = static_cast<std::uint8_t>(bits >> 8);
			out[i * 4 + 1] = static_cast<std::uint8_t>(bits);
			out[i * 4 + 2] = static_cast<std::uint8_t>(bits >> 24);
			out[i * 4 + 3] = static_cast<std::uint8_t>(bits >> 16);
		}
		return out;
	}
	constexpr std::array<float, 4> decode(std::span<const std::uint8_t, 16> bytes) noexcept
	{
		std::array<float, 4> out{};
		for (std::size_t i = 0; i < 4; ++i)
		{
			const std::uint32_t bits = std::uint32_t{bytes[i * 4 + 2]} << 24 | std::uint32_t{bytes[i * 4 + 3]} << 16 |
			                           std::uint32_t{bytes[i * 4 + 0]} << 8 | bytes[i * 4 + 1];
			out[i] = std::bit_cast<float>(bits);
		}
		return out;
	}
	inline constexpr constant centre_only = encode(0.f, 1.f, 0.f, 0.f);

	// Whether the pass's four weight constants hold one blur kernel; the kernel's shape identifies it, not a stage.
	inline bool blur_weights(std::span<const std::uint8_t> ucode) noexcept
	{
		if (ucode.size() != resolve_ucode_length)
			return false;
		const auto first = ucode.subspan<weight_offsets[0], 16>();
		for (const auto offset : weight_offsets)
			if (!std::equal(first.begin(), first.end(), ucode.begin() + offset))
				return false;
		const auto w = decode(first);
		const bool fractions = std::all_of(w.begin(), w.end(), [](float v)
			{
				return v >= 0.f && v <= 1.f;
			});
		return fractions && w[0] == w[2] && w[0] == w[3] && std::fabs(3.f * w[0] + w[1] - 1.f) < 1.f / 256;
	}

	// Which stage the next frame's draws belong to. A stage counts only after two frame ends in a fight show it, so a
	// wrong reading keeps the original picture.
	class frame_gate
	{
		frame_words previous{};
		bool open = false;
		bool sharpened_draw_seen = false;

	public:
		void frame_end(bool enabled, frame_words words) noexcept
		{
			const bool fight = enabled && pbd::supported_game::battle_scene(words.scene) && blurred_stage(words.stage);
			open = fight && words.stage == previous.stage && pbd::supported_game::battle_scene(previous.scene);
			sharpened_draw_seen = open && sharpened_draw_seen;
			previous = enabled ? words : frame_words{};
		}
		// True for the first draw sharpened since the gate opened, so the renderer reports one substituted draw per fight
		// instead of one per frame.
		bool first_sharpened_draw() noexcept
		{
			const bool first = open && !sharpened_draw_seen;
			sharpened_draw_seen = open;
			return first;
		}
		// The listed stage whose fight the next draws belong to, or nothing.
		std::uint32_t active_stage() const noexcept
		{
			return open ? previous.stage : ~0u;
		}
		bool active() const noexcept
		{
			return open;
		}
		void reset() noexcept
		{
			*this = {};
		}
	};

	// One draw, as the renderer has it once its programs and textures are resolved.
	struct draw_facts
	{
		std::uint64_t fragment_hash = 0, vertex_hash = 0;
		std::span<const std::uint8_t> fragment_ucode;
		std::uint32_t elements = 0;
		bool triangle_strip = false;
		std::uint32_t target_width = 0, target_height = 0;
		bool depth_target = false, depth_test = false, blend = false;
		std::uint32_t texture_units = 0;    // the fragment program's referenced texture units, as a mask
		bool samples_render_target = false; // unit 0 reads a surface the renderer drew this session
	};

	// Whether a draw is the proved resolve pass: every fact must match, so an unknown program, target, state or kernel
	// keeps the original draw.
	inline bool matches(const draw_facts& draw) noexcept
	{
		return draw.fragment_hash == resolve_fragment_hash && draw.vertex_hash == resolve_vertex_hash && draw.elements == 4 &&
		       draw.triangle_strip && draw.target_width == 1920 && draw.target_height == 1080 && !draw.depth_target &&
		       !draw.depth_test && !draw.blend && draw.texture_units == 1 && draw.samples_render_target &&
		       blur_weights(draw.fragment_ucode);
	}

	// The pass's ucode with each weight constant set to the centre sample alone.
	using resolve_ucode = std::array<std::uint8_t, resolve_ucode_length>;
	inline resolve_ucode sharpened(std::span<const std::uint8_t> ucode) noexcept
	{
		resolve_ucode out{};
		std::copy_n(ucode.begin(), std::min<std::size_t>(ucode.size(), out.size()), out.begin());
		for (const auto offset : weight_offsets)
			std::copy(centre_only.begin(), centre_only.end(), out.begin() + offset);
		return out;
	}
} // namespace pbd::stage_blur
