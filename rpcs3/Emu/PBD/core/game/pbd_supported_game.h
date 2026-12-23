#pragma once

#include "Emu/PBD/core/game/pbd_code_digest.h"

#include <array>
#include <cstdint>

// Facts about the one supported release, used to recognise the game, its main thread and the per-frame point PBD acts
// at.
namespace pbd::supported_game
{
	// Title id in PARAM.SFO; probe sites and the memory layout arm only for it (PPUModule.cpp).
	inline constexpr char title_id[] = "NPUB30009";
	// The emulator's hash of the supported executable (Emu.GetExecutableHash()). Features that check it arm only for this
	// executable; the probe sites and the memory layout check title_id alone.
	inline constexpr char executable_hash[] = "PPU-3b68a1ecc7531d1ae170fb00e2db03d17bffcd44";

	// The emulator gives the first PPU thread, the game's main thread, the first id of the PPU range.
	inline constexpr std::uint32_t main_ppu_id = 0x01000000;
	// The main executable's table-of-contents base, which the main thread holds while it runs; the game's global pointers
	// sit at fixed offsets below it.
	inline constexpr std::uint32_t toc = 0x470540;
	// The point in the load-monitor sampler just after it queries the GPU's duration.
	inline constexpr std::uint32_t gpu_load_probe = 0x259dfc;

	// The frame boundary: the per-frame point the emulator observes, which the main thread reaches once per frame.
	inline constexpr std::uint32_t boundary_pc = 0x12d74;
	// The return address the main thread holds when it reaches boundary_pc on its per-frame pass.
	inline constexpr std::uint32_t boundary_lr = 0x10d60;

	// The game mode, the first word of the game's state context (4 in VS, 10 in Practice).
	inline constexpr std::uint32_t game_mode_address = 0x1008ebac;
	inline constexpr std::uint32_t practice_mode = 10;
	// The game's save (SYS-DATA) as the game loaded it, from offset 0.
	inline constexpr std::uint32_t save_image = 0x10684960;
	// Each side's player record, the player card (pbd_game_profile.h and pbd_fight_money.h read its fields).
	inline constexpr std::uint32_t player_records = 0x106c9934, player_record_stride = 0x1f4;
	// The scene and subscene words, which the game updates as it moves between screens (scene 3 with subscene 44 is
	// the character select).
	inline constexpr std::uint32_t scene_address = 0x1008f070;
	inline constexpr std::uint32_t subscene_address = 0x1008f074;
	// The battle's two scenes: 16 loads a round, 17 plays it.
	constexpr bool battle_scene(std::uint32_t scene) noexcept
	{
		return scene == 16 || scene == 17;
	}
	// The game's frame counter, which the match initializer reads just before it seeds the random generator.
	inline constexpr std::uint32_t frame_counter = 0x1008f07c;
	// The stage the match loads.
	inline constexpr std::uint32_t stage_address = 0x1008f088;
	namespace random_tls
	{
		// The C library's random generator keeps its seed, initialization flag, last value and 32-word table in the
		// thread's local storage, at these offsets from the thread pointer.
		inline constexpr std::uint32_t seed_before_r13 = 0x7000;
		inline constexpr std::uint32_t flag_after_r13 = 0x9094;
		inline constexpr std::uint32_t words_after_r13 = 0x9098;
		inline constexpr std::uint32_t tail_bytes = 0x8c;
	} // namespace random_tls
	// The game's three random generators, by the entry of each core routine and its exit: the C library's (its state in
	// random_tls), one whose state its caller passes in r3, and the Mersenne Twister.
	namespace random_core
	{
		inline constexpr std::uint32_t c_library = 0x3afc3c, c_library_exit = 0x3afd48;
		inline constexpr std::uint32_t passed_state = 0xe859c, passed_state_exit = 0xe85c4;
		inline constexpr std::uint32_t twister = 0x66950, twister_exit = 0x66af8;
	} // namespace random_core
	namespace wolf_motion
	{
		// Motion initialization acts only where these four code words match the supported executable.
		inline constexpr std::uint32_t stage = 0x20;
		inline constexpr std::uint32_t caller = 0xc6a2c;
		inline constexpr code_digest::site<4> code{{0xc6a28, 0xcb9b4, 0x2979b4, 0x2979b8},
			code_digest::parse("044307bc6fa1b290b45a98df34548d5e1eef1ae0ae60e0221283982e69fbaa53")};
		inline constexpr std::uint32_t actor_controller = 0x8ac, controller_bias = 0xb30, request = 0x1be;
	} // namespace wolf_motion

