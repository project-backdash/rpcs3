#include "stdafx.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/emulator/practice/pbd_practice_native.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "pbd_direct_match_state.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/core/replay/pbd_replay_difference.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/emulator/game/pbd_anchor_dump.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"
#include "Emu/PBD/emulator/input/pbd_pad_words.h"
#include "Emu/PBD/emulator/replay/pbd_replay_carry.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/System.h"

using namespace pbd::direct_match_detail;

namespace
{
	// These observations are for the log only. The native entry checks read their own required fields.
	json_value logged_word(u32 address)
	{
		const auto word = pbd::guest_memory::read<u32>(address);
		return word ? json_value::number(*word) : json_value{};
	}

	event_fields match_initializer_fields(const ppu_thread& owner, bool context_captured, u32 recorded_counter)
	{
		return {{"pc", json_value::number(owner.cia)},
			{"lr", json_value::number(owner.lr)},
			{"scene", logged_word(pbd::supported_game::scene_address)},
			{"pendingScene", logged_word(pbd::supported_game::subscene_address)},
			{"actorModelLeft", logged_word(pbd::game_address::actor(0) + pbd::actor_field::model)},
			{"actorModelRight", logged_word(pbd::game_address::actor(1) + pbd::actor_field::model)},
			{"nativeInputContextCaptured", json_value::boolean(context_captured)},
			{"recordedInputCounter", json_value::number(recorded_counter)},
			{"nativeInputCounter", logged_word(pbd::game_address::input_counter)}};
	}

	event_fields scheduler_fields(u32 flags_before, u32 flags_after, bool preemption, bool entered)
	{
		return {{"flagsBefore", json_value::number(flags_before)},
			{"flagsAfter", json_value::number(flags_after)},
			{"schedulerPreemption", json_value::boolean(preemption)},
			{"entered", json_value::boolean(entered)}};
	}

	event_fields match_history_fields(const pbd::replay_carry::vs_match_history& history)
	{
		return {{"completedGames", json_value::number(history.completed_games)},
			{"leftWins", json_value::number(history.wins[0])},
			{"rightWins", json_value::number(history.wins[1])}};
	}

	event_fields resource_handoff_fields(const ppu_thread& owner)
	{
		return {{"pc", json_value::number(owner.cia)},
			{"lr", json_value::number(owner.lr)},
			{"mode", logged_word(pbd::supported_game::game_mode_address)},
			{"scene", logged_word(pbd::supported_game::scene_address)},
			{"pendingScene", logged_word(pbd::supported_game::subscene_address)},
			{"leftRow", logged_word(pbd::game_address::selected_rows[0])},
			{"rightRow", logged_word(pbd::game_address::selected_rows[1])},
			{"stage", logged_word(pbd::supported_game::stage_address)},
			{"actorModelLeft", logged_word(pbd::game_address::actor(0) + pbd::actor_field::model)},
			{"actorModelRight", logged_word(pbd::game_address::actor(1) + pbd::actor_field::model)}};
	}

	event_fields scene_alignment_fields(usz offset, u32 scene, u32 counter, u32 expected_counter)
	{
		return {{"offset", json_value::number(offset)}, {"scene", json_value::number(scene)}, {"counter", json_value::number(counter)},
			{"expectedCounter", json_value::number(expected_counter)}};
	}
} // namespace

