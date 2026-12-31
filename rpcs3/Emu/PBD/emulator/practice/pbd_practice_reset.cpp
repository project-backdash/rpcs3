#include "stdafx.h"
#include "pbd_practice_reset_internal.h"
#include "Emu/PBD/emulator/game/pbd_guest_call.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/util/pbd_bytes.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "Emu/PBD/emulator/practice/pbd_practice_native.h"
#include "Emu/PBD/emulator/practice/pbd_practice_position.h"
#include "Emu/Cell/PPUThread.h"

#include <atomic>
#include <bit>
#include <cmath>
#include <string_view>

LOG_CHANNEL(pbd_reset_log, "PBD restart");

namespace pbd::game_lifecycle
{
	using namespace detail;
	namespace detail
	{
		thread_local reset_progress current_reset;

		struct reset_scope
		{
			explicit reset_scope(const practice_reset& command, const collision_view* collision = nullptr)
			{
				current_reset = {.command = &command, .collision = collision};
			}
			~reset_scope()
			{
				current_reset.command = nullptr;
				current_reset.collision = nullptr;
			}
		};

		// The words at and before each guarded reset phase, by digest (pbd::code_digest), read from the phase down.
		constexpr code_digest::digest reset_phase_words = code_digest::parse("f1ee7eb9bb6f10f3442c65d48523522bfb178844dee815c245256a6e880478e8");
		constexpr code_digest::digest wall_phase_words = code_digest::parse("9d95fc899a48f080f16064fd7c58e34771d4c3f6008155dc5badd07414779362");
		bool same_scope(const scope& lifetime) noexcept
		{
			return lifetime.emulation_generation && lifetime.stage_generation && lifetime.pair_generation &&
			       lifetime.stage != ~0u && lifetime.characters[0] != ~0u && lifetime.characters[1] != ~0u &&
			       lifetime == observe_scope(lifetime.stage_generation, lifetime.pair_generation);
		}
		bool coordinate_valid(u32 bits) noexcept
		{
			// Placement coordinates are 32-bit floats. Keep the exact float bits in the token, but validate their numeric value.
			const float coordinate = std::bit_cast<float>(bits);
			return std::isfinite(coordinate) && std::abs(coordinate) <= 7000000.f;
		}
		bool read_position(u32 actor, actor_placement& out) noexcept
		{
			using pbd::guest_memory::word;
			// The title's position recovery uses this world-position pair. The base and previous-frame copies include animation
			// displacement during ordinary play, so requiring all three to agree would reject a valid Remember or reset.
			const u32 x = word(actor + actor_field::world_x), y = word(actor + actor_field::base_y), z = word(actor + actor_field::world_z),
					  yaw = word(actor + actor_field::yaw);
			be_t<s16> facing{};
			if (!pbd::guest_memory::access(actor + actor_field::facing, &facing, sizeof(facing), false) ||
				!std::isfinite(std::bit_cast<float>(yaw)))
				return false;
			// The recovery radius bounds corrupt values; it does not describe a stage's wall geometry.
			if (!coordinate_valid(x) || !coordinate_valid(y) || !coordinate_valid(z))
				return false;
			out = {static_cast<s32>(x), static_cast<s32>(y), static_cast<s32>(z), s16{facing}, yaw};
			return true;
		}
		bool placement_replicas_match(u32 actor, const actor_placement& position) noexcept
		{
			using pbd::guest_memory::word;
			return word(actor + actor_field::base_x) == static_cast<u32>(position.x) &&
			       word(actor + actor_field::previous_x) == static_cast<u32>(position.x) &&
			       word(actor + actor_field::base_z) == static_cast<u32>(position.z) &&
			       word(actor + actor_field::previous_z) == static_cast<u32>(position.z) &&
			       word(actor + actor_field::base_yaw) == position.yaw_bits &&
			       pbd::guest_memory::halfword(actor + actor_field::base_facing) == static_cast<u16>(position.facing);
		}
		std::array<u32, 2> actors() noexcept
		{
			const auto owner = pbd::practice::native::inspect(false);
			return owner.practice ? std::array<u32, 2>{game_address::actor(0), game_address::actor(1)} : std::array<u32, 2>{};
		}
		bool token_matches(const placement_token& token, const scope& lifetime) noexcept
		{
			if (token.lifetime != lifetime || token.actors != actors())
				return false;
			for (const auto& position : token.positions)
				if (!std::isfinite(std::bit_cast<float>(position.yaw_bits)) ||
					!coordinate_valid(static_cast<u32>(position.x)) || !coordinate_valid(static_cast<u32>(position.y)) ||
					!coordinate_valid(static_cast<u32>(position.z)))
					return false;
			return true;
		}
		std::optional<std::array<actor_placement, 2>> read_centre_pair() noexcept
		{
			// Validate precisely the four guest words used below. Reject unmapped memory and other layouts.
			if (!pbd::guest_code::body_matches(centre_placement, 0x178, "13a1f2f9a06fd0bf5b46db2df855e897517f5331ee0f63d83e6ef73e1b69edd7"))
				return {};
			const auto& addresses = game_address::centre_placement_constants;
			constexpr auto expected = code_digest::parse("60dab090b8e7b4b3cad92e960e2ee33891a04427923678cd93f80bfd6a13fe1b");
			std::array<u32, 4> values{};
			std::array<std::uint8_t, 16> bytes{};
			for (std::size_t i = 0; i < values.size(); ++i)
			{
				if (!pbd::guest_memory::read(addresses[i], values[i]))
					return {};
				pbd::bytes::put_be32(bytes.data() + 4 * i, values[i]);
			}
			if (!code_digest::matches(bytes, expected))
				return {};
			const s32 level = std::bit_cast<s32>(values[2]);
			const float quarter_turn = std::bit_cast<float>(values[3]) * .5f;
			return std::array{
				actor_placement{std::bit_cast<s32>(values[0]), level, level, 0x4000, std::bit_cast<u32>(quarter_turn)},
				actor_placement{std::bit_cast<s32>(values[1]), level, level, -0x4000, std::bit_cast<u32>(-quarter_turn)}};
		}