	// Guest addresses from `begin` up to `end`, `end` excluded.
	struct address_span
	{
		std::uint32_t begin = 0;
		std::uint32_t end = 0;
	};
	// The main executable's data segment, which the loader maps at boot: the game keeps its global state there, the
	// state context and the scene words above and the two fighters' actors among it.
	inline constexpr address_span data_block{0x10000000, 0x10800000};
	// The code of the game's two wrappers around its Mersenne Twister generator, which save their caller's return address in
	// the previous stack frame's linkage area.
	inline constexpr std::array<address_span, 2> mt_wrappers{{{0x66b14, 0x66db4}, {0x162204, 0x1622c0}}};
} // namespace pbd::supported_game

namespace pbd::replay_memory
{

	inline constexpr const auto& title_id = supported_game::title_id;
	inline constexpr const auto& executable_hash = supported_game::executable_hash;
	inline constexpr std::uint32_t main_thread = supported_game::main_ppu_id;
	inline constexpr std::uint32_t toc = supported_game::toc;
	inline constexpr std::uint32_t match_initialize = 0x159f0;

	// The VS flow object holds the mode and the set's history: the completed games, each side's wins and the drawn games,
	// which the game advances as each game ends.
	inline constexpr std::uint32_t flow_mode = supported_game::game_mode_address;
	inline constexpr std::uint32_t flow_toc_slot = toc - 0x7560;
	inline constexpr std::uint32_t completed_games = 0x1008ebe0;
	inline constexpr std::uint32_t left_wins = 0x1008ebf4;
	inline constexpr std::uint32_t right_wins = 0x1008ebf8;
	inline constexpr std::uint32_t drawn_games = 0x1008ebfc;
	// Flow words a finished game leaves and the next game keeps; without them a fresh boot draws randomness a different
	// number of times on its first frame.
	inline constexpr std::array<std::uint32_t, 5> previous_game_flow = {
		0x1008ec6c, 0x1008f08c, 0x1008f090, 0x100932a8, 0x100932ac};

	// The camera a finished game leaves. Stage objects read its unset part to decide whether effects spawn, which draws
	// randomness.
	inline constexpr std::uint32_t camera_block = 0x100996a0;
	inline constexpr std::uint32_t camera_block_bytes = 0x850;
	// The KO camera variant: each KO picks the next one, (x+1)%3, so the next game's first KO continues from it.
	inline constexpr std::uint32_t ko_camera_variant = 0x10099f10;
	// A stage fade word that the next game reads before it sets the word again.
	inline constexpr std::uint32_t stage_fade_word = 0x10084ea0;

	// The projection distance the next game's first frusta read before setting it; outside camera_block.
	inline constexpr std::uint32_t projection_distance = 0x10053590;
	inline constexpr std::uint32_t projection_distance_toc_slot = toc - 0x6f1c;
	// The four places that load and store the distance for the frusta, by digest.
	inline constexpr code_digest::site<4> projection_code{{0x6d6b8, 0x6d6e8, 0x6d768, 0x6d76c},
		code_digest::parse("7de4d58494e9af2dc2c10a6ebdd26345849c2df7f04a1f775e55f1e1de1d9466")};

	// The fighters' effect controller, kept across games. Its frame phase never resets and picks the frames that draw
	// randomness.
	inline constexpr std::uint32_t effect_controller = 0x1009fdd0;
	inline constexpr std::uint32_t effect_controller_bytes = 0x50;