bool pbd::direct_match::state::enter_match(ppu_thread& owner)
{
	// The stock resource jobs ran every setup frame; the recording starts at the player's pacing.
	finish_loading();
	// The input counter is only compared: recorded counters stay as they are and the game's is never written.
	event("stock_match_initializer_observed", "", match_initializer_fields, owner, recorded_input_context, recorded_input_counter);
	if (!handoff_seen || redirected || ++initializer_calls != 1 || !before_match->style_readback())
		return refuse("unexpected_native_match_initializer");
	// The replay ran this game's stage load again; any other mob batch count would have reseeded its mobs differently.
	if (!pbd::fn_hook::reseed_epoch().reached(recorded_mob_batches))
		return refuse("native_mob_batch_count");
	const char* refusal = "stock_match_initializer_or_resource_handoff_readback";
	u32 scheduler_flags = 0;
	bool scheduler_preemption = false;
	const bool entered = pbd::replay_native::check_match_initializer(owner, generation, choices, &refusal,
		&scheduler_flags, &scheduler_preemption);
	if (scheduler_flags)
		event("native_match_scheduler_observed", "",
			scheduler_fields, scheduler_flags, static_cast<u32>(owner.state.load()), scheduler_preemption, entered);
	if (!entered)
		return refuse(refusal);
	// Restore the context the game had before match_kind::versus_game, after asset loading's own draws; resource pointers come only through
	// apply_actor_records, and each fighter keeps its own bone root.
	if (!carry(owner, ordinal) || !before_match->apply(owner, preserve_ambient) || !store_word(pbd::supported_game::frame_counter, frame_counter))
		return refuse("native_match_initializer_context");
	if (!apply_actor_carry(owner))
		return false;
	if (carry_values.camera)
	{
		if (!pbd::replay_carry::apply_stage_camera(owner, generation, *carry_values.camera))
			return refuse("native_match_stage_camera");
		event("native_stage_camera_applied", "",
			[&]
			{
				return event_fields{{"koCameraVariant", json_value::number(carry_values.camera->ko_variant)}, {"fadeWord", json_value::number(carry_values.camera->fade_word)}};
			});
	}
	if (!pbd::replay_carry::apply_match_start_projection(owner, generation, carry_values))
		return refuse("native_match_stage_projection");
	if (carry_values.effects)
	{
		if (!pbd::replay_carry::apply_effect_controller(owner, generation, *carry_values.effects))
			return refuse("native_match_effect_controller");
		event("native_effect_controller_applied");
	}
	const auto background = pbd::replay_carry::apply_background_characters(owner, generation, carry_values.background);
	if (background != pbd::replay_carry::background_refusal::none)
		return refuse(pbd::replay_carry::background_refusal_reason(background));
	if (carry_values.background)
		event("native_background_characters_applied");
	if (!pbd::anchor_dump::replay_anchor(game))
		return refuse("test_anchor_paste");
	event("native_handicap_options_applied", "",
		[&]
		{
			return event_fields{{"leftPercent", json_value::number(handicaps[0])}, {"rightPercent", json_value::number(handicaps[1])},
				{"vitalityWritten", json_value::boolean(false)}};
		});
	if (carry_values.history)
		event("native_vs_match_history_applied", "", match_history_fields, *carry_values.history);
	anchor = pbd::fn_hook::current_tick.load() + 1;
	redirected = true;
	event("direct_match_requested");
	event("native_match_initializer_admitted");
	return true;
}

bool pbd::direct_match::state::start_styles(ppu_thread& owner)
{
	if (++producer_calls != 1 || required_word(pbd::supported_game::scene_address) != pbd::supported_game::scene::resource_load ||
		!carry(owner, pre_ordinal) || !before_styles->apply(owner, preserve_ambient))
		return refuse("pre_style_generator_context");
	event("stock_style_producer_started");
	return true;
}

bool pbd::direct_match::state::hand_over_resources(ppu_thread& owner)
{
	if (handoff_seen || producer_calls != 1 || initializer_calls || !before_match->style_readback() ||
		!pbd::replay_native::can_continue_resource_handoff(owner, generation, choices))
		return refuse("stock_battle_resource_handoff");
	handoff_seen = true;
	event("stock_battle_resource_handoff", "", resource_handoff_fields, owner);
	return true;
}

bool pbd::direct_match::function_event(ppu_thread& owner, u32 address) noexcept
{
	auto* loader = active.load();
	if (!loader || owner.id != pbd::supported_game::main_ppu_id || !loader->owns_game() || pbd::practice::native::in_native_call())
		return true;
	auto& s = *loader->data;
	if (!s.started)
		return true;
	// The ordinary RNG observers also report libc/module callbacks with their own table-of-contents pointer and CPU flags.
	// Check the owner thread's context only at the three sites where this adapter may change native state.
	namespace mem = pbd::replay_memory;
	const bool round_entry = address == mem::match_initialize && mem::match_kind::of_a_round(owner.gpr[3]);
	const bool match_entry = address == mem::match_initialize && owner.gpr[3] == mem::match_kind::versus_game;
	if (address != mem::style_producer && address != mem::resource_handoff && !match_entry && !round_entry)
		return true;
	try
	{
		if (s.failed)
			return false;
		if (s.generation != static_cast<u64>(Emu.GetEmulationIdentifier()))
			return s.refuse("native_runtime_generation_changed");
		// These calls no longer drive loading. A round marker is optional and reads only the original dispatch.
		if (round_entry)
		{
			if (s.redirected && !pbd::fn_hook::current_pass.load() && get_current_cpu_thread() == &owner &&
				owner.gpr[2] == pbd::supported_game::toc)
				s.capture_round_start(static_cast<u32>(owner.gpr[3]));
			return true;
		}
		if (s.redirected && !match_entry)
			return true;
		if (pbd::fn_hook::current_pass.load())
			return s.refuse("native_correction_pass");
		if (get_current_cpu_thread() != &owner)
			return s.refuse("native_owner_cpu_context");
		if (owner.gpr[2] != pbd::supported_game::toc)
			return s.refuse("native_toc_mismatch");
		const char* refusal = "native_owner_cpu_flags";
		if (!pbd::replay_native::service_owner(owner, s.generation, &refusal))
			return s.refuse(refusal);
		const state::owner_run run(s, owner);
		if (match_entry)
			return s.enter_match(owner);
		return address == mem::style_producer ? s.start_styles(owner) : s.hand_over_resources(owner);
	}
	catch (...)
	{
		return s.refuse("direct_native_event_exception");
	}
}