		bool centre_basis_matches() noexcept
		{
			return read_centre_pair().has_value();
		}
		bool wall_target(placement target) noexcept
		{
			return target >= placement::left_wall && target <= placement::background_wall;
		}
		// The guarded reset phases: reached by the owner inside this full reset, straight after the call each one follows
		// (actor initialization for reset_phase, the first pose pass for wall_phase), with the native code still in place.
		bool at_phase(const ppu_thread& ppu, u32 phase) noexcept
		{
			const bool wall = phase == wall_phase;
			return pbd::practice::native::in_native_call() && ppu.id == pbd::supported_game::main_ppu_id && ppu.gpr[2] == pbd::supported_game::toc &&
			       ppu.lr == phase && ppu.gpr[26] == full_reset_kind && same_scope(current_reset.command->lifetime) &&
			       pbd::guest_code::matches({phase, phase - 4, phase - 8, phase - 12}, wall ? wall_phase_words : reset_phase_words);
		}
		// Before the full reset, Restart invokes the title's routine at own_table_entry, which returns the move table loaded for
		// the fighter's port, then the routine at own_table_bind, which binds the fighter to that table and its animation banks.
		// The full reset only rebinds from the table the fighter already holds, so without this step a fighter would restart
		// on whatever table and banks it held when the chord was pressed (during a throw, a knockdown or a style change). For
		// a fighter already on its own table every write stores the value already there.
		bool own_tables_qualified()
		{
			// One digest covers own_table_banks and own_table_bind, which follows it and ends by running it (0x94 + 0x64 bytes).
			constexpr u32 slots = game_address::own_table_toc_slots;
			return pbd::guest_code::matches({slots, slots + 4, slots + 8, slots + 12},
					   code_digest::parse("53a1bd5416e1fe2fb324178e527ef2123621ee50b007b98878b6a32f972b5cb0")) &&
			       pbd::guest_code::body_matches(own_table_entry, 0x20, "f6341edf08d10f03aeb59e5ecf87279c57c74de12bbc13c570429332b3bd2fe0") &&
			       pbd::guest_code::body_matches(own_table_banks, 0xf8, "667a21a289ba8a43fcf863852830a9e49f370519cfafaf4b732805ff87e05c65");
		}
		// Restoring the saved stack slice is insufficient if the guest exceeded it or changed the caller's control state.
		static bool caller_intact(const pbd::guest_call::result& call) noexcept
		{
			const std::string_view reason = call.refusal ? call.refusal : "";
			return call.thread_restored && reason != "guest_call_stack_exceeded" && reason != "guest_call_control_state_changed";
		}