	// Each stage owns its background actors through this table, including after a different-stage Rematch. Of each actor's
	// controller (background_controller), only background_words and background_quiet survive into the next initializer.
	inline constexpr std::uint32_t background_count = 0x10425058, background_table = 0x10091ab8;
	inline constexpr std::uint32_t background_kind = 0x48, background_controller = 0x8a8, background_quiet = 0x8b0;
	inline constexpr std::array<std::uint32_t, 8> background_words = {0x68, 0x8c, 0x90, 0x94, 0x98, 0x9c, 0xa0, 0xa4};
	// The table's own room: its slots run from background_table to the next global (background_table_end). A crowded
	// stage fills more than half of them. Every slot is located and read on its own, so this bound only limits a record's size.
	inline constexpr std::uint32_t background_table_end = 0x10091cb0;
	inline constexpr std::uint32_t background_limit = (background_table_end - background_table) / 4;

	inline constexpr std::uint32_t actors = 0x10090040;
	inline constexpr std::uint32_t actor_stride = 0x8d0;
	// Both fighters' actors, the block the per-frame check hashes as its first region.
	inline constexpr std::uint32_t actor_records_bytes = 2 * actor_stride;
	inline constexpr std::uint32_t actors_toc_slot = toc - 0x7eec;
	// The actor's side, 0 or 1.
	inline constexpr std::uint32_t actor_side = 0x12;
	inline constexpr std::uint32_t actor_style = 0x3e;
	// The fighter (u16) and the row of the character pick table it was loaded from (u16). A row names fighter and
	// costume, so two picks can share a COM style and still differ here.
	inline constexpr std::uint32_t actor_fighter = 0x40;
	inline constexpr std::uint32_t actor_row = 0x42;
	inline constexpr std::uint32_t actor_com_bank = 0x50;
	inline constexpr std::uint32_t actor_opponent = 0x5c;
	// A link between the two actors that each writes to the other.
	inline constexpr std::uint32_t actor_interaction = 0x60;
	// Pointers into a loaded COM image that the move code leaves behind and the next game starts on. The move code sets
	// the first three again, but reads the second before that.
	inline constexpr std::array<std::uint32_t, 6> actor_move_records = {0xc0, 0xc4, 0x320, 0x7e4, 0x818, 0x81c};

	// The quantized transform terms (stored by planar_x and planar_z) and their float sum (transform_sum).
	inline constexpr std::uint32_t actor_planar = 0xe0;
	inline constexpr std::uint32_t actor_transform_sum = 0x12c;
	// The descriptor code (descriptor_code) and the descriptor deltas (descriptor_delta_store).
	inline constexpr std::uint32_t actor_descriptor_code = 0x17a;
	inline constexpr std::uint32_t actor_descriptor_deltas = 0x2b8;
	// A reaction cursor in the opponent's COM bank (reaction_advance moves it). The actor initializer clears the cursor's
	// run head and length but not the cursor itself.
	inline constexpr std::uint32_t actor_reaction_cursor = 0x2bc;
	// The reaction entry the actor hands to its partner actor.
	inline constexpr std::uint32_t actor_reaction_entry = 0x300;
	// The actor initializer starts the current bank and the two banks after actor_com_bank equal to it; the move code
	// switches the current bank later. The partner's cursor is written through the partner link.
	inline constexpr std::uint32_t actor_bank_54 = 0x54;
	inline constexpr std::uint32_t actor_bank_58 = 0x58;
	inline constexpr std::uint32_t actor_partner = 0x64;
	inline constexpr std::uint32_t actor_current_bank = 0xbc;
	// Float motion steps (stored by target_motion and reaction_motion).
	inline constexpr std::uint32_t actor_motion_step = 0x2f8;
	// The accepted reaction code, kept for repeated-reaction handling (last_reaction_update).
	inline constexpr std::uint32_t actor_last_reaction_code = 0x308;
	// The conditions of COM commands 0x11e and 0x22, kept after the commands are evaluated (reaction_conditions_update).
	inline constexpr std::uint32_t actor_reaction_command_11e = 0x318;
	inline constexpr std::uint32_t actor_reaction_command_22 = 0x31a;
	// The result word of the returned command group, an inline record member included (reaction_result_store).
	inline constexpr std::uint32_t actor_reaction_result = 0x324;
	// The bone transforms keep four segments before the collision spheres.
	inline constexpr std::uint32_t actor_bone_count = 0x197;
	inline constexpr std::uint32_t actor_bone_segments = 0x328;
	inline constexpr std::uint32_t bone_segment_bytes = 0x18;

