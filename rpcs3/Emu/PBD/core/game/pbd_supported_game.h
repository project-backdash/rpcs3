#pragma once

#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_executable_profile.h"
#include "Emu/PBD/core/game/pbd_code_digest.h"

#include <array>
#include <cstdint>

// Facts about the one supported release, used to recognise the game, its main thread and the per-frame point PBD acts
// at.
namespace pbd::supported_game
{
	// Fixed names used by the DR driver and the existing file formats.
	using executables::executable_hash;
	using executables::executable_sha256;
	using executables::title_id;

	// The emulator gives the first PPU thread, the game's main thread, the first id of the PPU range.
	inline constexpr std::uint32_t main_ppu_id = executables::retail.sites.main_ppu_id;
	// The main executable's table-of-contents base, which the main thread holds while it runs; the game's global pointers
	// sit at fixed offsets below it.
	inline constexpr std::uint32_t toc = executables::retail.sites.toc;
	// The point in the load-monitor sampler just after it queries the GPU's duration.
	inline constexpr std::uint32_t gpu_load_probe = executables::retail.sites.gpu_load_probe;

	// The frame boundary: the per-frame point the emulator observes, which the main thread reaches once per frame.
	inline constexpr std::uint32_t boundary_pc = executables::retail.sites.boundary_pc;
	// The return address the main thread holds when it reaches boundary_pc on its per-frame pass.
	inline constexpr std::uint32_t boundary_lr = executables::retail.sites.boundary_lr;
	// After the boundary the frame loads and returns each port's input word, input_load then input_return, once per port,
	// and reaches tick_complete after both.
	inline constexpr std::uint32_t input_load = executables::retail.sites.input_load, input_return = executables::retail.sites.input_return, tick_complete = executables::retail.sites.tick_complete;
	// The battle update, the unit a tick counts, and the return address of its per-frame call.
	inline constexpr std::uint32_t battle_update = executables::retail.sites.battle_update, battle_update_return = executables::retail.sites.battle_update_return;
	// Where a session steps in, and the drawing its repeated steps leave out.
	inline constexpr const auto& session_sites = executables::retail.session;
	// Where the game reads the timebase as a frame starts.
	inline constexpr std::uint32_t frame_start_clock = executables::retail.sites.frame_start_clock;
	// The semaphore system calls in which the archive reader and the decoder wait for their next work.
	inline constexpr std::uint32_t reader_semaphore_wait = executables::retail.sites.reader_semaphore_wait, decoder_semaphore_wait = executables::retail.sites.decoder_semaphore_wait;

