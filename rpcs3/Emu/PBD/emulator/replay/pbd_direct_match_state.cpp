// The recorded game's own state: its load's pace, its records and refusals, the rounds it captures and its game start.
#include "stdafx.h"
#include "pbd_direct_match_state.h"
#include "pbd_replay_capsule_start.h"
#include "pbd_replay_carry.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/game/pbd_game_profile.h"
#include "Emu/PBD/core/match/pbd_set_notices.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/emulator/rollback/pbd_owner_flags.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/session/pbd_host_pace.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Memory/vm.h"
#include "Emu/RSX/RSXThread.h"

using namespace pbd::direct_match_detail;

void pbd::direct_match::state::begin_loading() noexcept
{
	// Only saved playback owns this temporary pacing. Live watching keeps its channel's pacing.
	if (external_inputs || loading_vblank)
		return;
	// The loading pace belongs to this boot's renderer.
	const auto render = rsx::get_current_renderer();
	if (!render)
		return;
	loading_vblank = pbd::host_pace::current();
	loading_limit = render->pbd_pacing.player_rate.exchange(loading_rate, std::memory_order_acq_rel);
	pbd::host_pace::run_at(render->pbd_pacing, loading_rate);
}

void pbd::direct_match::state::finish_loading() noexcept
{
	const u32 before = std::exchange(loading_vblank, 0);
	const auto render = rsx::get_current_renderer();
	if (!before || !render)
		return;
	// The session's end or a speed the player chose may already have replaced the load's pace.
	if (pbd::host_pace::current() == loading_rate)
		pbd::host_pace::run_at(render->pbd_pacing, before);
	auto limit = loading_rate;
	render->pbd_pacing.player_rate.compare_exchange_strong(limit, loading_limit, std::memory_order_acq_rel);
}

pbd::direct_match::state::~state()
{
	finish_loading();
}

void pbd::direct_match::state::write_event(const char* name, const char* dependency, event_fields details)
{
	const auto elapsed = started ? std::chrono::duration_cast<std::chrono::milliseconds>(
									   std::chrono::steady_clock::now() - accepted)
	                                   .count() :
	                               0;
	const auto fields = pbd::json::serialize(json_value::object(std::move(details)));
	if (*dependency)
		pbd_replay_log.error("%s: game %u boundary %u: %s %s", name, game,
			pbd::fn_hook::current_tick.load(), dependency, fields);
	else
		pbd_replay_log.notice("%s: game %u boundary %u (%d ms) %s", name, game,
			pbd::fn_hook::current_tick.load(), elapsed, fields);
}

pbd::direct_match::state::owner_run::~owner_run() noexcept
{
	const auto flags = owner.state.load();
	if (flags && pbd::owner_flags_allowed(flags, true, owner.ack_suspend))
		replay.event("owner_flags_deferred", "",
			[&]
			{
				return event_fields{{"cpuFlags", json_value::number(static_cast<u32>(flags))},
					{"schedulerPreemption", json_value::boolean(owner.ack_suspend)}};
			});
}

// The recorded round an input offset falls in, and that round's first input.
pbd::replay_game_file::round_position pbd::direct_match::state::round_at(usz offset) const
{
	const u32 captured = captured_round_mask.load(std::memory_order_acquire); // Each captured round has its start.
	return pbd::replay_game_file::recorded_round(captured, round_starts, offset);
}

bool pbd::direct_match::state::refuse(const char* dependency)
{
	finish_loading();
	const auto* owner = get_current_cpu_thread<ppu_thread>();
	event("refused", dependency,
		[&]
		{
			return event_fields{{"cpuFlags", json_value::number(owner ? static_cast<u32>(owner->state.load()) : 0)},
				{"cpuOwnerPresent", json_value::boolean(owner != nullptr)},
				{"schedulerPreemption", json_value::boolean(owner && owner->ack_suspend)}};
		});
	failed = true;
	pbd::set_notices::publish(generation, {});
	return false;
}