	// Contact geometry and a sphere index (hit_contact_output); a new game clears only the two slot flags
	// (hit_contacts_initialize).
	inline constexpr std::uint32_t actor_hit_contacts = 0x530;
	inline constexpr std::uint32_t hit_contact_bytes = 0x50;
	inline constexpr std::uint32_t hit_contact_end_offset = 0x10;
	inline constexpr std::uint32_t hit_contact_delta_offset = 0x20;
	inline constexpr std::uint32_t hit_contact_sphere_offset = 0x38;
	inline constexpr std::uint32_t hurt_sphere_count = 14;
	// Both contacts name the actor as their owner; the selected contact is one of them, the first after the actor
	// initializer.
	inline constexpr std::uint32_t actor_selected_contact = 0x5d0;

	// The segment helpers keep their end-minus-start vector and the last copied vector.
	inline constexpr std::uint32_t actor_segment_delta = 0x688;
	inline constexpr std::uint32_t actor_copied_segment_delta = 0x694;
	// Damage processing remembers the prior 16.16 life word before changing current life.
	inline constexpr std::uint32_t actor_prior_life = 0x6b4;
	// A signed reaction-record term is converted to float; blend mode 3 remembers the current weight.
	inline constexpr std::uint32_t actor_reaction_scalar = 0x2ec;
	inline constexpr std::uint32_t actor_previous_blend_weight = 0x804;
	// Six clip slots. The first two words of slot i hold pair clip_slot_pairs[i] of the loaded COM image's pair list
	// (com_clip_pairs), which the loader fills in. The rest of a slot is its time and flags.
	inline constexpr std::uint32_t actor_clip_slots = 0x828;
	inline constexpr std::uint32_t clip_slot_bytes = 0x14;
	inline constexpr std::array<std::uint32_t, 6> clip_slot_pairs = {2, 1, 1, 3, 4, 5};
	// The actor's word of the side-flag table (side_flags + 4 * side); the match initializer sets it again.
	inline constexpr std::uint32_t actor_side_flag = 0x8a0;
	inline constexpr std::uint32_t side_flags = 0x1041c170;
	// Words a mode extension sets; a VS game start holds 0 in both.
	inline constexpr std::array<std::uint32_t, 2> actor_mode_extension = {0x8a8, 0x8ac};
	// The bone-root object; its pool address differs between a live set and a fresh boot, so the frame check skips this
	// word.
	inline constexpr std::uint32_t actor_bone_root = 0x8c0;
	// The bone-root object's link back to the actor it belongs to.
	inline constexpr std::uint32_t bone_root_actor = 0x10;
	// The load descriptor installs the fighter's model object here before the match initializer, whose kind-2 path reads
	// through it.
	inline constexpr std::uint32_t actor_model = 0x8a4;

	// The COM loader publishes section starts, counts and the next section's start.
	inline constexpr std::uint32_t com_version = 0x100;
	inline constexpr std::uint32_t com_magic = 0x434f4d00;
	inline constexpr std::uint32_t com_payload_offset = 0x274;
	// The directory before the payload holds the (start, count) pairs the loader publishes.
	inline constexpr std::uint32_t com_records_catalog = 0x188;
	inline constexpr std::uint32_t com_groups_catalog = 0x198;
	inline constexpr std::uint32_t com_samples_catalog = 0x1a8;
	inline constexpr std::uint32_t com_record_bytes = 0x50;
	inline constexpr std::uint32_t com_group_bytes = 12;
	inline constexpr std::uint32_t com_group_result_offset = 8;
	inline constexpr std::uint32_t com_record_result_offset = 16;
	inline constexpr std::uint32_t com_sample_bytes = 2;
	// How far the game reads through a pointer into the payload: a whole record.
	inline constexpr std::uint32_t com_record_span = com_record_bytes;
	// Six (A, B) word pairs naming the image's clips: A in the image, B in the motion archive (the loader sets the B
	// words at every load).
	inline constexpr std::uint32_t com_clip_pairs = 0x240;
	inline constexpr std::uint32_t com_clip_pair_count = 6;
	inline constexpr std::uint32_t max_com_bank = 0xfffffe4f;

