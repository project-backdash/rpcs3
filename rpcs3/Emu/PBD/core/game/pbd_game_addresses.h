#pragma once

#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"

#include <array>
#include <cstdint>
#include <utility>

// Guest addresses in the supported executable's data, grouped by what PBD reads or writes there. Addresses that
// pbd_supported_game.h already names are used from there.
namespace pbd::game_address
{
	using u32 = std::uint32_t;

	// Scene and mode.
	inline constexpr u32 pad_frame = 0x1008eb9c;
	inline constexpr u32 scene_timer = 0x1008eba8;
	// The scene manager's state word, then the game mode it is asked to switch to.
	inline constexpr u32 scene_manager = 0x1008f060;
	inline constexpr u32 scene_request = 0x1008f064;
	// The table-of-contents slots that hold scene_manager's address, through which the game's own code finds it.
	inline constexpr std::array<u32, 3> scene_manager_toc_slots{supported_game::toc - 0x7f04, supported_game::toc - 0x7498,
		supported_game::toc - 0x21a4};
	// The state word on the title, from a match's resource load through its fight, and on the character select.
	inline constexpr u32 manager_on_title = 1, manager_in_match = 4, manager_on_select = 6;
	// The request word while no mode is asked for.
	inline constexpr u32 no_mode_request = 14;
	inline constexpr u32 player_count = 0x1008f080;
	inline constexpr u32 human_mask = 0x1008f0b0;
	// The battle's phase and the phase it moves to next; supported_game::battle_phase names their values.
	inline constexpr u32 current_phase = 0x1009322c;
	inline constexpr u32 pending_phase = 0x10093230;
	inline constexpr u32 title_last_choice = 0x10093460;
	inline constexpr u32 title_cursor = 0x10093464;
	inline constexpr u32 input_blocked = 0x10092e98;
	// A table-of-contents slot holding input_blocked's address, through which the pause code reads it.
	inline constexpr u32 input_blocked_toc_slot = 0x4687bc;
	inline constexpr u32 game_paused = 0x10092ea4;
	inline constexpr u32 pause_menu_state = 0x10092eb8;
	inline constexpr u32 pause_menu_port = 0x10092ec8;
	inline constexpr u32 replay_mode_flag = 0x10425ce0;
	inline constexpr u32 stage_camera_mode = 0x10053694;
	// The load monitor's state, sample window and index, read once per frame.
	inline constexpr u32 load_monitor_state = 0x100538bc;
	inline constexpr u32 load_monitor_start = 0x100538c0;
	inline constexpr u32 load_monitor_end = 0x100538c4;
	inline constexpr u32 load_monitor_index = 0x100538c8;
	// The frame-start timestamp the load monitor measures from; a correction writes the logical time back.
	inline constexpr u32 frame_start_time = 0x1074f9f8;
	// The title movie's demuxer: its state word is 0 and its joined byte 1 once it has stopped.
	inline constexpr u32 movie_demuxer = 0x10532a38;
	inline constexpr u32 movie_demuxer_state = movie_demuxer + 0x2ac, movie_demuxer_joined = movie_demuxer + 0x2bc;
	// The table-of-contents slot holding the title movie's manager.
	inline constexpr u32 movie_manager_toc_slot = 0x4691f0;
	inline constexpr u32 vblank_count = 0x106d4d88;
	inline constexpr u32 rsx_handshake = 0x106d4c8c;
	// The table-of-contents slot holding the address of the game's pointer to its GCM context (begin, end, current).
	inline constexpr u32 gcm_context_toc_slot = 0x46ff28;
	// The command buffer the game maps for the RSX; an address in it has the IO offset address - io_command_buffer.
	inline constexpr u32 io_command_buffer = 0x40100000, io_command_buffer_end = 0x40500000;
	inline constexpr u32 stream_request = 0x1009fe34;
	inline constexpr u32 stream_result = 0x1009fe5c;
	// The two readiness methods' resource groups, one word per side, and the resource handle table they index.
	inline constexpr u32 readiness_groups = 0x100965f8;
	inline constexpr u32 readiness_groups_alternate = 0x100965dc;
	inline constexpr u32 resource_handles = 0x106c7b0c;
	// The table-of-contents slot holding the weak-handle table's address: eight bytes per handle, its node then the
	// serial the node must still hold.
	inline constexpr u32 weak_handle_table_toc_slot = 0x46e63c;

