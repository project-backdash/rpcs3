#include "stdafx.h"
#include "Emu/PBD/emulator/replay/pbd_replay_native.h"
#include "Emu/PBD/emulator/game/pbd_guest_call.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/game/pbd_supported_executable.h"
#include "Emu/PBD/core/match/pbd_stage_rule.h"
#include "Emu/PBD/emulator/practice/pbd_practice_native.h"
#include "Emu/PBD/emulator/rollback/pbd_owner_flags.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/System.h"

LOG_CHANNEL(pbd_resource_log, "PBD Resource request");

namespace pbd::replay_native
{
	namespace
	{
		thread_local const ppu_thread* playback_owner = nullptr;
		// Accumulate flags deferred by the outermost owner_guard for prepare_resources diagnostics.
		thread_local u32 deferred_flags = 0;
		thread_local bool deferred_preemption = false;

		// Refuses a request: names the reason to a caller that asked for it, and answers false.
		auto refusing_through(const char** refusal) noexcept
		{
			return [refusal](const char* reason) noexcept
			{
				if (refusal)
					*refusal = reason;
				return false;
			};
		}

		bool owner_flags_ok(const ppu_thread& ppu) noexcept
		{
			// Read state before ack_suspend: LV2 publishes its acknowledgement before raising suspend.
			const auto flags = ppu.state.load();
			const bool preemption = ppu.ack_suspend;
			if (!pbd::owner_flags_allowed(flags, playback_owner == &ppu, preemption))
				return false;
			deferred_flags |= static_cast<u32>(flags);
			deferred_preemption = deferred_preemption || (flags & cpu_flag::suspend && preemption);
			return true;
		}

