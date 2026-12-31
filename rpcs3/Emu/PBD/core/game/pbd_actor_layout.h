#pragma once

#include <array>
#include <cstdint>

// The layout of a fighter's actor, of the moveset (a loaded COM image) its moves run from, and of the move and cancel
// records in a moveset. Each value is a byte offset into its object. A field is a big-endian word unless its comment
// gives another width. The body signatures named in comments are in pbd::replay_memory.
namespace pbd::actor_field
{
	using u32 = std::uint32_t;

	// Where the fighter stands: the base position, its facing (s16) and yaw (float), and the previous frame's x and z.
	// Both copies include animation displacement during ordinary play.
	inline constexpr u32 base_x = 0x0, base_y = 0x4, base_z = 0x8, base_facing = 0xe;
	inline constexpr u32 previous_x = 0x14, previous_z = 0x1c, base_yaw = 0x20;
	// The world position the title's position recovery reads, with its yaw (float) and facing (s16).
	inline constexpr u32 yaw = 0x74, facing = 0x7a, world_x = 0x760, world_z = 0x768;

	// u16, 0 or 1.
	inline constexpr u32 side = 0x12;
	// u16, the controller port that drives the fighter.
	inline constexpr u32 port = 0x3c;
	// u16, the COM style.
	inline constexpr u32 style = 0x3e;
	// The fighter (u16) and the row of the character pick table it was loaded from (u16). A row names fighter and
	// costume, so two picks can share a COM style and still differ here.
	inline constexpr u32 fighter = 0x40;
	inline constexpr u32 row = 0x42;
	// Zero in ordinary play; frame data reads no contact, cancel or recovery while it is set.
	inline constexpr u32 state = 0x48;

	// The fighter's own moveset.
	inline constexpr u32 moveset = 0x50;
	// Two more moveset words, which the actor initializer starts equal to moveset.
	inline constexpr std::array<u32, 2> moveset_slots = {0x54, 0x58};
	// The moveset the current move comes from. The actor initializer starts it equal to moveset; the move code switches
	// it later, as when a grab runs the fighter in the opponent's moves.
	inline constexpr u32 move_moveset = 0xbc;
	inline constexpr u32 opponent = 0x5c;
	// A link between the two actors that each writes to the other.
	inline constexpr u32 interaction = 0x60;
	// The partner's reaction cursor is written through this link.
	inline constexpr u32 partner = 0x64;

	// Two s16: the rounds the fighter has won, then a round marker from -1 to 2.
	inline constexpr u32 result = 0x90;

	// The move record the fighter runs (move_field) and the frame it has reached in it (u16).
	inline constexpr u32 move = 0xc4;
	inline constexpr u32 frame = 0x96;
	// u16, the way the frame runs; frame data counts frames only while it is 1.
	inline constexpr u32 frame_direction = 0x146;
	// A second move-table entry, the one the movement capture and the rest learner follow.
	inline constexpr u32 move_entry = 0xc0;
	// The move the resolver queued (a block or hit reaction, or the target of a cancel), its execution cursor (u16) and
	// its class word (u16), which is its adjusted entry parameter and which the commit copies to move_class.
	inline constexpr u32 queued_move = 0x320, queued_cursor = 0x30e, queued_class = 0x310;
	// u16, the class word of the move the fighter runs.
	inline constexpr u32 move_class = 0x15a;
	// u16 each, the running move's cancel target and the queued cancel's, and u8, how the move was queued.
	inline constexpr u32 move_target = 0x158, queued_target = 0x314, queue_route = 0x191;
	// The speed of the move's animation.
	inline constexpr u32 animation_speed = 0xd4;
	// Pointers into a loaded COM image that the move code leaves behind and the next game starts on. The move code sets
	// the first three again, but reads the second before that.
	inline constexpr std::array<u32, 6> move_records = {move_entry, move, queued_move, 0x7e4, 0x818, 0x81c};