	// The game mode, the first word of the game's state context.
	inline constexpr std::uint32_t game_mode_address = executables::retail.sites.game_mode_address;
	inline constexpr std::uint32_t versus_mode = 4, practice_mode = 10;
	// The game's save (SYS-DATA) as the game loaded it, from offset 0.
	inline constexpr std::uint32_t save_image = executables::retail.sites.save_image;
	// Each side's player record, the player card (pbd_game_profile.h and pbd_fight_money.h read its fields).
	inline constexpr std::uint32_t player_records = executables::retail.sites.player_records, player_record_stride = executables::retail.sites.player_record_stride;
	// The scene and subscene words, which the game updates as it moves between screens. The subscene word holds the
	// scene the game moves to next, or scene::nothing_pending.
	inline constexpr std::uint32_t scene_address = executables::retail.sites.scene_address;
	inline constexpr std::uint32_t subscene_address = executables::retail.sites.subscene_address;
	// The values of the two scene words that PBD acts on. A VS game runs from the character select through select_exit
	// and the loads around the VS screen to the battle's round_load and round_play.
	namespace scene
	{
		// The cleared scene word. The title screen and main menus stay at it, and the VS loop passes it for one boundary
		// between two screens.
		inline constexpr std::uint32_t none = 0;
		// A mode's initialization, which moves on to resource_load; a rematch's loader runs in it.
		inline constexpr std::uint32_t mode_init = 1;
		// Loads the chosen fighters' resources and produces their styles.
		inline constexpr std::uint32_t resource_load = 2;
		inline constexpr std::uint32_t character_select = 3;
		// The first scene after a confirmed character select.
		inline constexpr std::uint32_t select_exit = 4;
		// The loads before and after the VS screen. The exit gate holds the last readiness test of pre_vs_load and
		// of pre_battle_load, and the match initializer runs in pre_battle_load with round_load pending.
		inline constexpr std::uint32_t pre_vs_load = 8;
		inline constexpr std::uint32_t vs_screen = 10;
		inline constexpr std::uint32_t post_vs_load = 11;
		inline constexpr std::uint32_t pre_battle_load = 12;
		// The highest id of the scenes between select_exit and the battle.
		inline constexpr std::uint32_t last_before_battle = 14;
		// The battle's two scenes: round_load loads a round, round_play plays it.
		inline constexpr std::uint32_t round_load = 16;
		inline constexpr std::uint32_t round_play = 17;
		// The subscene word's value while no scene is pending.
		inline constexpr std::uint32_t nothing_pending = 44;
	} // namespace scene
	constexpr bool battle_scene(std::uint32_t id) noexcept
	{
		return id == scene::round_load || id == scene::round_play;
	}
	// The values of the battle's two phase words, game_address::current_phase and pending_phase.
	namespace battle_phase
	{
		// The phases before the round call: the round's preparation and the character intros, the left fighter's first.
		inline constexpr std::uint32_t left_intro = 1, right_intro = 2, last_before_round_call = 3;
		inline constexpr std::uint32_t round_call = 4, fight = 5;
		inline constexpr std::uint32_t first_knockout = 6, middle_knockout = 7, last_knockout = 8;
		// The stock round replay and the round's result.
		inline constexpr std::uint32_t first_result = 9, second_result = 10, third_result = 11, last_result = 12;
		// Pending in Practice throughout, already while it loads.
		inline constexpr std::uint32_t practice_fight = 17;
		// Pending from the result handlers until the next round's load, or until a decided match leaves the battle.
		inline constexpr std::uint32_t round_exit = 37;
	} // namespace battle_phase
	// A re-executed draw is in the fight when the scene is a battle and both the current and pending updates are the
	// fight's.
	constexpr bool fight_tick(std::uint32_t scene, std::uint32_t current, std::uint32_t pending) noexcept
	{
		return battle_scene(scene) && current == battle_phase::fight && pending == battle_phase::fight;
	}

	// The game's frame counter, which the match initializer reads just before it seeds the random generator.
	inline constexpr std::uint32_t frame_counter = executables::retail.sites.frame_counter;
	// The stage the match loads.
	inline constexpr std::uint32_t stage_address = executables::retail.sites.stage_address;
	// The game's characters; costumes share one.
	inline constexpr std::uint32_t character_count = 35;
	// The character table has 85 rows, and the stock stage lists hold ids up to 0x25.
	inline constexpr std::uint32_t character_row_count = 85, max_character_row = character_row_count - 1;
	inline constexpr std::uint32_t max_stage_id = 0x25;
	namespace random_tls
	{
		// The C library's random generator keeps its seed, initialization flag, last value and 32-word table in the
		// thread's local storage, at these offsets from the thread pointer.
		inline constexpr std::uint32_t seed_before_r13 = 0x7000;
		inline constexpr std::uint32_t flag_after_r13 = 0x9094;
		inline constexpr std::uint32_t words_after_r13 = 0x9098;
		// The last value and the table; from the flag to the table's end; and the same with the next word, which is not the
		// generator's.
		inline constexpr std::uint32_t words_bytes = 0x84, state_bytes = 0x88, tail_bytes = 0x8c;
		// A copy without the padding behind the flag: the seed word, the flag, the last value and the table.
		inline constexpr std::uint32_t packed_bytes = 4 + 1 + words_bytes;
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
	inline constexpr std::uint32_t main_thread = supported_game::main_ppu_id;
	inline constexpr std::uint32_t toc = supported_game::toc;
	inline constexpr std::uint32_t match_initialize = 0x159f0;
	// What match_initialize sets up, the kind its caller passes in r3. A replay file's "initializer" fields hold them too.
	namespace match_kind
	{
		inline constexpr std::uint32_t versus_game = 2, arcade_game = 8;
		// The first round of a game, each later one, and before a later one the clean-up of the round that ended, which
		// leaves the round ordinal as it is.
		inline constexpr std::uint32_t first_round = 4, later_round = 5, round_cleanup = 6;
		constexpr bool of_a_round(std::uint64_t kind) noexcept
		{
			return kind == first_round || kind == later_round || kind == round_cleanup;
		}
	} // namespace match_kind
	// The return addresses of the stock calls that start a VS game with it.
	inline constexpr std::array<std::uint32_t, 3> match_start_callers{0x414fc, 0x44f60, 0x51e70};
	// Before a game starts the game produces its styles in supported_game::scene::resource_load, then hands the battle's
	// resources on with the character select pending, inside the scene handler (pbd::replay_native::scene_handler).
	inline constexpr std::uint32_t style_producer = 0x5a554, resource_handoff = 0x53ee4;