// Logs where a played frame differs from its recorded facts.
void pbd::direct_match::state::log_difference(const char* name, const char* refusal, const pbd::replay_difference::difference& found, usz offset,
	u32 scene, u32 counter, const std::array<u64, 3>& combat)
{
	event(name, refusal, [&]
		{
			const auto& expected = sync[offset];
			const auto where = round_at(offset);
			event_fields details{{"inputOffset", json_value::number(offset)}, {"round", json_value::number(where.round)},
				{"roundInputOffset", json_value::number(offset - where.start)}};
			if (found.what == pbd::replay_difference::kind::coordinate)
			{
				details.emplace_back("scene", json_value::number(scene));
				details.emplace_back("expectedScene", json_value::number(expected.scene));
				details.emplace_back("frameCounter", json_value::number(counter));
				details.emplace_back("expectedFrameCounter", json_value::number(expected.counter));
			}
			else
			{
				details.emplace_back("region", json_value::number(found.region));
				const auto recorded = json::fixed_hex(expected.combat[found.region]);
				const auto actual = json::fixed_hex(combat[found.region]);
				details.emplace_back("expected", json_value::string({recorded.data(), recorded.size()}));
				details.emplace_back("actual", json_value::string({actual.data(), actual.size()}));
			}
			return details;
		});
}

bool pbd::direct_match::verify_sync(u32 boundary, u32 segment, u32 scene, u32 counter, u32 mask,
	const std::array<u64, 3>& combat, bool verified, const std::function<void()>& before_refusal) noexcept
{
	if (!data)
		return true;
	auto& s = *data;
	bool refusal_latched = false;
	const auto latch_refusal = [&]
	{
		// A host can stop emulation as soon as it reads a refusal from the log.
		if (!refusal_latched)
		{
			refusal_latched = true;
			before_refusal();
		}
	};
	const auto refuse = [&](const char* reason)
	{
		latch_refusal();
		return s.refuse(reason);
	};
	try
	{
		if (s.sync.empty() || s.anchor == ~0u || boundary < s.anchor)
			return true;
		if (s.continuation.load(std::memory_order_acquire) != pbd::replay_continuation::recorded)
			return true;
		const usz offset = boundary - s.anchor;
		if (offset >= s.inputs.size())
			return true;
		if (!verified)
		{
			if (s.exact_hashes)
				return refuse("native_replay_sync_unavailable");
			// Only this observation is missing. The next check still uses its own absolute input offset.
			if (!std::exchange(s.missing_sync_noted, true))
				pbd_replay_log.warning("Replay sync observation unavailable at boundary %u", boundary);
			return true;
		}
		const auto& expected = s.sync[offset];
		if (const auto found = pbd::replay_difference::find(expected, segment, scene, counter, mask, combat, s.exact_hashes))
		{
			if (!pbd::replay_difference::saved_watch_plays_on(found, s.exact_hashes))
			{
				const auto names = pbd::replay_difference::name_of(found);
				latch_refusal();
				s.log_difference(names.event, names.refusal, found, offset, scene, counter, combat);
				return s.refuse(names.refusal);
			}
			if (!std::exchange(s.hash_difference_noted, true))
				s.log_difference("sync_hash_differs", "", found, offset, scene, counter, combat);
		}
		return true;
	}
	catch (...)
	{
		return refuse("native_replay_sync_exception");
	}
}