	// The live state flags, guard bits among them, and the copy the stance update reloads them from.
	inline constexpr u32 live_flags = 0xcc, kept_flags = 0xd0;
	// u16, the level a contact check blocked or let through, read from the attacker; a move property can change it
	// part-way through the move.
	inline constexpr u32 contact_level = 0x150;
	// u16, the guard the contact check reads, which the game derives from live_flags every frame.
	inline constexpr u32 contact_guard = 0x152;
	// u8, set by a move property part-way through a reaction and cleared when the next move starts: while it is set the
	// game gives the fighter a guard on every frame its stick is held back or down.
	inline constexpr u32 reaction_guard = 0x199;
	// u8 each: the break the open throw escape asks for, whether the latched input matched it, and the break input the
	// latch took.
	inline constexpr u32 escape_wanted = 0x192, escape_matched = 0x193, escape_latch = 0x204;

	// The quantized transform terms (stored by planar_x and planar_z) and their float sum (transform_sum).
	inline constexpr u32 planar = 0xe0;
	inline constexpr u32 transform_sum = 0x12c;
	// u16, the round's random value, read at the round intro.
	inline constexpr u32 round_random = 0x176;
	// The descriptor code (descriptor_code) and the descriptor deltas (descriptor_delta_store).
	inline constexpr u32 descriptor_code = 0x17a;
	inline constexpr u32 descriptor_deltas = 0x2b8;
	// s16, how many of the eight words from 0xf8 on name a hit that the running move has made. The game stops at seven.
	inline constexpr u32 hit_list_count = 0x17c, hit_list_last = 7;
	// u8, set on accepted contact (0x17eb0), tested on the last active cursor before the whiff pulse (0x17d20).
	inline constexpr u32 attack_contact = 0x188;
	// u16, a countdown the per-frame state records.
	inline constexpr u32 countdown = 0x2d6;
	// u16, the input lock's count.
	inline constexpr u32 input_lock = 0x2d4;
	// A reaction cursor in the opponent's COM bank (reaction_advance moves it). The actor initializer clears the cursor's
	// run head and length but not the cursor itself.
	inline constexpr u32 reaction_cursor = 0x2bc;
	// The reaction entry the actor hands to its partner actor.
	inline constexpr u32 reaction_entry = 0x300;
	// Float motion steps (stored by target_motion and reaction_motion).
	inline constexpr u32 motion_step = 0x2f8;
	// The accepted reaction code, kept for repeated-reaction handling (last_reaction_update).
	inline constexpr u32 last_reaction_code = 0x308;
	// The conditions of COM commands 0x11e and 0x22, kept after the commands are evaluated (reaction_conditions_update).
	inline constexpr u32 reaction_command_11e = 0x318;
	inline constexpr u32 reaction_command_22 = 0x31a;
	// The result word of the returned command group, an inline record member included (reaction_result_store).
	inline constexpr u32 reaction_result = 0x324;
	// A signed reaction-record term is converted to float; blend mode 3 remembers the current weight.
	inline constexpr u32 reaction_scalar = 0x2ec;
	inline constexpr u32 previous_blend_weight = 0x804;

	// u8, 0 when a human drives the fighter. The left actor's byte names the side Practice's player controls; side 1
	// keeps 1 in the bytes after it.
	inline constexpr u32 controller = 0x1c0;
	// u8, the side each battle update derives from the two fighters' screen_x, which the next frame's input reads.
	inline constexpr u32 input_side = 0x1c2;
	// u8, the byte after input_side, which the side diagnostics report as the fighter standing on the right.
	inline constexpr u32 on_right = 0x1c3;
	// u8, which way the input step turns the stick.
	inline constexpr u32 input_facing = 0x1c4;
	// s32, the fighter's projected screen X.
	inline constexpr u32 screen_x = 0x6c8;
	// 16.16 life; the input step zeroes held and pressed while it is 0. Damage processing remembers the prior life
	// before changing it.
	inline constexpr u32 life = 0x6ac, prior_life = 0x6b4;
	// u16, the buttons.
	inline constexpr u32 buttons = 0x6ba;
	// u16, 1 << the held direction's numpad digit, and u16, 1 << the digit it changed to, or 1 or 0x20.
	inline constexpr u32 direction_held = 0x6bc, direction_changed = 0x6be;
	inline constexpr u32 previous_held = 0x6c4;