	// The menu options in the Practice object, by offset from it (pbd::practice::native::owner_view::practice).
	namespace practice_option
	{
		// The Dummy Action is followed by its saved Freestyle value.
		inline constexpr u32 dummy_action = 0x6c, saved_freestyle = 0x70;
		inline constexpr u32 counter_hit = 0x30, input_display = 0x3c, attack_data = 0x14, hit_analysis = 0x18;
		// The words the game writes when its menu commits the options: the menu's five, in its order, and two that go with
		// them.
		inline constexpr std::array<u32, 7> committed{dummy_action, counter_hit, input_display, attack_data, hit_analysis, 0x74, 0x64};
	} // namespace practice_option

	// Match and rounds.
	inline constexpr u32 round_options = 0x1008ebb0;
	inline constexpr u32 side_flip_flag = 0x1008ebd2;
	inline constexpr u32 rounds_option = 0x1008ebd4;
	// The slots the vitality setup reads the mode and the handicaps through.
	inline constexpr u32 vitality_mode_toc_slot = supported_game::toc - 0x7f60, handicaps_toc_slot = supported_game::toc - 0x60c8;
	// Each side's handicap halfword, beside its win count.
	inline constexpr std::array<u32, 2> handicaps{0x1008ebf6, 0x1008ebfa};
	inline constexpr u32 battle_counter = 0x1008f05c;
	// A float: the ground distance between the fighters, which the battle update works out from their world_x and world_z.
	inline constexpr u32 ground_distance = 0x1008f058;
	inline constexpr u32 battle_consumer_counter = 0x1008ebe4;
	inline constexpr u32 round_timer = 0x1008f054;
	inline constexpr u32 round_call_counter = 0x1008f0f0;
	inline constexpr u32 pause_flag = 0x1008f0dc;
	// The game's rules: a flag word, then the round time index and rounds to win among the rule words.
	inline constexpr u32 rule_flag = 0x1008f094;
	inline constexpr u32 game_rules = 0x1008f098;
	inline constexpr u32 round_time_index = 0x1008f09c;
	inline constexpr u32 rounds_to_win = 0x1008f0a0;
	// The most rounds the game plays, one less than twice rounds_to_win, and the most rounds_to_win can be.
	inline constexpr u32 rounds_at_most = 0x1008f0a4;
	inline constexpr u32 max_rounds_to_win = 5;
	// The frames of each round time choice, indexed by round_time_index.
	inline constexpr u32 round_time_frames = 0x10052db0;
	inline constexpr std::array<u32, 2> flow_random{0x1008f0c4, 0x1008f0d0};
	inline constexpr u32 round_ordinal = 0x1008f0e4;
	inline constexpr u32 spawn_selector = 0x10091cf0;
	inline constexpr u32 post_ko_state = 0x10093204;
	inline constexpr u32 round_state = 0x10093214;
	// The game's Mersenne Twister: its index and its state.
	inline constexpr u32 mt_index = 0x10053578, mt_index_toc_slot = supported_game::toc - 0x7028;
	inline constexpr u32 mt_state = 0x10095168, mt_state_toc_slot = supported_game::toc - 0x702c;
	inline constexpr u32 mt_words = 624;
	// The network match seed generator: its seed, state and draw count.
	inline constexpr u32 network_seed = 0x1061d47c;
	inline constexpr u32 network_state = 0x1061d480;
	inline constexpr u32 network_count = 0x1061d484;