		bool scene_manager_in_place() noexcept
		{
			return std::ranges::all_of(game_address::scene_manager_toc_slots, [](u32 slot)
				{
					return pbd::guest_memory::word(slot) == game_address::scene_manager;
				});
		}
		bool owner_context_ok(ppu_thread& ppu, u64 generation, resource_mode mode = resource_mode::versus) noexcept
		{
			return pbd::supported_executable::running() && generation == static_cast<u64>(Emu.GetEmulationIdentifier()) &&
			       get_current_cpu_thread() == &ppu && ppu.id == pbd::supported_game::main_ppu_id && ppu.gpr[2] == pbd::supported_game::toc &&
			       !ppu.current_function && !pbd::practice::native::in_native_call() &&
			       (mode == resource_mode::versus || mode == resource_mode::practice) &&
			       pbd::guest_memory::word(pbd::supported_game::game_mode_address) == static_cast<u32>(mode) &&
			       scene_manager_in_place();
		}
		bool owner_ok(ppu_thread& ppu, u64 generation, resource_mode mode = resource_mode::versus) noexcept
		{
			return owner_context_ok(ppu, generation, mode) && owner_flags_ok(ppu);
		}
		bool setters_ok()
		{
			return pbd::guest_code::body_matches(row_setter, 20, "046829de70f159efd02c9919ace69aea3a866292a7194dc3154aea028db23b86") &&
			       pbd::guest_code::body_matches(stage_setter, 16, "382c6e79b6bb2b63c712facb6306a0e429ab4e808be7486977360df329a24f86") &&
			       pbd::guest_code::body_matches(flow_setter, 200, "c43543e2fd2e1d6dacfdf5caa676ea2c4d4d3be30aa0422038079bfc0f480794") &&
			       pbd::guest_code::body_matches(scene_handler, 620, "8ed063bd13630f70ed9da08e8bd06393f8f3113d5352f653b80faa4d8378d1bc");
		}
		bool initializer_ok()
		{
			return pbd::guest_code::body_matches(pbd::replay_memory::match_initialize_body);
		}
		// A match may only start in the state of the game that the three checks below cover. Each returns the refusal of the
		// first condition that does not hold, or null.
		const char* owner_refusal(ppu_thread& ppu, u64 generation) noexcept
		{
			if (!pbd::supported_executable::running())
				return "native_match_title_or_executable_identity";
			if (generation != static_cast<u64>(Emu.GetEmulationIdentifier()))
				return "native_match_generation";
			if (get_current_cpu_thread() != &ppu || ppu.id != pbd::supported_game::main_ppu_id)
				return "native_match_owner_thread";
			if (ppu.gpr[2] != pbd::supported_game::toc)
				return "native_match_TOC";
			if (ppu.current_function)
				return "native_match_current_function";
			return pbd::practice::native::in_native_call() ? "native_match_recursive_call" : nullptr;
		}
		const char* flow_refusal() noexcept
		{
			if (pbd::guest_memory::word(pbd::supported_game::game_mode_address) != pbd::supported_game::versus_mode)
				return "native_match_mode";
			if (!scene_manager_in_place())
				return "native_match_flow_pointer";
			return nullptr;
		}
		// The initializer reads each fighter's model, which the stock loader installs. Selection and style fields alone do not
		// establish that a model is ready, so its owner and its header are checked before any write.
		const char* fighters_refusal()
		{
			if (pbd::guest_memory::word(game_address::battle_actor_pointers_toc_slot) != game_address::actor_pointers[0] ||
				pbd::guest_memory::word(game_address::actor_pointers[0]) != game_address::actor(0) ||
				pbd::guest_memory::word(game_address::actor_pointers[1]) != game_address::actor(1))
				return "native_match_actor_ownership";
			for (u32 actor : {game_address::actor(0), game_address::actor(1)})
			{
				const u32 model = pbd::guest_memory::word(actor + actor_field::model);
				std::array<u8, 0x20> header{};
				if (!model || !pbd::guest_memory::access(model, header.data(), header.size(), false))
					return "native_match_actor_model_not_prepared";
			}
			return nullptr;
		}
		bool readback(const choices& selected) noexcept
		{
			return pbd::guest_memory::word(game_address::selected_rows[0]) == selected.left &&
			       pbd::guest_memory::word(game_address::selected_rows[1]) == selected.right &&
			       pbd::guest_memory::word(pbd::supported_game::stage_address) == selected.stage;
		}
		bool request_resources(ppu_thread& ppu, u64 generation, const choices& selected, const char** refusal, resource_mode mode) noexcept
		{
			const auto refuse = refusing_through(refusal);
			try
			{
				if (!can_prepare_resources(ppu, generation, selected, refusal, mode))
					return false;
				// Request VS mode with the resource load pending, keeping the battle type; the handler installs rows and
				// styles before models allocate.
				if (!pbd::guest_call::call(ppu, row_setter, {0, selected.left}).done())
					return refuse("resource_left_setter_failed");
				if (!pbd::guest_call::call(ppu, row_setter, {1, selected.right}).done())
					return refuse("resource_right_setter_failed");
				if (!pbd::guest_call::call(ppu, stage_setter, {selected.stage}).done())
					return refuse("resource_stage_setter_failed");
				if (!readback(selected))
					return refuse("resource_selection_readback");
				if (!pbd::guest_call::call(ppu, flow_setter, {pbd::supported_game::versus_mode, pbd::supported_game::scene::resource_load}).done())
					return refuse("resource_flow_setter_failed");
				if (pbd::guest_memory::word(game_address::scene_request) != pbd::supported_game::versus_mode ||
					pbd::guest_memory::word(pbd::supported_game::subscene_address) != pbd::supported_game::scene::resource_load)
					return refuse("resource_flow_readback");
				return true;
			}
			catch (...)
			{
				return refuse("resource_prepare_exception");
			}
		}
	} // namespace
	owner_guard::owner_guard(const ppu_thread& owner) noexcept
		: m_previous(playback_owner)
	{
		if (!m_previous)
		{
			deferred_flags = 0;
			deferred_preemption = false;
		}
		playback_owner = &owner;
	}
	owner_guard::~owner_guard() noexcept
	{
		playback_owner = m_previous;
	}
	bool service_owner(ppu_thread& ppu, u64 generation, const char** refusal) noexcept
	{
		const auto refuse = refusing_through(refusal);
		try
		{
			if (generation != static_cast<u64>(Emu.GetEmulationIdentifier()) || get_current_cpu_thread() != &ppu)
				return refuse("native_match_scheduler_owner_changed");
			// Never yield against a partially applied start, even if an existing helper asks to service again.
			if (playback_owner == &ppu)
				return owner_flags_ok(ppu) || refuse("native_match_cpu_flags");
			// Service scheduler work through the CPU path, including suspensions owned by LV2 preemption.
			// Stop, debug and diagnostic requests remain refusals; this adapter never clears their flags.
			const auto flags = ppu.state.load();
			const auto entry = pbd::owner_service_entry(flags, ppu.ack_suspend);
			if (entry == pbd::owner_entry::ready)
				return true;
			if (entry == pbd::owner_entry::refuse_flags)
				return refuse("native_match_cpu_flags");
			if (entry == pbd::owner_entry::refuse_suspension)
				return refuse("native_match_suspension_not_scheduler_preemption");
			if (ppu.check_state())
				return refuse("native_match_scheduler_did_not_resume");
			// Work raised after check_state is deferred by the caller's immediate owner_guard.
			// Use the guard's flag policy so host scheduling cannot change which owner states are accepted.
			const auto serviced = ppu.state.load();
			if (!pbd::owner_flags_allowed(serviced, true, ppu.ack_suspend))
				return refuse("native_match_scheduler_did_not_resume");
			if (generation != static_cast<u64>(Emu.GetEmulationIdentifier()) || get_current_cpu_thread() != &ppu)
				return refuse("native_match_scheduler_owner_changed");
			return true;
		}
		catch (...)
		{
			return refuse("native_match_scheduler_exception");
		}
	}
	bool apply_handicap_options(ppu_thread& ppu, u64 generation, u32 left_percent, u32 right_percent, bool* write_started) noexcept
	{
		try
		{
			// The title's vitality setup reads these per-side handicap halfwords and computes vitality itself.
			// Character select also writes these fields; this setter supplies those bounded parameters without its input.
			if (!owner_ok(ppu, generation) || !left_percent || left_percent > 200 || !right_percent || right_percent > 200 ||
				pbd::guest_memory::word(game_address::vitality_mode_toc_slot) != pbd::supported_game::game_mode_address ||
				pbd::guest_memory::word(game_address::handicaps_toc_slot) != game_address::handicaps[0] ||
				!pbd::guest_code::body_matches(vitality_setup, 0xe0,
					"1c83dd79453450c720700e159350e62c6c14f24f05abee1e053f181fd795fe9c"))
				return false;
			be_t<u16> left = static_cast<u16>(left_percent), right = static_cast<u16>(right_percent);
			be_t<u16> observed_left{}, observed_right{};
			if (write_started)
				*write_started = true;
			return pbd::guest_memory::access(game_address::handicaps[0], &left, 2, true) &&
			       pbd::guest_memory::access(game_address::handicaps[1], &right, 2, true) &&
			       pbd::guest_memory::access(game_address::handicaps[0], &observed_left, 2, false) &&
			       pbd::guest_memory::access(game_address::handicaps[1], &observed_right, 2, false) &&
			       observed_left == left && observed_right == right;
		}
		catch (...)
		{
			pbd_resource_log.error("Applying the handicap options failed: %s", pbd::current_exception_text());
			return false;
		}
	}
	bool can_prepare_resources(ppu_thread& ppu, u64 generation, const choices& selected, const char** refusal, resource_mode mode) noexcept
	{
		const auto refuse = refusing_through(refusal);
		try
		{
			if (!owner_context_ok(ppu, generation, mode))
			{
				if (ppu.current_function)
					return refuse("resource_owner_current_function");
				return refuse("resource_owner_context");
			}
			if (ppu.cia != pbd::supported_game::boundary_pc || ppu.lr != pbd::supported_game::boundary_lr)
				return refuse("resource_owner_boundary");
			if (selected.left > pbd::supported_game::max_character_row || selected.right > pbd::supported_game::max_character_row ||
				!pbd::stage_rule::loadable(selected.stage))
				return refuse("resource_selection_range");
			if (pbd::guest_memory::word(pbd::supported_game::scene_address) != pbd::supported_game::scene::character_select ||
				pbd::guest_memory::word(pbd::supported_game::subscene_address) != pbd::supported_game::scene::nothing_pending)
				return refuse("resource_select_boundary");
			if (mode == resource_mode::practice && (pbd::guest_memory::word(game_address::scene_manager) != game_address::manager_on_select ||
													   pbd::guest_memory::word(game_address::scene_request) != game_address::no_mode_request))
				return refuse("resource_practice_boundary");
			if (!setters_ok())
				return refuse("resource_setters_unverified");
			if (!service_owner(ppu, generation, refusal))
				return false;
			if (!owner_ok(ppu, generation, mode))
				return refuse("resource_owner_cpu_flags");
			if (ppu.cia != pbd::supported_game::boundary_pc || ppu.lr != pbd::supported_game::boundary_lr)
				return refuse("resource_owner_boundary");
			return true;
		}
		catch (...)
		{
			return refuse("resource_check_exception");
		}
	}
	bool prepare_resources(ppu_thread& ppu, u64 generation, const choices& selected, const char** refusal, resource_mode mode) noexcept
	{
		const bool prepared = request_resources(ppu, generation, selected, refusal, mode);
		// Report flags deferred during the guarded request and those still pending at its end.
		const auto left = ppu.state.load();
		const bool preemption = deferred_preemption || (left & cpu_flag::suspend && ppu.ack_suspend);
		if (playback_owner == &ppu && (deferred_flags || left))
			pbd_resource_log.notice("Resource request %s: owner_guard deferred CPU flags 0x%x, 0x%x left at its end (scheduler preemption %u).",
				prepared ? "made" : (refusal && *refusal ? *refusal : "refused"), deferred_flags, static_cast<u32>(left), preemption ? 1u : 0u);
		return prepared;
	}
	bool can_continue_resource_handoff(ppu_thread& ppu, u64 generation, const choices& selected) noexcept
	{
		try
		{
			// The resource load with the character select pending leads to model allocation on the VS screen; keep the stock
			// transition intact.
			return owner_ok(ppu, generation) && ppu.cia == pbd::replay_memory::resource_handoff && setters_ok() && readback(selected) &&
			       pbd::guest_memory::word(pbd::supported_game::scene_address) == pbd::supported_game::scene::resource_load &&
			       pbd::guest_memory::word(pbd::supported_game::subscene_address) == pbd::supported_game::scene::character_select;
		}
		catch (...)
		{
			pbd_resource_log.error("Checking the resource handoff failed: %s", pbd::current_exception_text());
			return false;
		}
	}
	bool check_match_initializer(ppu_thread& ppu, u64 generation, const choices& selected, const char** refusal, u32* scheduler_flags,
		bool* scheduler_preemption) noexcept
	{
		const auto refuse = refusing_through(refusal);
		try
		{
			if (const char* const reason = owner_refusal(ppu, generation))
				return refuse(reason);
			const auto flags = ppu.state.load();
			if (scheduler_flags)
				*scheduler_flags = static_cast<u32>(flags);
			const bool preemption = ppu.ack_suspend;
			if (scheduler_preemption)
				*scheduler_preemption = preemption;
			if (!service_owner(ppu, generation, refusal))
				return false;
			if (const char* const reason = flow_refusal())
				return refuse(reason);
			if (ppu.cia != pbd::replay_memory::match_initialize || ppu.gpr[3] != pbd::replay_memory::match_kind::versus_game)
				return refuse("native_match_boundary_PC_or_kind");
			const auto& callers = pbd::replay_memory::match_start_callers;
			if (std::find(callers.begin(), callers.end(), ppu.lr) == callers.end())
				return refuse("native_match_stock_caller");
			if (pbd::guest_memory::word(pbd::supported_game::scene_address) != pbd::supported_game::scene::pre_battle_load)
				return refuse("native_match_resource_scene");
			if (pbd::guest_memory::word(pbd::supported_game::subscene_address) != pbd::supported_game::scene::round_load)
				return refuse("native_match_resource_pending_scene");
			if (!setters_ok())
				return refuse("native_match_setter_body_identity");
			if (!readback(selected))
				return refuse("native_match_pre_initializer_choice_readback");
			if (!initializer_ok())
				return refuse("native_match_initializer_body_identity");
			if (const char* const reason = fighters_refusal())
				return refuse(reason);
			// Install the saved generator context at this stock call; the guest runs the initializer and scene transition once.
			return true;
		}
		catch (...)
		{
			return refuse("native_match_entry_exception");
		}
	}
} // namespace pbd::replay_native

namespace pbd::replay_carry
{
	bool owner_ready(ppu_thread& ppu, u64 generation) noexcept
	{
		return pbd::replay_native::owner_ok(ppu, generation);
	}
	bool at_game_start(ppu_thread& ppu, u64 generation) noexcept
	{
		return owner_ready(ppu, generation) && ppu.cia == pbd::replay_memory::match_initialize &&
		       ppu.gpr[3] == pbd::replay_memory::match_kind::versus_game;
	}
} // namespace pbd::replay_carry