	// The bone transforms keep four segments before the collision spheres.
	// u8, how many of the segments are in use.
	inline constexpr u32 bone_count = 0x197;
	inline constexpr u32 bone_segments = 0x328;
	inline constexpr u32 bone_segment_count = 4;
	inline constexpr u32 bone_segment_bytes = 0x18;
	// Contact geometry and a sphere index (hit_contact_output); a new game clears only the two slot flags
	// (hit_contacts_initialize).
	inline constexpr u32 hit_contacts = 0x530;
	inline constexpr u32 hit_contact_bytes = 0x50;
	inline constexpr u32 hit_contact_end_offset = 0x10;
	inline constexpr u32 hit_contact_delta_offset = 0x20;
	inline constexpr u32 hit_contact_sphere_offset = 0x38;
	inline constexpr u32 hurt_sphere_count = 14;
	// Both contacts name the actor as their owner; the selected contact is one of them, the first after the actor
	// initializer.
	inline constexpr u32 selected_contact = 0x5d0;
	// The segment helpers keep their end-minus-start vector and the last copied vector.
	inline constexpr u32 segment_delta = 0x688;
	inline constexpr u32 copied_segment_delta = 0x694;

	// Six clip slots. The first two words of slot i hold pair clip_slot_pairs[i] of the loaded COM image's pair list
	// (moveset_field::clip_pairs), which the loader fills in. The rest of a slot is its time and its flags.
	inline constexpr u32 clip_slots = 0x828;
	inline constexpr u32 clip_slot_bytes = 0x14;
	inline constexpr std::array<u32, 6> clip_slot_pairs = {2, 1, 1, 3, 4, 5};
	// The actor's word of the side-flag table (replay_memory::side_flags + 4 * side); the match initializer sets it
	// again.
	inline constexpr u32 side_flag = 0x8a0;
	// The load descriptor installs the fighter's model object here before the match initializer, whose kind-2 path reads
	// through it.
	inline constexpr u32 model = 0x8a4;
	// Words a mode extension sets; a VS game start holds 0 in both.
	inline constexpr std::array<u32, 2> mode_extension = {0x8a8, 0x8ac};
	// The bone-root object; its pool address differs between a live set and a fresh boot, so the frame check skips this
	// word.
	inline constexpr u32 bone_root = 0x8c0;
} // namespace pbd::actor_field

// A moveset as the loader leaves it: relocated, every reference an absolute guest address. The loader publishes section
// starts, counts and the next section's start in the header.
namespace pbd::moveset_field
{
	using u32 = std::uint32_t;

	// The header's version word and its magic, "COM" and a zero byte.
	inline constexpr u32 version = 0x0, magic = 0x4;
	inline constexpr u32 version_value = 0x100, magic_value = 0x434f4d00;
	// The moves that targets from 0x8000 on stand for, one word each.
	inline constexpr u32 aliases = 0xac, alias_count = 0x30;
	// The directory before the payload holds the (start, count) pairs of the records, the groups and the samples.
	inline constexpr u32 records_catalog = 0x188, groups_catalog = 0x198, samples_catalog = 0x1a8;
	// The size of a record, a group and a sample, and where a record and a group keep their result word.
	inline constexpr u32 record_bytes = 0x50, record_result = 16;
	inline constexpr u32 group_bytes = 12, group_result = 8;
	inline constexpr u32 sample_bytes = 2;
	// The requirement lists (u16 id, u16 parameter), the cancels' extra words and the moves' properties, each with its
	// count.
	inline constexpr u32 requirements = 0x190, extras = 0x1c0, properties = 0x1c8;
	inline constexpr u32 requirement_bytes = 4;
	// The cancel table and the group cancel table (cancel_field records), each with its count.
	inline constexpr u32 cancels = 0x1b0, group_cancels = 0x1b8;
	// The move table (move_field records) and its count.
	inline constexpr u32 moves = 0x1e0, move_count = 0x1e4;
	// The input sequences, 8 bytes each.
	inline constexpr u32 sequences = 0x1f0;
	// The move list's commands, each table with its count: the command an id stands for (u16), the commands
	// (list_command_field) and the input samples of their demonstrations, three u16 each.
	inline constexpr u32 command_ids = 0x200, commands = 0x208, command_samples = 0x210;
	inline constexpr u32 command_sample_bytes = 6;
	// The move list: the rows (list_row_field) that name the moves and their commands, and the row count.
	inline constexpr u32 move_list = 0x218, move_list_count = 0x21c;
	// Six (A, B) word pairs naming the image's clips: A in the image, B in the motion archive (the loader sets the B
	// words at every load).
	inline constexpr u32 clip_pairs = 0x240, clip_pair_count = 6;
	// Where the payload starts, after the header.
	inline constexpr u32 payload = 0x274;
} // namespace pbd::moveset_field