	// The inherited flag, derived from byte 0x20 of the active descriptor (descriptor_flag_derive).
	inline constexpr std::uint32_t descriptor_object = 0x10423614;
	inline constexpr std::uint32_t descriptor_pointer = 0x10423618;
	inline constexpr std::uint32_t descriptor_toc_slot = toc - 0x7edc;
	inline constexpr std::uint32_t descriptor_flag = 0x1008f0e0;
	inline constexpr std::uint32_t descriptor_flag_toc_slot = toc - 0x7ea8;
	inline constexpr std::uint32_t descriptor_flag_offset = 0x20;

	// SHA-256 of a span of loaded code. The carry hashes it before touching history or actor state and leaves both
	// alone on a mismatch.
	struct body_signature
	{
		std::uint32_t address;
		std::uint32_t bytes;
		const char* sha256;
	};

	inline constexpr body_signature history_update{
		0x5eed4, 0x160, "98c8eea8f6d4d080c2bb54e558c73170568cea1deb659c355b4e7e90960016d2"};
	inline constexpr body_signature history_initialize{
		0x4f14c, 0x4c, "4217560b685c7826db94f1131000a2c6d8a143453bde041c872b063f33ee66ca"};
	inline constexpr body_signature planar_x{
		0x33490, 0x1c, "2b4d668826ef296c9e43bfb947a7c6c16965af8fb9d6dd2d2fdd153eba0a6a7a"};
	inline constexpr body_signature planar_z{
		0x335a0, 0x20, "d13ee288a6d4a74ab1076c0aedee4a062bc5742c1b390c8077801dca1016ae9c"};
	inline constexpr body_signature transform_products{
		0x36f34, 0x60, "c7d3edb22d2f806a72efd8e161c6d037c07211e5a6ef09cd39fc07bdde616bee"};
	inline constexpr body_signature transform_sum{
		0x37108, 0x3c, "540c94b33c7b1f798a5a24e191243af67c2566691ebfe1a553ee71b1c588bcd0"};
	inline constexpr body_signature descriptor_code{
		0xf09dc, 0x10, "26ab69023ca4261e615fbfe2f0d2fa203bd28e51741f3a84bff5f4c53564895e"};
	inline constexpr body_signature descriptor_delta_compute{
		0xf3378, 0x2c, "59fd85c3ebb34cdc29bd434798d7b5313d52daae10b479b79f10d66addb02a77"};
	inline constexpr body_signature descriptor_delta_store{
		0xf33fc, 0x10, "effffa4011e7b59761c5eaa2c3fdc0c0bcfbf634818837d4e42aec72912c56de"};
	inline constexpr body_signature com_records_load{
		0xd5854, 0x38, "dce20e38b3a5832c99673ed0922ddfb9d9529879f6b775dba274c4145c270d71"};
	inline constexpr body_signature com_samples_load{
		0xd5954, 0x54, "347461e095933ebaf2b5e78f5fbc4cfd957386ba375545a2dbcb187371863d26"};
	inline constexpr body_signature opponent_read{
		0x1817c, 0x10, "3f22d7232613fc1cc1ade534bb49fcb59a89b4604c76627aad40863d04094a06"};
	inline constexpr body_signature reaction_advance{
		0x32104, 0x1c, "14feb57f859e68f1f723487ae11ddcc1ed23e4b093d0a2a8dd4b023fff925151"};
	inline constexpr body_signature target_motion{
		0xe8dac, 0x48, "3cddbb57b12be8ef64173d369cc6b4d0ac6b0e8afe811fe8ddeedc416dbf2573"};
	inline constexpr body_signature reaction_motion{
		0xf1914, 0x6c, "49ddcfacd5f35312542d4cb9a54c39b231b9ac99cc7efb27afff66347b4a32d2"};
	inline constexpr body_signature last_reaction_update{
		0xeea3c, 0x78, "0d2c8a6e31e6200c7cf848b03633cd462053734dd442f1fd6e0291f404097a32"};
	inline constexpr body_signature reaction_conditions_update{
		0xeffbc, 0x1a0, "ecbc1150c5ff06500d879b42658ac38d340511b37ad16e65e7a7279c12454eb2"};
	inline constexpr body_signature bone_segment_start{
		0x37e6c, 0x1ac, "087e5067f4f6e747b5ce7202b145e9a1984b397479b686c3d5c3979155d967ad"};
	inline constexpr body_signature bone_segment_end{
		0x38f7c, 0x3c, "b5fa7650624ae4d0552c45e3ba1c11d94751bb44a291eb051631808a2caf02c9"};
	inline constexpr body_signature reaction_groups_load{
		0xd571c, 0x68, "855695bf38ff83ace483ed8462bda4990a8f4fcf1749657d74aa6203343669d7"};
	inline constexpr body_signature reaction_record_members_load{
		0xd5854, 0x100, "3223c71282d696ee59f142bac94a703ae5fc908846838b87c85c2fc886065994"};
	inline constexpr body_signature reaction_result_store{
		0x18cbc, 0x20, "996d1a3eb8422eb92ddf4d4c5e8c5174d1d58d5dbd8393d1891b2e1763d21368"};
	inline constexpr body_signature com_payload_relocation{
		0xd4c34, 0x158, "031736018c7fd86502a9871fcc86ccfa09c5f3f874a67bd049c97118405ac6e4"};
	inline constexpr body_signature hit_contact_output{
		0x486d8, 0x54, "708bf724590e25e88079744070ff3c12aeab068b7983c4fb84a7d40acfcf059b"};
	inline constexpr body_signature hit_contacts_initialize{
		0x16e78, 0x64, "8283112eba20ce098b834db062c4028892468901dd508a51869ae0fb0b9dc794"};
	inline constexpr body_signature hit_contact_slots{
		0x17c94, 0x34, "88b6fc421a1637a1538ecd116859248e72a33070b9c15d8d6c51db0c4fc399d6"};
	inline constexpr body_signature segment_delta_store{
		0x31670, 0x34, "9976c7ce506e583f6e3e7f77ef1796a9dbe0bff65f6ac75d31c11cfcd5b1326a"};
	inline constexpr body_signature segment_delta_copy{
		0x316a4, 0x1c, "ac8ddaf65e3bf99eeb3a98d78470f203e4be721e0a8d8677e2c2a9ff62d0b9cd"};
	inline constexpr body_signature prior_life_store{
		0x12720, 0x10, "ae1c9dbc5cb01a8d13291f6df41e5a629007709203929435ee1a1e4679756aea"};
	inline constexpr body_signature reaction_scalar_store{
		0x4b2bc, 0x40, "baee33e6d19b303ec07057cbca443b00908c4d2c6984f7823b72a5ecd3d0dbd8"};
	inline constexpr body_signature previous_blend_store{
		0x28dbd4, 0x10, "652dffa595186848cae34a9871dc17842741e467182725280420248c2a3d0dde"};
	inline constexpr body_signature previous_blend_trigger{
		0x28ce3c, 0x10, "32b536debbfe9a3ec45bd0bd90122db5622ee478a41706d166a77856ba5b7425"};
	inline constexpr body_signature previous_blend_read{
		0x28c6d8, 0x64, "bb2ee86ab8fee55bb4b8d151d4bcd1cfc47567f377fb5c1bdd69f287a6ef4295"};
	inline constexpr body_signature descriptor_flag_derive{
		0x154b0, 0x14, "e057f173100b9e774ea1dd4cf5b86839b9516ddf38c4105eb8d21fc76ebdb790"};

} // namespace pbd::replay_memory
