#pragma once

#include "Emu/PBD/core/game/pbd_code_digest.h"

#include <array>
#include <cstdint>
#include <span>
#include <string_view>

// A profile is selected from the loaded ELF, never from the title alone. A revision opts into the DR native
// driver only if its specialized code sites, actor layout and replay tables are compatible as well.
namespace pbd::executables
{
	struct addresses
	{
		std::uint32_t main_ppu_id, toc, gpu_load_probe;
		std::uint32_t boundary_pc, boundary_lr, input_load, input_return, tick_complete;
		std::uint32_t battle_update, battle_update_return, frame_start_clock, reader_semaphore_wait, decoder_semaphore_wait;
		std::uint32_t game_mode_address, save_image, player_records, player_record_stride, scene_address, subscene_address;
		std::uint32_t frame_counter, stage_address;
		std::uint32_t pending_phase, battle_counter, actors, mapping_pointer;

		static constexpr std::uint32_t actor_stride = 0x8d0;
		constexpr std::uint32_t actor(unsigned side) const noexcept
		{
			return actors + side * actor_stride;
		}

		constexpr std::array<std::uint32_t, 4> input_sites() const noexcept
		{
			return {boundary_pc, input_load, input_return, tick_complete};
		}
	};

	// This driver owns the specialized pbd_game_addresses, actor fields and replay-memory tables. A different
	// memory ABI needs its own driver; a matching title or a relocated frame callback cannot opt it in by itself.
	enum class layout
	{
		none,
		dr_npub30009
	};

	// The callback PCs and return address must be among the words verified for this image.
	struct match_sites
	{
		code_digest::site<4> code;
		code_digest::site<12> punish_code;
		constexpr std::uint32_t commit() const noexcept
		{
			return code.addresses.front();
		}
		constexpr std::uint32_t contact() const noexcept
		{
			return code.addresses.back();
		}
		constexpr std::uint32_t contact_applied() const noexcept
		{
			return punish_code.addresses.back();
		}
	};

	// Where a session steps in: the game's reseed at a match start, a stage's readiness check, the two loading state-slot
	// steps, and the drawing a repeated step can leave out (docs/design/rollback-memory.md).
	struct session_sites
	{
		std::uint32_t reseed, stage_check_start, stage_check_end;
		// The first slot step runs in supported_game::scene::pre_battle_load, the second in supported_game::scene::pre_vs_load.
		std::uint32_t slot_step_start, slot_step_end, second_slot_step_start, second_slot_step_end;
		// Draws with effects a live frame can read; a gate judges each skip of one.
		std::uint32_t player_draw, stage_camera_draw, effects_draw;
		std::array<std::uint32_t, 4> replay_draws;
		// Leaving these out keeps simulation state and random draws unchanged only while a round is fought.
		std::array<std::uint32_t, 10> fight_draws;

		constexpr std::array<std::uint32_t, 2> stage_checks() const noexcept
		{
			return {stage_check_start, stage_check_end};
		}
		constexpr std::array<std::uint32_t, 4> slot_steps() const noexcept
		{
			return {slot_step_start, slot_step_end, second_slot_step_start, second_slot_step_end};
		}
	};

	struct profile
	{
		std::string_view title, ppu_hash, file_sha256;
		addresses sites;
		layout driver = layout::none;
		std::span<const std::string_view> features;
		match_sites match;
		session_sites session;

		constexpr bool supports(std::string_view feature) const noexcept
		{
			for (auto name : features)
				if (feature == name)
					return true;
			return false;
		}
	};

	// PARAM.SFO identity and RPCS3's digest of the main ELF. Neither alone identifies this revision.
	inline constexpr char title_id[] = "NPUB30009";
	inline constexpr char executable_hash[] = "PPU-3b68a1ecc7531d1ae170fb00e2db03d17bffcd44";
	// The SHA-256 of the same executable's file. Every recording names it (gameExecutableSha256), so it never changes.
	inline constexpr char executable_sha256[] =
		"b56e25e9210ed3c4fc19f3dfae686b7246aef386cdd4f88c80e0b89141ff887d";