	// The VS flow object holds the mode and the set's history: the completed games, each side's wins and the drawn games,
	// which the game advances as each game ends.
	inline constexpr std::uint32_t flow_mode = supported_game::game_mode_address;
	inline constexpr std::uint32_t flow_toc_slot = toc - 0x7560;
	inline constexpr std::uint32_t completed_games = 0x1008ebe0;
	inline constexpr std::uint32_t left_wins = 0x1008ebf4;
	inline constexpr std::uint32_t right_wins = 0x1008ebf8;
	inline constexpr std::uint32_t drawn_games = 0x1008ebfc;
	// Flow words a finished game leaves and the next game keeps; without them a fresh boot draws randomness a different
	// number of times on its first frame. The second and third are the side that won and the other side, which the game
	// uses as an index. The last two count that side's wins in a row, before and with its last win; the game stops at 999.
	inline constexpr std::array<std::uint32_t, 5> previous_game_flow = {
		0x1008ec6c, 0x1008f08c, 0x1008f090, 0x100932a8, 0x100932ac};
	inline constexpr std::array<std::uint32_t, 5> previous_game_flow_limits = {0xffffffff, 1, 1, 999, 999};

	// The camera a finished game leaves. Stage objects read its unset part to decide whether effects spawn, which draws
	// randomness.
	inline constexpr std::uint32_t camera_block = 0x100996a0;
	inline constexpr std::uint32_t camera_block_bytes = 0x850;
	// The KO camera variant: each KO picks the next one, (x+1)%3, so the next game's first KO continues from it.
	inline constexpr std::uint32_t ko_camera_variant = 0x10099f10;
	inline constexpr std::uint32_t ko_camera_variant_count = 3;
	// A stage fade word that the next game reads before it sets the word again.
	inline constexpr std::uint32_t stage_fade_word = 0x10084ea0;

	// The projection distance the next game's first frusta read before setting it; outside camera_block.
	inline constexpr std::uint32_t projection_distance = 0x10053590;
	inline constexpr std::uint32_t projection_distance_toc_slot = toc - 0x6f1c;
	// The four places that load and store the distance for the frusta, by digest.
	inline constexpr code_digest::site<4> projection_code{{0x6d6b8, 0x6d6e8, 0x6d768, 0x6d76c},
		code_digest::parse("7de4d58494e9af2dc2c10a6ebdd26345849c2df7f04a1f775e55f1e1de1d9466")};
	// The constants the projection reads beside the distance: the radians of half a degree, the aspect above which a
	// picture is wide and its extra scale, the two base scales, a least distance and the factor from width to numerator.
	inline constexpr std::uint32_t projection_radians = toc - 0x6cb0, projection_wide_aspect = toc - 0x6ce4,
								   projection_wide_scale = toc - 0x6c34, projection_minimum = toc - 0x6efc,
								   projection_width_factor = toc - 0x6cb4;
	inline constexpr std::array<std::uint32_t, 2> projection_scales{toc - 0x6c38, toc - 0x6c3c};
	// The title's tangent routine, which the camera projection calls: one float in and out, using only its caller's stack.
	inline constexpr std::uint32_t tangent_routine = 0x3a6e40;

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

	inline constexpr std::uint32_t actors = executables::retail.sites.actors;
	inline constexpr std::uint32_t actor_stride = executables::addresses::actor_stride;
	// Both fighters' actors, the block the per-frame check hashes as its first region.
	inline constexpr std::uint32_t actor_records_bytes = 2 * actor_stride;
	inline constexpr std::uint32_t actors_toc_slot = toc - 0x7eec;
	// The side-flag table, a word per side (actor_field::side_flag).
	inline constexpr std::uint32_t side_flags = 0x1041c170;
	// The bone-root object's link back to the actor it belongs to (actor_field::bone_root).
	inline constexpr std::uint32_t bone_root_actor = 0x10;
	// How far the game reads through a pointer into a moveset's payload: a whole record.
	inline constexpr std::uint32_t com_record_span = moveset_field::record_bytes;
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

	inline constexpr body_signature match_initialize_body{
		match_initialize, 0x1054, "b45802ad8d90b3bc1584caf64ee76b678b3ec86468682391cb0d059c61e1e2ad"};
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