	// Select screen.
	inline constexpr std::array<u32, 2> selected_rows{0x10093f50, 0x10093f54};
	inline constexpr u32 selected_rows_toc_slot = supported_game::toc - 0x726c;
	// One record per side; each field below is an offset into it.
	inline constexpr u32 select_player = 0x10093f58, select_player_stride = 0x78;
	constexpr u32 select_record(u32 side) noexcept
	{
		return select_player + side * select_player_stride;
	}
	inline constexpr u32 select_cursor = 0x0, select_random_panel = 0x4, select_base_character = 0x8, select_row = 0x10,
						 select_state = 0x20, select_pad = 0x23, select_committed_row = 0x48, select_handicap = 0x68;
	// select_state's byte while that side is on the stage list.
	inline constexpr u32 select_state_stage_list = 13;
	inline constexpr u32 select_grid = 0x10094048;
	inline constexpr u32 select_grid_mode = select_grid + 0xf8;
	// Its value on the character selects of VS and Practice, whose grid holds the 36 cells of the fighters.
	inline constexpr u32 fighter_grid = 1;
	inline constexpr u32 select_timer = select_grid + 0x8;
	// The stage list's words in select_grid: the side choosing, its cursor, the list's mode, and how many stages the new
	// and the original lists hold.
	inline constexpr u32 select_stage_owner = select_grid + 0xf0, select_stage_cursor = select_grid + 0xfc,
						 select_stage_mode = select_grid + 0x104, select_new_stage_count = select_grid + 0x110,
						 select_old_stage_count = select_grid + 0x114;
	inline constexpr u32 select_grid_layout = 0x10006694;
	inline constexpr u32 select_grid_buttons = 0x1000687d;
	// A read-only record of the grid: select_grid_layout's address at +8 and the grid's cell count at +0xc.
	inline constexpr u32 select_grid_record = 0x441fd0;
	// The character pick table, read-only: per row the fighter and its costume (two halfwords) begin the row.
	inline constexpr u32 character_rows = 0x4403c0, character_row_stride = 0x24;
	constexpr u32 character_row(u32 row) noexcept
	{
		return character_rows + row * character_row_stride;
	}
	// Twelve bytes per character: its costume list pointer and count.
	inline constexpr u32 character_metadata = 0x10052f04;
	// The 64 characters' availability bits, high word first.
	inline constexpr u32 character_unlocks = 0x100934a0;
	// Mokujin's number, and the styles generated for him: nine rounds per side.
	inline constexpr u32 mokujin = 0x12;
	inline constexpr u32 generated_styles = 0x10093470;
	// The slots the character select's code reads its own tables and the mode through.
	inline constexpr u32 select_player_toc_slot = supported_game::toc - 0x7280, select_grid_toc_slot = supported_game::toc - 0x727c,
						 select_grid_buttons_toc_slot = supported_game::toc - 0x60cc, select_grid_record_toc_slot = supported_game::toc - 0x60e4,
						 character_metadata_toc_slot = supported_game::toc - 0x72c4, character_unlocks_toc_slot = supported_game::toc - 0x72c0,
						 select_mode_toc_slot = supported_game::toc - 0x60e0;