// Keeps where a round starts when the file does not name it. `kind` is what the match initializer is called for.
void pbd::direct_match::state::capture_round_start(u32 kind) noexcept
{
	if (kind == pbd::replay_memory::match_kind::round_cleanup || continuation.load(std::memory_order_acquire) != pbd::replay_continuation::recorded)
		return;
	try
	{
		const u32 ordinal = required_word(pbd::game_address::round_ordinal), boundary = pbd::fn_hook::current_tick.load();
		if (ordinal >= round_starts.size() || anchor == ~0u || boundary < anchor)
			return;
		const u32 offset = boundary - anchor + 1, bit = u32{1} << ordinal;
		if (offset >= inputs.size() || offset >= sync.size() || captured_round_mask.load(std::memory_order_acquire) & bit)
			return; // A round played again after a jump back keeps the start it has.
		round_starts[ordinal] = offset;
		captured_round_mask.fetch_or(bit, std::memory_order_release);
		event("round_start_captured", "", [&]
			{
				return event_fields{{"round", json_value::number(ordinal + 1)}, {"inputOffset", json_value::number(offset)}};
			});
	}
	catch (...)
	{
		pbd_replay_log.error("Round start unavailable; match playback continues.");
	}
}

// Takes the values a game start names. Returns why they cannot be used, or nothing.
std::string pbd::direct_match::state::load_capsule(const json_value& cap)
{
	if (!game)
		return "capsule_start_game";
	using pbd::replay_start::source;
	auto parsed = pbd::replay_start::read_capsule_start(cap, seed, external_inputs ? source::external : source::saved_game);
	if (!parsed.value)
		return std::move(parsed.error);
	auto& start = *parsed.value;
	allow_jinpachi = start.allow_jinpachi;
	choices = {start.left, start.right, start.stage};
	prior = start.prior;
	recorded_mob_batches = start.mob_batches;
	frame_counter = start.counter;
	carry_values = std::move(start.carry);
	placements = start.placements;
	player_ranks = start.ranks;
	player_records = start.records;
	player_looks = start.looks;
	handicaps = start.handicaps;
	throw_break = {};
	throw_break.add(0, start.throw_break);
	recorded_input_counter = start.input_counter;
	recorded_input_context = start.input_context;
	ordinal = start.ordinal;
	pre_ordinal = start.pre_ordinal;
	options = start.options;
	rounds_option = start.rounds_option;
	rules = start.rules;
	before_styles = std::move(start.before_styles);
	before_match = std::move(start.before_match);
	return {};
}

void pbd::direct_match::state::publish_notices(u32 scene, usz offset, const session_runtime::match_pass& view)
{
	if (!placements || external_inputs)
		return;
	using pbd::guest_memory::read;
	u32 pending = ~0u, native_round = ~0u, mode = 0, players = 0, humans = 0;
	view.read_pending_phase(pending);
	read(pbd::game_address::round_ordinal, native_round);
	std::array<bool, 2> drawn{}, promoted{};
	if (read(pbd::supported_game::game_mode_address, mode) && read(pbd::game_address::player_count, players) && read(pbd::game_address::human_mask, humans))
		for (u32 side = 0; side < 2; ++side)
			drawn[side] = pbd::game_profile::plate_drawn(mode, players, humans, side);
	for (u32 side = 0; side < 2; ++side)
	{
		u32 change = 0;
		promoted[side] = read(pbd::game_profile::change_address(side), change) && change == pbd::game_profile::change_promoted;
	}
	// The recorded first round call also excludes its reload before the next initializer increments the ordinal.
	// Both the input position and guest ordinal rewind with a scrub; no forward-only intro flag survives a seek.
	const bool first_intro = native_round == 0 && (!(captured_round_mask.load(std::memory_order_acquire) & 1) || offset < round_starts[0]);
	pbd::set_notices::publish(generation, pbd::replay_notices::compose(*placements, scene, pending, first_intro,
											  drawn, promoted, rank_screens.value_or(pbd::rank_stakes::game_values{}).stake));
}
