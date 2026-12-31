#include "stdafx.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "pbd_direct_match_state.h"
#include "pbd_replay_capsule_start.h"
#include "pbd_replay_file_source.h"
#include "pbd_replay_standby.h"
#include "Emu/PBD/core/match/pbd_character_rule.h"
#include "Emu/PBD/core/match/pbd_rank_stakes.h"
#include "Emu/PBD/core/replay/pbd_replay_difference.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "Emu/PBD/emulator/game/pbd_anchor_dump.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"
#include "Emu/PBD/emulator/match/pbd_character_rule_native.h"
#include "Emu/PBD/emulator/game/pbd_supported_executable.h"
#include "Emu/System.h"

#include <algorithm>
#include <string_view>

using namespace pbd::direct_match_detail;

namespace
{
	// Why this process cannot start a recorded game at all, or null.
	const char* process_refusal()
	{
		if (!pbd::supported_executable::running())
			return "replay_game_version";
		if (pbd::anchor_dump::replay_refuses_test_switches())
			return "replay_test_switches";
		return nullptr;
	}

	event_fields configured_fields(u64 generation, u32 available_rounds, bool per_frame_sync, bool exact_hashes, const std::string& recorded_by)
	{
		return {{"runtimeGeneration", json_value::number(generation)},
			{"availableRounds", json_value::number(available_rounds)},
			{"perFrameSync", json_value::boolean(per_frame_sync)},
			{"playback", json_value::string(exact_hashes ? "exact" : "inputs")},
			{"recordedBy", json_value::string(recorded_by)}};
	}

	event_fields capsule_start_fields(u64 generation, u32 source_game, bool preserve_ambient)
	{
		return {{"runtimeGeneration", json_value::number(generation)},
			{"sourceGame", json_value::number(source_game)},
			{"liveInputs", json_value::boolean(true)},
			{"ambientGeneratorLocal", json_value::boolean(preserve_ambient)}};
	}
} // namespace

// Names why no game was configured, once in the log and as the code refusal() gives the launcher. A system error's own
// text can hold a path, so only the log has it.
bool pbd::direct_match::refuse_start(std::string_view reason) noexcept
{
	pbd_replay_log.error("Recorded game refused: %s", reason);
	const bool code = !reason.empty() && reason.size() < m_refusal.size() &&
	                  reason.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") == std::string_view::npos;
	const std::string_view given = code ? reason : "replay_start_failed";
	m_refusal.fill(0);
	std::copy(given.begin(), given.end(), m_refusal.begin());
	return false;
}

// One object at a time supplies the emulator's replay or watched game.
bool pbd::direct_match::take_game(std::unique_ptr<state> game)
{
	auto* empty = static_cast<pbd::direct_match*>(nullptr);
	data = std::move(game);
	if (!active.compare_exchange_strong(empty, this))
	{
		data.reset();
		return false;
	}
	pbd::character_rule::configure(data->generation, !data->allow_jinpachi);
	return true;
}

void pbd::direct_match::give_game_back() noexcept
{
	auto* self = this;
	active.compare_exchange_strong(self, nullptr);
	data.reset();
}