	// Fighters and actors.
	constexpr u32 actor(u32 side) noexcept
	{
		return replay_memory::actors + side * replay_memory::actor_stride;
	}
	inline constexpr std::array<u32, 2> actor_pointers{0x10091ab0, 0x10091ab4};
	// Table-of-contents slots holding actor_pointers' address: Practice's, the one the battle's code reads the fighters
	// through and the one the screen projection does.
	inline constexpr u32 actor_pointers_toc_slot = 0x468e5c, battle_actor_pointers_toc_slot = supported_game::toc - 0x7ef0,
						 projection_actor_pointers_toc_slot = supported_game::toc - 0x1c88;
	// The left actor's byte naming the side Practice's player controls.
	inline constexpr u32 practice_side = actor(0) + actor_field::controller;
	inline constexpr u32 fighter_draw = 0x10098f90, fighter_draw_toc_slot = supported_game::toc - 0x1c18;
	inline constexpr u32 stick_directions = 0x1000765c, stick_directions_toc_slot = supported_game::toc - 0x561c;
	// Four neighbouring slots, through which the routine that binds a fighter to its own move table finds its data.
	inline constexpr u32 own_table_toc_slots = supported_game::toc - 0x7bdc;
	inline constexpr u32 fighter_model_class = 0x100841b4;
	inline constexpr u32 fighter_model_alternate_class = 0x100841d8;
	// The table-of-contents slot the alternate model's draw reads its path through: the object it holds points, at +4, to
	// the halfword at +0x12 that picks the path.
	inline constexpr u32 alternate_model_toc_slot = 0x469dbc;
	inline constexpr u32 effect_emitter_class = 0x100649ec;
	inline constexpr u32 effect_emitter_rates = 0x100537fc;
	inline constexpr u32 executable_table = 0x10001030;
	// The two-pair hit collection's source and query objects, and the tables the collection reads.
	inline constexpr u32 collision_source = 0x10098e94;
	inline constexpr u32 collision_query = 0x10098e9c;
	inline constexpr u32 collision_shapes = 0x10053630;
	inline constexpr u32 collision_pairs = 0x10095d6c;
	inline constexpr u32 collision_radii = 0x10052a98;
	// The table-of-contents slots the collection code reads the source, shapes and pairs through.
	inline constexpr u32 collision_source_toc_slot = 0x469704, collision_shapes_toc_slot = 0x46965c,
						 collision_pairs_toc_slot = 0x469654;
	// The slots holding the hurt spheres' radii (collision_radii) and the bone index of each, the array after it.
	inline constexpr u32 collision_radii_toc_slot = 0x468d68, collision_bones_toc_slot = 0x468d74;

	// Input.
	inline constexpr u32 input_ring = 0x104ccdfc;
	inline constexpr u32 input_ring_written = 0x104cce3c;
	inline constexpr u32 input_counter = 0x104cce40, input_counter_toc_slot = supported_game::toc - 0x4ad0;
	// The 0x80 bytes of input history and masks the per-frame check hashes, the four input masks and each port's
	// held mask.
	inline constexpr u32 input_history = 0x10099f80;
	inline constexpr u32 input_masks = 0x10099fac;
	inline constexpr u32 held_masks = 0x10099fb4;
	// Each side's controller mapping, 32 bytes.
	inline constexpr u32 controller_mappings = 0x100500cc;

	// Saves and options.
	inline constexpr u32 save_object = 0x10684690;
	inline constexpr u32 save_preferences = supported_game::save_image + 0x4;
	inline constexpr u32 save_rounds = supported_game::save_image + 0x5;
	inline constexpr u32 save_round_time = supported_game::save_image + 0x6;
	inline constexpr u32 save_sound = supported_game::save_image + 0xa;
	inline constexpr u32 save_keys = supported_game::save_image + 0x11;
	inline constexpr std::array<u32, 2> save_last_characters{supported_game::save_image + 0x30,
		supported_game::save_image + 0x34};
	// The option menu's items, twelve bytes each: rounds first, the four sound items from the sixth.
	inline constexpr u32 option_items = 0x106846a8, option_item_stride = 0xc, sound_option_item = 5;
	inline constexpr u32 sound_item_classes = 0x10084448, sound_item_class_stride = 0x24;
	inline constexpr u32 setup_records = 0x1054ae60;
	inline constexpr u32 editor_save_records = 0x1054ae70;

