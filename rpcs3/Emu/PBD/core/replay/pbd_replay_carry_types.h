#pragma once

#include "Emu/PBD/core/replay/pbd_replay_bank_offset.h"
#include "Emu/PBD/core/replay/pbd_replay_resource_reference.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace pbd::replay_carry
{
	struct vs_match_history
	{
		std::uint32_t completed_games = 0;
		std::array<std::uint16_t, 2> wins{};

		// A recording does not name the drawn games: they are the completed games neither side won.
		std::uint16_t drawn_games() const noexcept
		{
			const std::uint32_t won = std::uint32_t{wins[0]} + wins[1];
			return completed_games > won ? static_cast<std::uint16_t>(std::min<std::uint32_t>(completed_games - won, 0xffff)) : 0;
		}
	};
	// pbd_supported_game.h previous_game_flow, in that order.
	struct previous_game_flow
	{
		std::array<std::uint32_t, 5> words{};

		// The game indexes with some of these words, so a start holds no other values and a recording leaves them out.
		constexpr bool in_range() const noexcept
		{
			for (std::size_t i = 0; i < words.size(); ++i)
				if (words[i] > replay_memory::previous_game_flow_limits[i])
					return false;
			return true;
		}
	};
	struct actor_planar_terms
	{
		std::array<std::array<std::uint32_t, 2>, 2> bits{};
	};
	struct actor_transform_sum
	{
		std::array<std::uint32_t, 2> bits{};
	};
	struct actor_descriptor_code
	{
		std::array<std::uint16_t, 2> codes{};
	};
	struct actor_descriptor_deltas
	{
		std::array<std::array<std::uint16_t, 2>, 2> bits{};
	};
	// records80 and samples16 name a member of the opponent's COM bank; bank_offset is a byte offset from the base it
	// names (see pbd_replay_bank_offset.h) and leaves index 0.
	struct reaction_cursor_ref
	{
		replay_resource::section_kind kind = replay_resource::section_kind::none;
		std::uint32_t index = 0, byte_offset = 0;
		std::uint16_t bank_style = 0;
		replay_bank_offset::base_kind base = replay_bank_offset::base_kind::opposing;
	};
	struct actor_reaction_cursor
	{
		std::array<reaction_cursor_ref, 2> ports{};
	};
	struct actor_motion_step
	{
		std::array<std::array<std::uint32_t, 2>, 2> bits{};
	};
	struct actor_last_reaction_code
	{
		std::array<std::uint16_t, 2> codes{};
	};
	struct actor_reaction_conditions
	{
		std::array<std::uint8_t, 2> command_11e{};
		std::array<std::uint8_t, 2> command_22{};
	};
	struct bone_segment
	{
		std::array<std::uint32_t, 3> start_bits{}, end_bits{};
		bool operator==(const bone_segment&) const = default;
	};
	struct actor_bone_segments
	{
		std::array<std::array<bone_segment, 4>, 2> ports{};
	};
	enum class result_kind : std::uint32_t
	{
		none,
		command_group, // the member `index` of the loaded COM bank's groups
		record_entry,  // the member `index` of its records
		data_prefix,   // `index` is a byte offset in the relocated payload before the records
		bank_offset    // `index` is a byte offset from the base it names (see pbd_replay_bank_offset.h)
	};
	// The name a recording gives it.
	constexpr std::string_view name(result_kind kind) noexcept
	{
		switch (kind)
		{
		case result_kind::none: return "none";
		case result_kind::command_group: return "commandGroup";
		case result_kind::record_entry: return "recordEntry";
		case result_kind::data_prefix: return "dataPrefix";
		case result_kind::bank_offset: return "bankOffset";
		}
		return "";
	}
	struct reaction_result_ref
	{
		result_kind kind = result_kind::none;
		std::uint32_t index = 0;
		std::uint16_t bank_style = 0;
		replay_bank_offset::base_kind base = replay_bank_offset::base_kind::opposing;
	};
	struct actor_reaction_result
	{
		std::array<reaction_result_ref, 2> ports{};
	};
	struct hit_contact
	{
		std::array<std::uint32_t, 3> end_bits{}, delta_bits{};
		std::uint16_t sphere_index = 0;
		bool operator==(const hit_contact&) const = default;
	};
	struct actor_hit_contacts
	{
		std::array<std::array<hit_contact, 2>, 2> ports{};
	};
	struct segment_delta
	{
		std::array<std::uint32_t, 3> own_bits{}, copied_bits{};
		bool operator==(const segment_delta&) const = default;
	};
	struct actor_segment_deltas
	{
		std::array<segment_delta, 2> ports{};
	};
	struct actor_scalar_bits
	{
		std::array<std::uint32_t, 2> bits{};
	};
	struct actor_retained_scalars
	{
		std::array<std::uint32_t, 2> prior_life{}, reaction_scalar{}, previous_blend_weight{};
	};
	struct descriptor_flag
	{
		std::uint32_t descriptor = 0;
		std::uint8_t before = 0, value = 0;
	};
	// Both fighters' actor records, which a game after the first starts on and a fresh boot holds as zeros.
	struct actor_records
	{
		std::array<std::uint8_t, replay_memory::actor_records_bytes> bytes{};
		bool operator==(const actor_records&) const = default;
	};
	// The camera state and two stage words a finished game leaves (pbd_supported_game.h camera_block), which the next game
	// starts from. The block is written back as it was read. Besides floats, matrices, a mode and counters it holds the
	// last game's three camera actions, with addresses and an index in each. The match initializer clears those before
	// the game reads them, so there is nothing to resolve or bound in the block.
	struct stage_camera
	{
		std::array<std::uint8_t, replay_memory::camera_block_bytes> bytes{};
		std::uint32_t ko_variant = 0, fade_word = 0;

		constexpr bool in_range() const noexcept
		{
			return ko_variant < replay_memory::ko_camera_variant_count;
		}
		bool operator==(const stage_camera&) const = default;
	};
	// Exact prior projection-distance bits; stock consumes this history before computing the current distance.
	struct stage_projection
	{
		std::uint32_t distance_bits = 0;
		bool operator==(const stage_projection&) const = default;
	};
	// The effect controller state a finished game leaves (pbd_supported_game.h effect_controller), which the next game
	// starts from. Also written back as it was read: three cooldowns, the frame phase, which the game takes modulo ten, and
	// movement sums and angles as floats.
	struct effect_controller
	{
		std::array<std::uint8_t, replay_memory::effect_controller_bytes> bytes{};
		bool operator==(const effect_controller&) const = default;
	};
	struct background_character
	{
		std::uint32_t kind = 0;
		std::array<std::uint32_t, replay_memory::background_words.size()> words{};
		std::uint32_t quiet = 0;
		bool operator==(const background_character&) const = default;
	};
	// Table order and kind identify each character; guest pointers never travel in the record.
	struct background_characters
	{
		std::vector<background_character> characters;
		bool operator==(const background_characters&) const = default;
	};
	// Decoding leaves fields absent when older files omit them.
	struct game_values
	{
		std::optional<vs_match_history> history;
		std::optional<previous_game_flow> flow;
		std::optional<actor_planar_terms> planar;
		std::optional<std::uint8_t> descriptor_derived_flag;
		std::optional<actor_transform_sum> transform_sum;
		std::optional<actor_descriptor_code> descriptor_code;
		std::optional<actor_descriptor_deltas> descriptor_deltas;
		std::optional<actor_reaction_cursor> reaction_cursor;
		std::optional<actor_motion_step> motion_step;
		std::optional<actor_last_reaction_code> last_reaction_code;
		std::optional<actor_reaction_conditions> reaction_conditions;
		std::optional<actor_bone_segments> bone_segments;
		std::optional<actor_reaction_result> reaction_result;
		std::optional<actor_hit_contacts> hit_contacts;
		std::optional<actor_segment_deltas> segment_deltas;
		std::optional<actor_scalar_bits> prior_life, reaction_scalar, previous_blend_weight;
		std::optional<actor_records> records;
		std::optional<stage_camera> camera{};
		std::optional<effect_controller> effects{};
		std::optional<background_characters> background{};
		std::optional<stage_projection> projection{};
	};
} // namespace pbd::replay_carry