bool pbd::direct_match::configure(u64 generation, bool isolated, u32 seed) noexcept
{
	if (live_inputs())
		return (data->generation == generation && data->seed == seed && isolated) || refuse_start("replay_start_conflict");
	if (!requested())
		return true;
	const auto* path = game_path();
	if (pbd::replay_standby::requested())
		return (isolated && !seed && !path) || refuse_start("replay_start_conflict");
	try
	{
		return configure_file(generation, isolated, seed, path ? std::filesystem::path(path) : std::filesystem::path{}, {});
	}
	catch (...)
	{
		return refuse_start("replay_file_path");
	}
}
bool pbd::direct_match::configure_file(u64 generation, bool isolated, u32 seed,
	const std::filesystem::path& source, std::string_view expected_sha256) noexcept
{
	try
	{
		if (data || !isolated || !seed)
			return refuse_start("replay_start_conflict");
		if (!source.is_absolute() || source.extension() != ".pbdreplay")
			return refuse_start("replay_file_path");
		if (const char* refusal = process_refusal())
			return refuse_start(refusal);
		auto parsed = pbd::replay_game_file::read_file(source, expected_sha256);
		if (!parsed.value)
			return refuse_start(parsed.error);
		auto s = std::make_unique<state>();
		s->generation = generation;
		s->seed = seed;
		s->game = parsed.value->number;
		s->final_score = parsed.value->final_score;
		if (const auto refusal = s->load_capsule(parsed.value->capsule); !refusal.empty())
			return refuse_start(refusal);
		for (const auto& input : parsed.value->inputs)
			s->inputs.push_back({input.segment, input.counter, input.words});
		s->sync = std::move(parsed.value->sync);
		const auto battle = std::find_if(s->sync.begin(), s->sync.end(), [](const auto& fact)
			{
				return pbd::supported_game::battle_scene(fact.scene);
			});
		s->first_battle_input = static_cast<u32>(std::distance(s->sync.begin(), battle));
		s->player_names = std::move(parsed.value->names);
		s->rank_screens = parsed.value->rank_screens;
		for (const auto& cap : parsed.value->rounds)
		{
			s->round_starts[cap.number - 1] = cap.ready.input_offset;
			s->captured_round_mask.fetch_or(u32{1} << (cap.number - 1));
			// Rounds come in input order.
			if (cap.throw_break && !s->throw_break.add(cap.ready.input_offset, *cap.throw_break))
				return refuse_start("replay_round_throw_break");
		}
		s->exact_hashes = pbd::replay_difference::exact_requested();
		if (!take_game(std::move(s)))
			return refuse_start("replay_start_conflict");
		data->event("configured", "",
			configured_fields, generation, data->captured_round_mask.load(), !data->sync.empty(), data->exact_hashes, parsed.value->emulator);
		return true;
	}
	catch (...)
	{
		give_game_back();
		return refuse_start(pbd::current_exception_text());
	}
}
bool pbd::direct_match::live_inputs() const noexcept
{
	return data && data->external_inputs;
}

u32 pbd::direct_match::start_boundary() const noexcept
{
	return data && data->redirected && !data->failed ? data->anchor : ~0u;
}

bool pbd::direct_match::configure_capsule_start(
	u64 generation, bool isolated, u32 seed, u32 source_game, std::string_view capsule, bool preserve_ambient) noexcept
{
	try
	{
		if ((preserve_ambient && !pbd::session_mode::spectator_paired_start()) || !pbd::session_mode::spectator_capsule_start() || data || !isolated ||
			!generation || !seed || !source_game || source_game > 65535)
			return refuse_start("replay_start_conflict");
		if (const char* refusal = process_refusal())
			return refuse_start(refusal);
		const auto parsed = pbd::replay_start::parse_capsule(capsule);
		if (!parsed.value)
			return refuse_start(parsed.error);
		auto s = std::make_unique<state>();
		s->generation = generation;
		s->seed = seed;
		s->game = source_game;
		s->external_inputs = true;
		s->preserve_ambient = preserve_ambient;
		if (const auto refusal = s->load_capsule(*parsed.value); !refusal.empty())
			return refuse_start(refusal);
		if (!s->recorded_input_context)
			return refuse_start("capsule_start_input_clock");
		s->rank_screens = pbd::rank_stakes::read_values(parsed.value->find("rankScreens"));
		if (!take_game(std::move(s)))
			return refuse_start("replay_start_conflict");
		data->event("capsule_start_configured", "", capsule_start_fields, generation, source_game, data->preserve_ambient);
		return true;
	}
	catch (...)
	{
		give_game_back();
		return refuse_start(pbd::current_exception_text());
	}
}

bool pbd::direct_match::start(ppu_thread& owner, u32 boundary) noexcept
{
	if (!data || data->started)
		return true;
	auto& s = *data;
	try
	{
		s.started = true;
		s.accepted = std::chrono::steady_clock::now();
		const char* why = "stock_resource_initializer_request";
		if (boundary || pbd::fn_hook::current_pass.load())
			return s.refuse(why);
		if (!pbd::replay_native::service_owner(owner, s.generation, &why))
			return s.refuse(why);
		const state::owner_run run(s, owner);
		if (!pbd::replay_native::can_prepare_resources(owner, s.generation, s.choices, &why))
			return s.refuse(why);
		if (!s.carry(owner, s.pre_ordinal))
			return s.refuse("native_start_carry");
		if (!pbd::fn_hook::begin_direct_match_epoch(owner, s.seed, s.prior))
			return s.refuse("native_start_epoch");
		if (!pbd::replay_native::prepare_resources(owner, s.generation, s.choices, &why))
			return s.refuse(why);
		s.begin_loading();
		s.event("resource_initializer_requested");
		return !s.failed;
	}
	catch (...)
	{
		return s.refuse("direct_start_exception");
	}
}