	// Practice and Customize.
	// The mode object the Practice and VS flows share; VS keeps its win counts there.
	inline constexpr u32 mode_object_pointer = 0x10052a50;
	inline constexpr u32 pause_object_class = 0x10082138;
	inline constexpr u32 pause_resource_class = 0x10082158;
	inline constexpr u32 pause_resource_draw = 0x10082168;
	// The function descriptor pause_resource_draw holds: the draw's code address, then its table of contents.
	inline constexpr u32 pause_resource_draw_descriptor = 0x44dbd0;
	// The constants the stock centre placement reads: each side's x, the floor level, and the turn halved into each side's
	// yaw.
	inline constexpr std::array<u32, 4> centre_placement_constants{0x468774, 0x46877c, 0x46876c, 0x468784};
	// The camera, its view and its look-at target.
	inline constexpr u32 camera = 0x10099730;
	inline constexpr u32 camera_view = 0x10099b10;
	inline constexpr u32 camera_target = 0x10099b20;
	inline constexpr u32 side_flip_mode = 0x1009bca0;
	inline constexpr u32 editor_state = 0x10538e38;
	inline constexpr u32 editor_parent = 0x104cb574;
	inline constexpr u32 aura_items = 0x100179cc;
	// The table of loaded resource buffers, and the buffer the costume pack is loaded into before character select.
	inline constexpr u32 resource_buffers = 0x10095c7c, costume_pack_buffer = 0x25;

	// Replay and checkpoints.
	// The geometry and draw request managers and the geometry manager's list blocks.
	inline constexpr u32 geometry_manager = 0x10742880;
	inline constexpr u32 geometry_pending = 0x107468e0;
	inline constexpr u32 geometry_requests = 0x10748114;
	inline constexpr u32 draw_manager = 0x1074be80;
	// Two 64 KiB regions near the effects.
	inline constexpr std::array<u32, 2> effect_candidate_regions{0x10650000, 0x10740000};
	// liblv2's lightweight mutexes, 0x18 bytes each.
	inline constexpr std::array<u32, 15> lwmutexes{0x106d4a50, 0x106d4d00, 0x1073d4a0, 0x1073de00, 0x1073f480, 0x1073f780,
		0x10742380, 0x107499a0, 0x10749c38, 0x10749d18, 0x1074bea8, 0x1074bee0, 0x1074d388, 0x1074d498, 0x10752088};
	inline constexpr u32 lwmutex_bytes = 0x18;