	inline constexpr std::array<std::string_view, 8> dr_features{
		"rank-stakes-1", "ranked-notices-1", "opponent-results-1", "character-ranks-1",
		"watch-fast-forward-1", "watch-turn-1", "watch-turn-confirm-1", "watch-view-1"};
	inline constexpr profile retail{title_id, executable_hash, executable_sha256,
		{
			.main_ppu_id = 0x01000000,
			.toc = 0x470540,
			.gpu_load_probe = 0x259dfc,
			.boundary_pc = 0x12d74,
			.boundary_lr = 0x10d60,
			.input_load = 0x12f80,
			.input_return = 0x12ec0,
			.tick_complete = 0x12efc,
			.battle_update = 0x15458,
			.battle_update_return = 0x50bac,
			.frame_start_clock = 0x36c4b8,
			.reader_semaphore_wait = 0x9ab4c,
			.decoder_semaphore_wait = 0x1ebaf4,
			.game_mode_address = 0x1008ebac,
			.save_image = 0x10684960,
			.player_records = 0x106c9934,
			.player_record_stride = 0x1f4,
			.scene_address = 0x1008f070,
			.subscene_address = 0x1008f074,
			.frame_counter = 0x1008f07c,
			.stage_address = 0x1008f088,
			.pending_phase = 0x10093230,
			.battle_counter = 0x1008f05c,
			.actors = 0x10090040,
			.mapping_pointer = 0x468628,
		},
		layout::dr_npub30009, dr_features,
		{
			// Commit, transition, terminal and contact.
			.code = {{0xf26f4, 0xf2c84, 0xf07a4, 0x16d9c},
				code_digest::parse("40c2f13b4a93a2508e08814dab8a2037468d252b3001a9d1ffffcb67b4810c03")},
			// Last active cursor, contact latch, reaction selection and the application call.
			.punish_code = {{0x17cc8, 0x17ccc, 0x17cd4, 0x17d20, 0x17d30, 0x17eb0, 0xf1df4, 0xf1e00, 0x18cc8, 0x18cd4, 0x1848c, 0x18490},
				code_digest::parse("688fed3012470e0552a6ee6a79a1b0b3c01da23f15563262152b1d4b07d2f38a")},
		},
		{
			.reseed = 0x15a88,
			.stage_check_start = 0x52298,
			.stage_check_end = 0xcb96c,
			.slot_step_start = 0x52288,
			.slot_step_end = 0x52290,
			.second_slot_step_start = 0x117c70,
			.second_slot_step_end = 0x117c78,
			.player_draw = 0x2649a8,
			.stage_camera_draw = 0x260d44,
			.effects_draw = 0x9f8d0,
			// Shadows, the stage camera's layer, the fighters' models, and their skinning on the SPUs.
			.replay_draws = {0x158d6c, 0x260d44, 0x2649a8, 0x268778},
			.fight_draws = {0x95d94, 0xc24c8, 0x1118e0, 0x158cbc, 0x1ec6fc, 0x1eed14, 0x26097c, 0x260b70, 0x262ccc, 0x2898c4},
		}};
	inline constexpr std::array catalogue{&retail};

	constexpr const profile* select(std::string_view title, std::string_view hash,
		std::span<const profile* const> known = catalogue) noexcept
	{
		for (const auto* revision : known)
			if (revision->title == title && revision->ppu_hash == hash)
				return revision;
		return nullptr;
	}

	constexpr bool catalogued_title(std::string_view title) noexcept
	{
		for (const auto* revision : catalogue)
			if (revision->title == title)
				return true;
		return false;
	}

	constexpr bool native_driver(const profile* selected) noexcept
	{
		return selected && selected->driver == layout::dr_npub30009;
	}

	// The slot holding the pad mapping address can move independently of the mapping table.
	inline bool mapping_pointer_matches(const profile* image, std::uint32_t expected, auto read_word)
	{
		std::uint32_t pointer = 0;
		return native_driver(image) && image->sites.mapping_pointer && read_word(image->sites.mapping_pointer, pointer) && pointer == expected;
	}

	constexpr int input_slot(const profile* image, std::uint32_t address) noexcept
	{
		if (native_driver(image))
		{
			const auto sites = image->sites.input_sites();
			for (unsigned i = 0; i < sites.size(); ++i)
				if (sites[i] == address)
					return static_cast<int>(i);
		}
		return -1;
	}
} // namespace pbd::executables