		bool bind_own_tables(ppu_thread& ppu, receipt& out)
		{
			for (const u32 actor : {game_address::actor(0), game_address::actor(1)})
			{
				const auto loaded = pbd::guest_call::call(ppu, own_table_entry, {actor});
				if (!caller_intact(loaded))
					out.attempted = true;
				const u32 table = loaded.r3;
				std::array<u8, 0x270> header{};
				if (!loaded.done() || !table || (table & 3) || !pbd::guest_memory::access(table, header.data(), header.size(), false) ||
					!pbd::guest_call::call(ppu, own_table_bind, {actor, table}, [&]
						{
							// The stack and history have been saved. From here even the first bind can be partial.
							out.attempted = true;
							return true;
						}).done() ||
					pbd::guest_memory::word(actor + actor_field::moveset) != table ||
					pbd::guest_memory::word(actor + actor_field::moveset_slots[0]) != table ||
					pbd::guest_memory::word(actor + actor_field::move_moveset) != table)
					return false;
			}
			return true;
		}
		// Writes a pair into every native placement replica and reads each fighter back exactly; written receives what was
		// observed. Health, inputs, timers, RNG and animation state stay those of the full reset: the token holds placement only.
		bool write_pair(const placement_token& destination, std::array<actor_placement, 2>& written) noexcept
		{
			if (destination.actors != std::array<u32, 2>{game_address::actor(0), game_address::actor(1)})
				return false;
			constexpr std::array<u32, 10> offsets{actor_field::base_x, actor_field::base_y, actor_field::base_z, actor_field::previous_x,
				actor_field::previous_z, actor_field::base_yaw, actor_field::yaw, actor_field::world_x, actor_field::world_z,
				actor_field::base_facing};
			for (const u32 actor : destination.actors)
			{
				for (const u32 offset : offsets)
					if (!vm::check_addr(actor + offset, vm::page_readable | vm::page_writable, offset == actor_field::base_facing ? 2 : 4))
						return false;
				if (!vm::check_addr(actor + actor_field::facing, vm::page_readable | vm::page_writable, 2))
					return false;
			}
			for (u32 side = 0; side < 2; ++side)
			{
				const auto& position = destination.positions[side];
				const u32 actor = destination.actors[side];
				for (const u32 offset : {actor_field::base_x, actor_field::previous_x, actor_field::world_x})
					vm::write32(actor + offset, static_cast<u32>(position.x));
				for (const u32 offset : {actor_field::base_z, actor_field::previous_z, actor_field::world_z})
					vm::write32(actor + offset, static_cast<u32>(position.z));
				vm::write32(actor + actor_field::base_y, 0);
				vm::write16(actor + actor_field::base_facing, static_cast<u16>(position.facing));
				vm::write16(actor + actor_field::facing, static_cast<u16>(position.facing));
				vm::write32(actor + actor_field::base_yaw, position.yaw_bits);
				vm::write32(actor + actor_field::yaw, position.yaw_bits);
				actor_placement observed;
				if (!read_position(actor, observed) || !placement_replicas_match(actor, observed) ||
					observed.x != position.x || observed.y != 0 || observed.z != position.z ||
					observed.facing != position.facing || observed.yaw_bits != position.yaw_bits)
					return false;
				written[side] = observed;
			}
			return true;
		}
		// Nothing was changed, and a throw's end or a resumed game can clear the refusal: the request may wait for that.
		bool refuse_for_now(receipt& out, const char* reason) noexcept
		{
			out.reason = reason;
			out.may_clear = true;
			return false;
		}
		// Waiting cannot clear this one.
		bool refuse_for_good(receipt& out, const char* reason) noexcept
		{
			out.reason = reason;
			out.may_clear = false;
			return false;
		}
		bool check_reset(ppu_thread& ppu, const practice_reset& command, receipt& out, pbd::practice::native::owner_view& owner)
		{
			if (!command.request_id)
				return refuse_for_good(out, "missing_request");
			if (!boundary_ready(ppu))
				return refuse_for_now(out, "native_boundary_unavailable");
			if (!same_scope(command.lifetime))
				return refuse_for_good(out, "stale_scope");
			owner = pbd::practice::native::inspect(false);
			if (!owner.practice || owner.pause_acknowledged)
				return refuse_for_now(out, "native_pause_owned");
			if (command.target != placement::native_start && command.target != placement::remembered &&
				command.target != placement::centre && command.target != placement::random && !wall_target(command.target))
				return refuse_for_good(out, "placement_unqualified");
			return true;
		}

