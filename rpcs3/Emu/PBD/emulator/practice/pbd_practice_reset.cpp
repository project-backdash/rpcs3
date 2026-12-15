#include "stdafx.h"
#include "pbd_practice_reset_internal.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

LOG_CHANNEL(pbd_reset_log, "PBD restart");

namespace pbd::game_lifecycle
{
	using namespace detail;
	namespace detail
	{
		thread_local reset_progress current_reset;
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
			using pbd::practice::native::word;
			// The title's position recovery uses this world-position pair. The base and previous-frame copies include animation
			// displacement during ordinary play, so requiring all three to agree would reject a valid Remember or reset.
			const u32 x = word(actor + 0x760), y = word(actor + 4), z = word(actor + 0x768), yaw = word(actor + 0x74);
			be_t<s16> facing{};
			if (!vm::try_access(actor + 0x7a, &facing, sizeof(facing), false) ||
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
			using pbd::practice::native::word;
			return word(actor) == static_cast<u32>(position.x) && word(actor + 0x14) == static_cast<u32>(position.x) &&
			       word(actor + 8) == static_cast<u32>(position.z) && word(actor + 0x1c) == static_cast<u32>(position.z) &&
			       word(actor + 0x20) == position.yaw_bits &&
			       pbd::practice::native::halfword(actor + 0xe) == static_cast<u16>(position.facing);
		}
		std::array<u32, 2> actors() noexcept
		{
			const auto owner = pbd::practice::native::inspect(false);
			return owner.practice ? std::array<u32, 2>{0x10090040, 0x10090910} : std::array<u32, 2>{};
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
			if (!pbd::practice::native::body_matches(0x1b3a4, 0x178, "13a1f2f9a06fd0bf5b46db2df855e897517f5331ee0f63d83e6ef73e1b69edd7"))
				return {};
			constexpr std::array<u32, 4> addresses{0x468774, 0x46877c, 0x46876c, 0x468784};
			constexpr auto expected = code_digest::parse("60dab090b8e7b4b3cad92e960e2ee33891a04427923678cd93f80bfd6a13fe1b");
			std::array<u32, 4> values{};
			std::array<std::uint8_t, 16> bytes{};
			for (std::size_t i = 0; i < values.size(); ++i)
			{
				if (!pbd::guest_code::read_word(addresses[i], values[i]))
					return {};
				code_digest::put_big_endian(bytes.data() + 4 * i, values[i]);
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
		constexpr u32 own_table_entry = 0x2a92c, own_table_bind = 0x13cc8, own_table_banks = 0x13c34;
		bool own_tables_qualified()
		{
			// One digest covers own_table_banks and own_table_bind, which follows it and ends by running it (0x94 + 0x64 bytes).
			constexpr u32 entry = pbd::supported_game::toc - 0x7bdc;
			return pbd::guest_code::matches({entry, entry + 4, entry + 8, entry + 12},
					   code_digest::parse("53a1bd5416e1fe2fb324178e527ef2123621ee50b007b98878b6a32f972b5cb0")) &&
			       pbd::practice::native::body_matches(own_table_entry, 0x20, "f6341edf08d10f03aeb59e5ecf87279c57c74de12bbc13c570429332b3bd2fe0") &&
			       pbd::practice::native::body_matches(own_table_banks, 0xf8, "667a21a289ba8a43fcf863852830a9e49f370519cfafaf4b732805ff87e05c65");
		}
		bool bind_own_tables(ppu_thread& ppu)
		{
			for (const u32 actor : {0x10090040u, 0x10090910u})
			{
				u32 table = 0;
				std::array<u8, 0x270> header{};
				if (!pbd::practice::native::preserved_call(ppu, own_table_entry, actor, 0, 0, nullptr, &table) ||
					!table || (table & 3) || !vm::try_access(table, header.data(), header.size(), false) ||
					!pbd::practice::native::preserved_call(ppu, own_table_bind, actor, table) ||
					pbd::practice::native::word(actor + 0x50) != table || pbd::practice::native::word(actor + 0x54) != table ||
					pbd::practice::native::word(actor + 0xbc) != table)
					return false;
			}
			return true;
		}
		// Writes a pair into every native placement replica and reads each fighter back exactly; written receives what was
		// observed. Health, inputs, timers, RNG and animation state stay those of the full reset: the token holds placement only.
		bool write_pair(const placement_token& destination, std::array<actor_placement, 2>& written) noexcept
		{
			if (destination.actors != std::array<u32, 2>{0x10090040, 0x10090910})
				return false;
			constexpr std::array<u32, 10> offsets{0, 4, 8, 0x14, 0x1c, 0x20, 0x74, 0x760, 0x768, 0xe};
			for (const u32 actor : destination.actors)
			{
				for (const u32 offset : offsets)
					if (!vm::check_addr(actor + offset, vm::page_readable | vm::page_writable, offset == 0xe ? 2 : 4))
						return false;
				if (!vm::check_addr(actor + 0x7a, vm::page_readable | vm::page_writable, 2))
					return false;
			}
			for (u32 side = 0; side < 2; ++side)
			{
				const auto& position = destination.positions[side];
				const u32 actor = destination.actors[side];
				for (const u32 offset : {0u, 0x14u, 0x760u})
					vm::write32(actor + offset, static_cast<u32>(position.x));
				for (const u32 offset : {8u, 0x1cu, 0x768u})
					vm::write32(actor + offset, static_cast<u32>(position.z));
				vm::write32(actor + 4, 0);
				vm::write16(actor + 0xe, static_cast<u16>(position.facing));
				vm::write16(actor + 0x7a, static_cast<u16>(position.facing));
				vm::write32(actor + 0x20, position.yaw_bits);
				vm::write32(actor + 0x74, position.yaw_bits);
				actor_placement observed;
				if (!read_position(actor, observed) || !placement_replicas_match(actor, observed) ||
					observed.x != position.x || observed.y != 0 || observed.z != position.z ||
					observed.facing != position.facing || observed.yaw_bits != position.yaw_bits)
					return false;
				written[side] = observed;
			}
			return true;
		}
		bool check_reset(ppu_thread& ppu, const practice_reset& command, receipt& out, pbd::practice::native::owner_view& owner)
		{
			if (!command.request_id)
			{
				out.reason = "missing_request";
				return false;
			}
			if (!boundary_ready(ppu))
			{
				out.reason = "native_boundary_unavailable";
				return false;
			}
			if (!same_scope(command.lifetime))
			{
				out.reason = "stale_scope";
				return false;
			}
			owner = pbd::practice::native::inspect(false);
			if (!owner.practice || owner.pause_acknowledged)
			{
				out.reason = "native_pause_owned";
				return false;
			}
			if (command.target != placement::native_start && command.target != placement::remembered &&
				command.target != placement::centre && command.target != placement::random && !wall_target(command.target))
			{
				out.reason = "placement_unqualified";
				return false;
			}
			return true;
		}

		bool resolve_reset(const practice_reset& command, practice_reset& resolved, std::optional<collision_view>& collision, receipt& out)
		{
			if (wall_target(command.target) || command.target == placement::random)
			{
				collision = read_collision(command.lifetime, nullptr, command.target == placement::random);
				if (!collision)
				{
					out.reason = "wall_geometry_unavailable";
					return false;
				}
				if (command.target == placement::random)
				{
					if (!centre_basis_matches())
					{
						out.reason = "centre_basis_unavailable";
						return false;
					}
					resolved.remembered = pbd::practice::random_destination(collision->geometry, command, actors());
					if (!resolved.remembered)
					{
						out.reason = "random_position_unavailable";
						return false;
					}
				}
				else if (!pbd::practice::walls::place(collision->geometry, wall_position(command.target),
							 wall_menu_clearance, wall_pair_separation))
				{
					out.reason = "wall_geometry_unavailable";
					return false;
				}
			}
			if (command.target == placement::centre && !centre_basis_matches())
			{
				out.reason = "centre_basis_unavailable";
				return false;
			}
			if (command.target == placement::remembered && (!command.remembered || !token_matches(*command.remembered, command.lifetime)))
			{
				out.reason = "stale_placement";
				return false;
			}
			return true;
		}

		bool qualify_reset_body(const practice_reset& command, const pbd::practice::native::owner_view& owner, receipt& out)
		{
			// The game's practice-mode setup sets pose one. Accept that pose and pose zero, but neither proves the fighter is neutral.
			// Other configured poses are not accepted as a fresh-neutral Restart.
			if (pbd::practice::native::word(owner.practice + 0x74) > 1 ||
				pbd::practice::native::word(owner.practice + 0x3ec) != 0 || pbd::practice::native::word(owner.practice + 0x3f0) != 0)
			{
				out.reason = "pose_or_demo_active";
				return false;
			}
			if (!pbd::practice::native::body_matches(reset_entry, 0x1054, "b45802ad8d90b3bc1584caf64ee76b678b3ec86468682391cb0d059c61e1e2ad") ||
				!pbd::practice::native::body_matches(0x2d844, 0x3c, "76db74fc8b90658d3d0952c0620dec0d1bad13b284ef6c3461712400778c6494") ||
				!pbd::guest_code::matches({reset_phase, reset_phase - 4, reset_phase - 8, reset_phase - 12}, reset_phase_words) ||
				!own_tables_qualified())
			{
				out.reason = "native_body_mismatch";
				return false;
			}
			if (wall_target(command.target) &&
				(!pbd::guest_code::matches({wall_phase, wall_phase - 4, wall_phase - 8, wall_phase - 12}, wall_phase_words) ||
					!pbd::practice::native::body_matches(0x14c4c, 0x274, "830bf5635cd36f5cbbd5ede5f52524c9d84b7778a21320f9993a28fe4ff39b57") ||
					!pbd::practice::native::body_matches(0x28c0f0, 0x1be4, "55f97cddef70356a92ddfb7639684f93566d0724872a28c8e62896f32e4f8f0a") ||
					!pbd::practice::native::body_matches(0x28de50, 0x278, "c00f1d5358b36d5a7d8fcf965ab522e1eeb7c26561d95f125bf0babb069c1db8") ||
					!pbd::practice::native::body_matches(0x28dcd4, 0xc0, "91512d9d1dcbeb2fc48e2f372b3974103158791aa752ba045b74f01d6c9e9b83")))
			{
				out.reason = "native_pose_body_mismatch";
				return false;
			}
			return true;
		}

		void dispatch_reset(ppu_thread& ppu, const practice_reset& command, const pbd::practice::native::owner_view& owner, const practice_reset& resolved, const std::optional<collision_view>& collision, receipt& out)
		{
			constexpr std::array<u32, 8> option_offsets{0x6c, 0x70, 0x30, 0x3c, 0x14, 0x18, 0x74, 0x64};
			std::array<u32, 8> options{};
			for (u32 i = 0; i < options.size(); ++i)
				options[i] = pbd::practice::native::word(owner.practice + option_offsets[i]);
			out.counter_before = pbd::practice::native::word(0x1008f05c);
			reset_scope claim(resolved, collision ? &*collision : nullptr);
			// The title's own routine clears Practice's accumulated damage and command statistics, instead of carrying a prior
			// combo across a position restart or patching its fields. It only zeroes those counters, and preserved_call
			// restores the thread's state either way, so a failed clear leaves the fight as it was: the reset is skipped and
			// the caller may let the player try again.
			constexpr u32 statistics_clear = 0x2d844;
			out.statistics_attempted = true;
			out.preserved = pbd::practice::native::preserved_call(ppu, statistics_clear, 0, 0);
			if (!out.preserved)
			{
				out.reason = "native_statistics_reset_failed";
				return;
			}
			// From here a failure can leave the full reset part-way through, so it is reported as attempted.
			out.attempted = true;
			if (!bind_own_tables(ppu))
			{
				out.preserved = false;
				out.reason = "native_own_tables_failed";
				return;
			}
			out.preserved = pbd::practice::native::preserved_call(ppu, reset_entry, full_reset_kind, 0);
			out.placement_phase = current_reset.phase_seen && current_reset.phase_ok;
			out.applied_positions = current_reset.phase_positions;
			out.provisional_placement = current_reset.provisional_ok;
			out.phase_sides = current_reset.phase_sides;
			out.readback = out.preserved && out.placement_phase && same_scope(command.lifetime) && actors() == std::array<u32, 2>{0x10090040, 0x10090910};
			for (u32 i = 0; i < options.size(); ++i)
				out.readback &= pbd::practice::native::word(owner.practice + option_offsets[i]) == options[i];
			// The exact destination was read back at the placement phase. Native animation/controller initialization can
			// subsequently displace its canonical samples; keep those real samples instead of inventing motionless actors.
			for (u32 side = 0; side < 2; ++side)
				out.readback &= read_position(side ? 0x10090910 : 0x10090040, out.positions[side]);
			out.counter_after = pbd::practice::native::word(0x1008f05c);
			out.completed = out.preserved && out.readback;
			// Completion covers this native operation and placement only, not a fresh neutral state of the fighters.
			out.reason = out.completed ? "native_complete_neutral_unqualified" : current_reset.placement_failure ? current_reset.placement_failure :
			                                                                                         "native_reset_failed";
			if (current_reset.placement_failure)
				pbd_reset_log.warning("Restart %u placement: %s (completed %s).", command.request_id, current_reset.placement_failure, out.completed ? "true" : "false");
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
		out.stage = pbd::practice::native::word(0x1008f088);
		out.characters = {pbd::practice::native::word(0x10093f50), pbd::practice::native::word(0x10093f54)};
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
			out.reason = "native_reset_exception";
		}
		return out;
	}
} // namespace pbd::game_lifecycle