// One entry of a moveset's move table.
namespace pbd::move_field
{
	using u32 = std::uint32_t;

	inline constexpr u32 bytes = 0x4c;
	// The address of the move's name.
	inline constexpr u32 name = 0x0;
	// The move's state flags and its hit level.
	inline constexpr u32 flags = 0x0c, hit_level = 0x10;
	// The move's first cancel.
	inline constexpr u32 cancels = 0x14;
	// u16, the move's length in frames.
	inline constexpr u32 length = 0x24;
	// u16 each, the landing pair that splits launches from knockdowns.
	inline constexpr u32 landing = 0x28, landed = 0x2a;
	// The move's first property (property_field).
	inline constexpr u32 properties = 0x30;
	// u16 each, the attack window's first and last frames, inclusive.
	inline constexpr u32 attack_first = 0x44, attack_last = 0x46;
} // namespace pbd::move_field

// One cancel: a way out of a move into a target, open over a window of the move's frames.
namespace pbd::cancel_field
{
	using u32 = std::uint32_t;

	inline constexpr u32 bytes = 0x18;
	// u16, the direction half of the input, or a code that steers the cancel scan; then u16, the button half.
	inline constexpr u32 direction = 0x00, buttons = 0x02;
	// The address of the cancel's requirement list.
	inline constexpr u32 requirements = 0x04;
	// u16, the move the cancel leads to (an alias from 0x8000 on), or a group jump's group index.
	inline constexpr u32 target = 0x08;
	// The address of the cancel's extra word.
	inline constexpr u32 extra = 0x0c;
	// u16 frames, tested inclusively.
	inline constexpr u32 first = 0x10, last = 0x12;
	// u16, the frame from which the target commits.
	inline constexpr u32 start = 0x14;
	// u16 option bits (pbd::move_data).
	inline constexpr u32 option = 0x16;
} // namespace pbd::cancel_field

// One property: something the move does on one of its frames.
namespace pbd::property_field
{
	using u32 = std::uint32_t;

	inline constexpr u32 bytes = 8;
	// u16, the frame, and u16, what it does; then its value.
	inline constexpr u32 frame = 0x0, id = 0x2, value = 0x4;
} // namespace pbd::property_field

// One row of the move list.
namespace pbd::list_row_field
{
	using u32 = std::uint32_t;

	inline constexpr u32 bytes = 60;
	// The addresses of the move's name and of its command as the list writes it.
	inline constexpr u32 name = 4, notation = 16;
	// u16 each: the row's first command (0xffff for a title above the rows after it), how many commands follow it, and two
	// words the demonstration reads.
	inline constexpr u32 command = 44, variants = 46, conditions = 54, execution = 56;
} // namespace pbd::list_row_field

// One command of the move list, which its demonstration plays.
namespace pbd::list_command_field
{
	using u32 = std::uint32_t;

	inline constexpr u32 bytes = 20;
	// Three words, u16 kind and u16 sample count, and the address of the samples.
	inline constexpr u32 header = 0, kind = 12, sample_count = 14, samples = 16;
} // namespace pbd::list_command_field