		bool resolve_reset(const practice_reset& command, practice_reset& resolved, std::optional<collision_view>& collision, receipt& out)
		{
			if (wall_target(command.target) || command.target == placement::random)
			{
				collision = read_collision(command.lifetime, nullptr, command.target == placement::random);
				if (!collision)
					return refuse_for_now(out, "wall_geometry_unavailable");
				if (command.target == placement::random)
				{
					if (!centre_basis_matches())
						return refuse_for_now(out, "centre_basis_unavailable");
					resolved.remembered = pbd::practice::random_destination(collision->geometry, command, actors(), &out);
					if (!resolved.remembered)
						return false;
				}
				else if (!pbd::practice::walls::place(collision->geometry, wall_position(command.target),
							 wall_menu_clearance, wall_pair_separation))
					return refuse_for_now(out, "wall_geometry_unavailable");
			}
			if (command.target == placement::centre && !centre_basis_matches())
				return refuse_for_now(out, "centre_basis_unavailable");
			if (command.target == placement::remembered && (!command.remembered || !token_matches(*command.remembered, command.lifetime)))
				return refuse_for_good(out, "stale_placement");
			return true;
		}

		bool qualify_reset_body(const practice_reset& command, const pbd::practice::native::owner_view& owner, receipt& out)
		{
			// The game's practice-mode setup sets pose one. Accept that pose and pose zero, but neither proves the fighter is neutral.
			// Other configured poses are not accepted as a fresh-neutral Restart.
			if (pbd::guest_memory::word(owner.practice + 0x74) > 1 ||
				pbd::guest_memory::word(owner.practice + 0x3ec) != 0 || pbd::guest_memory::word(owner.practice + 0x3f0) != 0)
				return refuse_for_now(out, "pose_or_demo_active");
			if (!pbd::guest_code::body_matches(pbd::replay_memory::match_initialize_body) ||
				!pbd::guest_code::body_matches(statistics_clear, 0x3c, "76db74fc8b90658d3d0952c0620dec0d1bad13b284ef6c3461712400778c6494") ||
				!pbd::guest_code::matches({reset_phase, reset_phase - 4, reset_phase - 8, reset_phase - 12}, reset_phase_words) ||
				!own_tables_qualified())
				return refuse_for_good(out, "native_body_mismatch");
			if (wall_target(command.target) &&
				(!pbd::guest_code::matches({wall_phase, wall_phase - 4, wall_phase - 8, wall_phase - 12}, wall_phase_words) ||
					!pbd::guest_code::body_matches(pose_code[0], 0x274, "830bf5635cd36f5cbbd5ede5f52524c9d84b7778a21320f9993a28fe4ff39b57") ||
					!pbd::guest_code::body_matches(pose_code[1], 0x1be4, "55f97cddef70356a92ddfb7639684f93566d0724872a28c8e62896f32e4f8f0a") ||
					!pbd::guest_code::body_matches(pose_code[2], 0x278, "c00f1d5358b36d5a7d8fcf965ab522e1eeb7c26561d95f125bf0babb069c1db8") ||
					!pbd::guest_code::body_matches(pose_code[3], 0xc0, "91512d9d1dcbeb2fc48e2f372b3974103158791aa752ba045b74f01d6c9e9b83")))
				return refuse_for_good(out, "native_pose_body_mismatch");
			return true;
		}