	// The checkpoint memory map: the static pages every checkpoint copies, the spans it never copies or rewinds, the
	// spans undo capture never arms and the I/O spans it may arm.
	using checkpoint_span = std::pair<u32, u32>;
	inline constexpr std::array<checkpoint_span, 135> static_ranges{{
		{0x10052000, 0x10054000},
		{0x10065000, 0x10066000},
		{0x10068000, 0x10069000},
		{0x10082000, 0x10083000},
		{0x1008e000, 0x10097000},
		{0x10098000, 0x1009b000},
		{0x1009d000, 0x100a2000},
		{0x100a3000, 0x100a5000},
		{0x100b0000, 0x100b1000},
		{0x1041c000, 0x1041d000},
		{0x10420000, 0x10424000},
		{0x10425000, 0x10459000},
		{0x104cb000, 0x104cd000},
		{0x104eb000, 0x104ec000},
		{0x104ed000, 0x104ee000},
		{0x10509000, 0x1050a000},
		{0x10532000, 0x10533000},
		{0x10539000, 0x1053a000},
		{0x10546000, 0x10548000},
		{0x1054a000, 0x1054b000},
		{0x10612000, 0x10613000},
		{0x1061f000, 0x10620000},
		{0x10622000, 0x10623000},
		{0x10624000, 0x10628000},
		{0x1062c000, 0x1062f000},
		{0x10631000, 0x10632000},
		{0x10633000, 0x10635000},
		{0x10638000, 0x1063b000},
		{0x1063d000, 0x1063f000},
		{0x10640000, 0x10642000},
		{0x10644000, 0x10645000},
		{0x10649000, 0x1064f000},
		{0x10652000, 0x10658000},
		{0x1065b000, 0x1065c000},
		{0x10660000, 0x1066a000},
		{0x1066e000, 0x1066f000},
		{0x10672000, 0x10673000},
		{0x10677000, 0x10678000},
		{0x1067b000, 0x1067c000},
		{0x106c8000, 0x106ca000},
		{0x106cd000, 0x106cf000},
		{0x106d1000, 0x106d3000},
		{0x106d4000, 0x106d5000},
		{0x1073d000, 0x1073e000},
		{0x1073f000, 0x10740000},
		{0x10742000, 0x10747000},
		{0x10748000, 0x1074c000},
		{0x1074d000, 0x1074e000},
		{0x1074f000, 0x10750000},
		{0x10752000, 0x10754000},
		{0x20000000, 0x20001000},
		{0x20010000, 0x20011000},
		{0x40000000, 0x40001000},
		{0x4000a000, 0x4000b000},
		{0x4000d000, 0x4000e000},
		{0x40011000, 0x40012000},
		{0x4001a000, 0x4001c000},
		{0x4002d000, 0x4002e000},
		{0x40049000, 0x4004a000},
		{0x400ca000, 0x400db000},
		{0x40766000, 0x4076e000},
		{0x40790000, 0x40791000},
		{0x40792000, 0x40793000},
		{0x40797000, 0x40798000},
		{0x4079b000, 0x4079d000},
		{0x415c3000, 0x415c4000},
		{0x41605000, 0x41606000},
		{0x41a04000, 0x41a06000},
		{0x41a4a000, 0x41a4f000},
		{0x41a50000, 0x41a53000},
		{0x41a54000, 0x41a56000},
		{0x41a60000, 0x41a61000},
		{0x41b4a000, 0x41b4c000},
		{0x41b50000, 0x41b56000},
		{0x41cea000, 0x41cec000},
		{0x41d39000, 0x41d3e000},
		{0x41d3f000, 0x41d43000},
		{0x41d45000, 0x41d47000},
		{0x41d50000, 0x41d53000},
		{0x41e74000, 0x41e76000},
		{0x41e79000, 0x41e7f000},
		{0x421fc000, 0x421fe000},
		{0x42203000, 0x42207000},
		{0x4226f000, 0x42270000},
		{0x422b5000, 0x422b7000},
		{0x422cb000, 0x422ce000},
		{0x42385000, 0x42387000},
		{0x4238e000, 0x42390000},
		{0x42393000, 0x42395000},
		{0x42397000, 0x42398000},
		{0x42399000, 0x4239b000},
		{0x423a4000, 0x423a8000},
		{0x425dd000, 0x425de000},
		{0x425e3000, 0x425e6000},
		{0x42633000, 0x42637000},
		{0x4272f000, 0x42730000},
		{0x42c3b000, 0x42c3c000},
		{0x43b3d000, 0x43b3e000},
		{0x43b4c000, 0x43b4e000},
		{0x43baa000, 0x43bab000},
		{0x43d00000, 0x43d01000},
		{0x43d08000, 0x43d09000},
		{0x43d10000, 0x43d20000},
		{0x43d21000, 0x43d23000},
		{0x43d26000, 0x43d6f000},
		{0x43d73000, 0x43d78000},
		{0x43d7c000, 0x43d81000},
		{0x43d85000, 0x43d8a000},
		{0x43d8f000, 0x43d90000},
		{0x43ea0000, 0x43ea1000},
		{0x43ea8000, 0x43ea9000},
		{0x43eb0000, 0x43ec0000},
		{0x43ec1000, 0x43ec3000},
		{0x43ec6000, 0x43f0f000},
		{0x43f13000, 0x43f18000},
		{0x43f1c000, 0x43f21000},
		{0x43f25000, 0x43f2a000},
		{0x43f2e000, 0x43f30000},
		{0x444f9000, 0x4450f000},
		{0x44510000, 0x44525000},
		{0x44526000, 0x44528000},
		{0x44529000, 0x4452a000},
		{0x4452b000, 0x4452c000},
		{0x4452d000, 0x4452e000},
		{0x4452f000, 0x44530000},
		{0x44531000, 0x44532000},
		{0x44533000, 0x44535000},
		{0x44537000, 0x44542000},
		{0x44543000, 0x44547000},
		{0x44548000, 0x4454a000},
		{0x4454b000, 0x44561000},
		{0x44562000, 0x44565000},
		{0x44566000, 0x44567000},
		{0x445f8000, 0x44602000},
		{0xd001d000, 0xd0021000},
	}};
	// Sound, input sampling, SPURS, locks and the RSX handshake stay live during rewind.
	inline constexpr std::array<checkpoint_span, 34> checkpoint_exclusions{{
		{0x4000d010, 0x4000d1f0},
		{0x40011a00, 0x40011cc0},
		{0x4001ad50, 0x4001b390},
		{0x4002d560, 0x4002d7a0},
		{rsx_handshake, rsx_handshake + 4},
		{0x10099f38, 0x10099f6c},
		{0x10752b80, 0x10754b80},
		{lwmutexes[0], lwmutexes[0] + lwmutex_bytes},
		{lwmutexes[1], lwmutexes[1] + lwmutex_bytes},
		{lwmutexes[2], lwmutexes[2] + lwmutex_bytes},
		{lwmutexes[3], lwmutexes[3] + lwmutex_bytes},
		{lwmutexes[4], lwmutexes[4] + lwmutex_bytes},
		{lwmutexes[5], lwmutexes[5] + lwmutex_bytes},
		{lwmutexes[6], lwmutexes[6] + lwmutex_bytes},
		{lwmutexes[7], lwmutexes[7] + lwmutex_bytes},
		{lwmutexes[8], lwmutexes[8] + lwmutex_bytes},
		{lwmutexes[9], lwmutexes[9] + lwmutex_bytes},
		{lwmutexes[10], lwmutexes[10] + lwmutex_bytes},
		{lwmutexes[11], lwmutexes[11] + lwmutex_bytes},
		{lwmutexes[12], lwmutexes[12] + lwmutex_bytes},
		{lwmutexes[13], lwmutexes[13] + lwmutex_bytes},
		{lwmutexes[14], lwmutexes[14] + lwmutex_bytes},
		{0x104cb5c8, 0x104cb5e0},
		{0x4078aec0, 0x4078b000},
		{0x4000d1f0, 0x4000e000},
		{0x400119c0, 0x40011a00},
		{0x40011cc0, 0x40012000},
		{0x4001a8a0, 0x4001abc0},
		{0x4001b390, 0x4001c000},
		{0x4002d4e8, 0x4002d560},
		{0x4002d7a0, 0x4002e000},
		{0x10752000, 0x10752034},
		{0x4000a7d4, 0x4000b000},
		{0x106d4608, 0x106d4610},
	}};
	// libgcm's data segment is denied too; it moves with the firmware load order, so the session reads it from the loaded
	// module.
	inline constexpr std::array<checkpoint_span, 3> undo_deny{{
		{0x50300000, 0x50301000},
		{0x50000000, 0x60000000},
		{0x40000000, 0x40100000},
	}};
	inline constexpr std::array<checkpoint_span, 4> checkpoint_io_allowed{{
		{0x40500000, 0x42c3c000},
		{0x42cc1000, 0x4313c000},
		{0x431c1000, 0x4363c000},
		{0x436c1000, 0x45c00000},
	}};
	// Every rewind leaves these bytes live. The graphics worker can still follow the links in its queue.
	inline constexpr std::array<checkpoint_span, 8> write_exclusions{{
		{input_ring - 4, input_counter},
		{0x1062474c, 0x10624750},
		{0x106d4554, 0x106d4608},
		{geometry_manager, 0x10749948},
		{0x107520b0, 0x107520e0},
		{0x107521d4, 0x107521e0},
		{0x40011700, 0x400119c0},
		{0x4002d320, 0x4002d4e8},
	}};
} // namespace pbd::game_address