// Compares the score the game ended with to the recorded one. False when the replay is refused for it.
bool pbd::direct_match::state::check_final_score()
{
	std::array<be_t<u32>, 2> score_words{};
	const bool readable = pbd::guest_memory::access(pbd::game_address::actor(0) + pbd::actor_field::result, &score_words[0], sizeof(score_words[0]), false) &&
	                      pbd::guest_memory::access(pbd::game_address::actor(1) + pbd::actor_field::result, &score_words[1], sizeof(score_words[1]), false);
	const std::array<u32, 2> score{static_cast<u32>(score_words[0]) >> 16, static_cast<u32>(score_words[1]) >> 16};
	const auto result = pbd::replay_difference::final_score_outcome(final_score, score, readable, exact_hashes);
	const auto log_scores = [&](const char* name, const char* refusal)
	{
		event(name, refusal,
			[&]
			{
				return event_fields{{"expectedLeft", json_value::number(final_score[0])},
					{"expectedRight", json_value::number(final_score[1])},
					{"scoreLeft", json_value::number(score[0])},
					{"scoreRight", json_value::number(score[1])}};
			});
	};
	if (result.refusal)
	{
		log_scores("final_result_refused", result.refusal);
		return refuse(result.refusal);
	}
	if (result.unread)
	{
		event("native_game_ended", "",
			[&]
			{
				return event_fields{{"inputClockDifferences", json_value::number(input_clock_differences)}};
			});
		return true;
	}
	if (result.differs)
		log_scores("final_score_differs", "");
	event("native_game_ended", "",
		[&]
		{
			return event_fields{{"inputClockDifferences", json_value::number(input_clock_differences)}, {"scoreLeft", json_value::number(score[0])},
				{"scoreRight", json_value::number(score[1])}};
		});
	return true;
}

pbd::direct_match::sample_result pbd::direct_match::sample(u32 boundary, u32 scene, u32 counter,
	std::array<u16, 2>& input, u32& segment, const session_runtime::match_pass& view, bool recorded_only, std::optional<u16> viewer) noexcept
{
	if (!data)
		return sample_result::waiting;
	auto& s = *data;
	// The taken fighter stands still while Settings is open. After it closes the pad filters the closing buttons.
	// Read once per frame, so a tap shorter than a frame still reaches the fighter.
	const auto local_pad = []() -> u16
	{
		const u16 pad = pbd_local_pad_word(pbd::input_taps::reader::continuation);
		return pbd::settings_menu::claimed() ? 0 : pad;
	};
	try
	{
		input = {0, 0};
		if (s.failed)
			return sample_result::refused;
		if (s.anchor == ~0u || boundary < s.anchor)
			return sample_result::waiting;
		const usz offset = boundary - s.anchor;
		s.publish_notices(scene, offset, view);
		const auto continuation = s.continuation.load(std::memory_order_acquire);
		const bool taken = !recorded_only && continuation != pbd::replay_continuation::recorded;
		// A round's result screen stays held where the players' games held it. A taken game has nothing to agree.
		const bool recorded_hold = !taken && pbd::supported_game::battle_scene(scene) && offset < s.sync.size() && s.sync[offset].gate_hold;
		pbd::fn_hook::gate_hold.store(recorded_hold ? 1u : 0u, std::memory_order_release);
		if (taken && s.battle_seen && !pbd::supported_game::battle_scene(scene))
		{
			s.event("takeover_game_ended");
			return sample_result::ended;
		}
		if (offset >= s.inputs.size())
		{
			if (taken && s.battle_seen && pbd::supported_game::battle_scene(scene))
			{
				// The recorded opponent becomes neutral after its file ends; the changed fight ends natively.
				segment = s.inputs.back().segment;
				input[continuation == pbd::replay_continuation::take_left ? 0 : 1] = continuation_word(viewer, local_pad);
				s.logical_position.store(static_cast<u32>(offset), std::memory_order_release);
				return sample_result::input;
			}
			if (!s.battle_seen || pbd::supported_game::battle_scene(scene))
			{
				s.refuse("recorded_input_end_before_native_game_end");
				return sample_result::refused;
			}
			return s.check_final_score() ? sample_result::ended : sample_result::refused;
		}
		if (scene != pbd::supported_game::scene::pre_vs_load && !pbd::supported_game::battle_scene(scene))
		{
			s.event("input_alignment_observed", "match_input_scene_alignment",
				scene_alignment_fields, offset, scene, counter, s.inputs[offset].counter);
			s.refuse("match_input_scene_alignment");
			return sample_result::refused;
		}
		if (counter != s.inputs[offset].counter)
			++s.input_clock_differences;
		if (pbd::supported_game::battle_scene(scene))
			s.battle_seen = true;
		if (!offset)
			s.event("first_match_input", "",
				[&]
				{
					return event_fields{{"nativeCounter", json_value::number(counter)}, {"recordedCounter", json_value::number(s.inputs[offset].counter)},
						{"clockWritten", json_value::boolean(false)}};
				});
		input = s.inputs[offset].words;
		segment = s.inputs[offset].segment;
		if (taken)
			input[continuation == pbd::replay_continuation::take_left ? 0 : 1] = continuation_word(viewer, local_pad);
		s.logical_position.store(static_cast<u32>(offset), std::memory_order_release);
		return sample_result::input;
	}
	catch (...)
	{
		s.refuse("direct_input_exception");
		return sample_result::refused;
	}
}