		void dispatch_reset(ppu_thread& ppu, const practice_reset& command, const pbd::practice::native::owner_view& owner, const practice_reset& resolved,
			const std::optional<collision_view>& collision, receipt& out)
		{
			using game_address::practice_option::committed;
			using game_address::practice_option::saved_freestyle;
			std::array<u32, committed.size()> options{};
			for (u32 i = 0; i < options.size(); ++i)
				options[i] = pbd::guest_memory::word(owner.practice + committed[i]);
			const u32 freestyle = pbd::guest_memory::word(owner.practice + saved_freestyle);
			out.counter_before = pbd::guest_memory::word(game_address::battle_counter);
			reset_scope claim(resolved, collision ? &*collision : nullptr);
			// The title's own routine clears Practice's accumulated damage and command statistics, instead of carrying a prior
			// combo across a position restart or patching its fields. It only zeroes those counters, and the call
			// restores the thread's state either way, so a failed clear leaves the fight as it was: the reset is skipped and
			// the caller may let the player try again.
			out.statistics_attempted = true;
			const auto cleared = pbd::guest_call::call(ppu, statistics_clear, {});
			out.attempted = !caller_intact(cleared);
			out.preserved = cleared.done();
			if (!out.preserved)
			{
				refuse_for_now(out, "native_statistics_reset_failed");
				return;
			}
			out.preserved = false;
			if (!bind_own_tables(ppu, out))
			{
				out.reason = "native_own_tables_failed";
				return;
			}
			out.preserved = pbd::guest_call::call(ppu, reset_entry, {full_reset_kind}).done();
			out.placement_phase = current_reset.phase_seen && current_reset.phase_ok;
			out.applied_positions = current_reset.phase_positions;
			out.provisional_placement = current_reset.provisional_ok;
			out.phase_sides = current_reset.phase_sides;
			out.readback = out.preserved && out.placement_phase && same_scope(command.lifetime) &&
			               actors() == std::array<u32, 2>{game_address::actor(0), game_address::actor(1)};
			for (u32 i = 0; i < options.size(); ++i)
				out.readback &= pbd::guest_memory::word(owner.practice + committed[i]) == options[i];
			out.readback &= pbd::guest_memory::word(owner.practice + saved_freestyle) == freestyle;
			// The written spots were read back at the placement phase. The game's animation start can move the fighters a little
			// afterwards, so this reads where they really stand.
			for (u32 side = 0; side < 2; ++side)
				out.readback &= read_position(game_address::actor(side), out.positions[side]);
			out.counter_after = pbd::guest_memory::word(game_address::battle_counter);
			out.completed = out.preserved && out.readback;
			// Completion covers this native operation and placement only, not a fresh neutral state of the fighters.
			out.reason = out.completed ? "native_complete_neutral_unqualified" : current_reset.placement_failure ? current_reset.placement_failure :
			                                                                                                       "native_reset_failed";
			if (current_reset.placement_failure)
				pbd_reset_log.warning(
					"Restart %u placement: %s (completed %s).", command.request_id, current_reset.placement_failure, out.completed ? "true" : "false");
		}

	} // namespace detail

	bool requested() noexcept
	{
		const char* value = pbd::configuration::current().find("PBD_PRACTICE_RESET");
		return value && std::strcmp(value, "1") == 0;
	}
	bool boundary_ready(const ppu_thread& ppu) noexcept
	{
		return requested() && !pbd::practice::native::in_native_call() && ppu.id == pbd::supported_game::main_ppu_id &&
		       ppu.cia == pbd::supported_game::boundary_pc && ppu.gpr[2] == pbd::supported_game::toc && !ppu.current_function && !ppu.state.load();
	}
	scope observe_scope(u64 stage_generation, u64 pair_generation) noexcept
	{
		scope out;
		const auto owner = pbd::practice::native::inspect(false);
		if (!owner.practice)
			return out;
		out.emulation_generation = owner.generation;
		out.stage_generation = stage_generation;
		out.pair_generation = pair_generation;
		out.stage = pbd::guest_memory::word(pbd::supported_game::stage_address);
		out.characters = {pbd::guest_memory::word(game_address::selected_rows[0]), pbd::guest_memory::word(game_address::selected_rows[1])};
		return out;
	}
	bool placement_available(placement target, const scope& lifetime, const std::optional<placement_token>& remembered) noexcept
	{
		if (!requested() || !same_scope(lifetime))
			return false;
		if (target == placement::native_start)
			return true;
		if (target == placement::centre)
			return centre_basis_matches();
		if (target == placement::remembered)
			return remembered && token_matches(*remembered, lifetime);
		if (wall_target(target) || target == placement::random)
		{
			try
			{
				return wall_choice_available(target, lifetime);
			}
			catch (...)
			{
				// The choice shows as unavailable. The menu asks every frame, so only the first failure is logged.
				static std::atomic<bool> logged{false};
				if (!logged.exchange(true))
					pbd_reset_log.warning("Wall placement check failed: %s", pbd::current_exception_text());
				return false;
			}
		}
		return false;
	}
	wall_report survey_walls(const scope& lifetime) noexcept
	{
		wall_report out;
		try
		{
			if (!requested())
			{
				out.reason = "restarts_off";
				return out;
			}
			const auto collision = read_collision(lifetime, &out);
			if (collision)
				for (u32 at = 0; at < out.available.size(); ++at)
					out.available[at] = pbd::practice::walls::place(collision->geometry, static_cast<pbd::practice::walls::position>(at),
						wall_menu_clearance, wall_pair_separation)
					                        .has_value();
		}
		catch (...)
		{
			out = wall_report{};
			out.reason = "exception";
		}
		return out;
	}
	std::optional<placement_token> capture_placement(ppu_thread& ppu, const scope& lifetime) noexcept
	{
		// Remember only reads actor placement at the owned input boundary. Pending PPU flags can defer a guest
		// call, but do not invalidate this read; the repeated scope/pair check still rejects a changing arena.
		if (!requested() || pbd::practice::native::in_native_call() || ppu.id != pbd::supported_game::main_ppu_id ||
			ppu.cia != pbd::supported_game::boundary_pc || ppu.gpr[2] != pbd::supported_game::toc || !same_scope(lifetime))
			return {};
		placement_token token;
		token.lifetime = lifetime;
		token.actors = actors();
		for (u32 side = 0; side < 2; ++side)
			if (!token.actors[side] || !read_position(token.actors[side], token.positions[side]))
				return {};
		if (!same_scope(lifetime) || token.actors != actors())
			return {};
		return token;
	}
	receipt execute(ppu_thread& ppu, const practice_reset& command) noexcept
	{
		receipt out;
		out.request_id = command.request_id;
		out.stage_generation = command.lifetime.stage_generation;
		out.pair_generation = command.lifetime.pair_generation;
		try
		{
			out.observed_lifetime = observe_scope(command.lifetime.stage_generation, command.lifetime.pair_generation);
			pbd::practice::native::owner_view owner;
			if (!check_reset(ppu, command, out, owner))
				return out;
			practice_reset resolved = command;
			std::optional<collision_view> collision;
			if (!resolve_reset(command, resolved, collision, out) || !qualify_reset_body(command, owner, out))
				return out;
			dispatch_reset(ppu, command, owner, resolved, collision, out);
		}
		catch (...)
		{
			refuse_for_good(out, "native_reset_exception");
		}
		return out;
	}
} // namespace pbd::game_lifecycle
