// A replay driven without a player: the text file whose inputs it plays, the control actions that stand in for a
// controller, and the audit of Take Control's restores. Only diagnostic builds compile this file.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/replay/pbd_replay_session.h"
#include "Emu/PBD/core/input/pbd_input_script_format.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/practice/pbd_throw_break_moves.h"
#include "Emu/PBD/core/session/pbd_diagnostic_harness.h"
#include "Emu/PBD/core/util/pbd_env_parse.h"
#include "Emu/PBD/emulator/session/pbd_setup_checks.h"

using namespace pbd::session_runtime;

namespace
{
	// The actions PBD_REPLAY_CONTROL_TEST can name, as <boundary>:<name><value>=<word>. Some need no value.
	struct action_name
	{
		std::string_view name;
		char kind;
		bool needs_value;
	};
	constexpr action_name action_names[]{
		{"pause", 'p', true},
		{"step", 's', true},
		{"speed", 'v', true},
		{"take", 't', true},
		{"pad", 'w', true},
		{"tk", 'k', true},
		{"null", 'u', true},
		{"l3", 'l', false},
		{"r3", 'h', false},
		{"again", 'g', false},
		{"rewind", 'g', false},
		{"return", 'r', false},
		{"end", 'e', false},
		{"seek", 'x', true},
		{"seekto", 'y', true},
		{"round", 'o', true},
		{"control", 'c', true},
	};

	replay_script::action read_action(const std::string& text)
	{
		replay_script::action a;
		char name[8]{};
		int value = 0;
		unsigned word = 0;
		const auto token = std::string_view(text).substr(text.find(':') + 1);
		const int got = token == "l3" || token == "r3" ? std::sscanf(text.c_str(), "%u:%7[a-z3]", &a.boundary, name) :
		                                                std::sscanf(text.c_str(), "%u:%7[a-z]%d=%u", &a.boundary, name, &value, &word);
		const auto known = std::find_if(std::begin(action_names), std::end(action_names), [&](const action_name& action)
			{
				return action.name == name;
			});
		require(got >= 2 && known != std::end(action_names) && (got >= 3 || !known->needs_value), "replay_control_test_invalid");
		a.kind = known->kind;
		require((a.kind != 't' && a.kind != 'k' && a.kind != 'u') || (value >= 0 && value <= 2 && word <= 0xffff), "replay_control_test_invalid");
		require(a.kind != 'u' || value == 1 || value == 2, "replay_control_test_invalid");
		require(a.kind != 'w' || (value >= 0 && value <= 0xffff), "replay_control_test_invalid");
		a.value = value;
		a.word = static_cast<u16>(word);
		return a;
	}

	void read_actions(rollback_engine& engine)
	{
		const auto test = pbd::diagnostic_harness::find_native(engine.configuration, "PBD_REPLAY_CONTROL_TEST");
		if (!test || !*test)
			return;
		const auto text = pbd::env::to_utf8(test);
		for (usz pos = 0; pos < text.size();)
		{
			const usz end = std::min(text.find(',', pos), text.size());
			engine.diagnostic.replay.actions.push_back(read_action(text.substr(pos, end - pos)));
			pos = end + 1;
		}
		pbd_session_log.warning("Replay: %u scripted action(s).", engine.diagnostic.replay.actions.size());
	}

	void read_inputs(rollback_engine& engine, replay_playback& playback, const pbd::env::native_char* path)
	{
		fs::file in(pbd::env::to_utf8(path));
		require(!!in, "session_replay_unreadable");
		const auto bytes = in.size();
		require(bytes <= pbd::input_script::maximum_legacy_bytes, "session_replay_too_large");
		std::string text;
		text.resize(bytes);
		require(in.read(text.data(), text.size()) == text.size(), "session_replay_short_read");
		auto parsed = pbd::input_script::parse_legacy(text);
		if (parsed.error)
			pbd_session_log.error("Session replay line %u: %s", parsed.line, parsed.error);
		require(!parsed.error, parsed.error ? parsed.error : "session_replay_invalid");
		engine.diagnostic.replay.inputs = std::move(parsed.inputs);
		playback.replay.sync = std::move(parsed.sync);
		playback.replay.session_replay = true;
	}

	// PBD_REPLAY_FAST_TO=<match>,<frame>, at PBD_REPLAY_FAST_RATE Hz.
	void configure_fast_forward(rollback_engine& engine, replay_playback& playback)
	{
		const auto to = engine.configuration.find_native("PBD_REPLAY_FAST_TO");
		if (!to || !*to)
			return;
		auto& fast = playback.replay.fast;
		std::array<u32, 2> fields{};
		require(pbd::env::parse_decimal_fields(to, fields) && fields[0] >= 1, "replay_fast_to_invalid");
		fast.to_match = fields[0];
		fast.to_frame = fields[1];
		if (const auto rate = engine.configuration.find_native("PBD_REPLAY_FAST_RATE"); rate && *rate)
			require(pbd::env::parse_u32_decimal(rate, fast.rate) && fast.rate >= 60 && fast.rate <= 600, "replay_fast_rate_invalid");
		start_replay_fast(engine.pacing, playback);
		pbd_session_log.warning("Replay: fast forward at %u Hz with the sound off to frame %u of match %u.", fast.rate, fast.to_frame, fast.to_match);
	}

	void run_action(replay_steps& steps, const replay_script::action& a)
	{
		using pbd::replay_takeover::phase;
		auto& script = steps.engine.diagnostic.replay;
		auto& takeover = steps.playback.takeover;
		const auto take_side = [&](u32 side)
		{
			if (steps.fighting_now)
				steps.start_takeover(side);
			else
				steps.arm_takeover(side);
		};
		switch (a.kind)
		{
		case 'p':
			steps.set_pause(true);
			script.resume_at = session_clock::now() + std::chrono::milliseconds(std::max(a.value, 0));
			break;
		case 's':
			steps.set_pause(true);
			script.steps = static_cast<u32>(std::max(a.value, 0));
			break;
		case 'v': steps.set_speed(a.value); break;
		case 'w':
			script.pad = static_cast<u16>(a.value);
			steps.read_pad();
			break;
		case 't':
			steps.take(static_cast<u32>(a.value));
			script.fighter = a.value ? std::optional(a.word) : std::nullopt;
			break;
		case 'k':
			takeover.null_input = false;
			script.fighter = a.word;
			take_side(static_cast<u32>(a.value));
			break;
		case 'u':
			takeover.null_input = true;
			script.fighter.reset();
			take_side(static_cast<u32>(a.value));
			break;
		case 'l':
		case 'h':
			// A named click goes through the viewer, including its intro auto-start and release rules.
			steps.viewer_action(0);
			steps.viewer_action(a.kind == 'l' ? pbd::pad_bits::l3 : pbd::pad_bits::r3);
			steps.viewer_action(0);
			break;
		case 'e':
			if (takeover.phase == phase::controlling)
				steps.show_prompt();
			break;
		case 'g':
			if (takeover.phase >= phase::controlling)
				steps.try_again();
			else
				script.answer = pbd::replay_takeover::action::again;
			break;
		case 'r':
			if (takeover.phase == phase::end_prompt)
				steps.return_to_replay();
			else
				script.answer = pbd::replay_takeover::action::back;
			break;
		case 'x': steps.seek_by(a.value); break;
		case 'y': steps.seek_to(static_cast<u32>(std::max(a.value, 0))); break;
		case 'o': steps.go_to_round(static_cast<u32>(std::max(a.value, 0))); break;
		case 'c': steps.take_over(static_cast<u32>(a.value)); break;
		}
	}
} // namespace

void pbd::session_runtime::diagnostic_hooks::configure_replay_script(rollback_engine& engine, replay_playback& playback)
{
	auto& script = engine.diagnostic.replay;
	if (const auto path = engine.configuration.find_native("PBD_SESSION_REPLAY"); path && *path)
	{
		read_inputs(engine, playback, path);
		configure_fast_forward(engine, playback);
	}
	if (const auto end = engine.configuration.find_native("PBD_REPLAY_END_INDEX"); end && *end)
		require(pbd::env::parse_u32_decimal(end, script.end_index) && script.end_index && script.end_index <= engine.rows.extent(), "replay_end_index_invalid");
	read_actions(engine);
}

void pbd::session_runtime::diagnostic_hooks::choose_script_input(boundary& call, u32 index, update_sample& row)
{
	auto& engine = call.engine;
	auto& playback = call.playback;
	auto& script = engine.diagnostic.replay;
	if (!playback.replay.session_replay || call.match.peer.enabled)
		return;
	// The value in force at this tick's offset in its segment.
	u32 p1 = 0, p2 = 0;
	if (const auto it = script.inputs.find(engine.session.segments.number); it != script.inputs.end() && index >= engine.session.segments.index)
	{
		const u32 offset = index - engine.session.segments.index;
		const auto& changes = it->second;
		auto at = std::upper_bound(changes.begin(), changes.end(), offset, [](u32 o, const std::array<u32, 3>& c)
			{
				return o < c[0];
			});
		if (at != changes.begin())
		{
			--at;
			p1 = (*at)[1];
			p2 = (*at)[2];
		}
	}
	// A side this PC's controller took (replay controls): its input from the controller, without START and SELECT (the
	// replay's own buttons); the other side keeps the recording.
	if (playback.replay.control_port && !playback.takeover.null_input)
	{
		// Replay rows carry injected words the throw break rule reads ahead, so this mask touches only START and SELECT.
		static_assert(pbd::throw_break::keeps_fight_buttons(pad_bits::start | pad_bits::select));
		u32 word = scripted_fighter(engine, playback.replay.pad) & ~u32{pad_bits::start | pad_bits::select};
		if (playback.replay.takeover && (playback.replay.pad & pad_bits::select))
			word &= ~u32{pad_bits::cross | pad_bits::circle}; // SELECT + Cross and SELECT + Circle are the takeover's
		auto& taken = playback.replay.control_port == 1 ? p1 : p2;
		if (playback.takeover.capture_pending && playback.takeover.start == index)
			playback.takeover.recorded_word = static_cast<u16>(taken);
		taken = word;
	}
	row.raw = {static_cast<u16>(p1), static_cast<u16>(p2)};
	if (playback.replay.controls)
		for (usz side = 0; side < 2; side++)
			playback.replay.viewer_history[side].update(index, row.raw[side]);
	if (script.values.empty())
		script.values.assign(engine.rows.extent(), 0);
	if (!engine.reexecution.active() && index < script.values.size())
		script.values[index] = p1 | (p2 << 16);
}

u16 pbd::session_runtime::diagnostic_hooks::scripted_pad(const rollback_engine& engine, u16 live)
{
	return engine.diagnostic.replay.pad.value_or(live);
}

u16 pbd::session_runtime::diagnostic_hooks::scripted_fighter(const rollback_engine& engine, u16 live)
{
	return engine.diagnostic.replay.fighter.value_or(live);
}

bool pbd::session_runtime::diagnostic_hooks::scripted_replay_actions(replay_steps& steps)
{
	auto& script = steps.engine.diagnostic.replay;
	const auto& takeover = steps.playback.takeover;
	while (script.next < script.actions.size() && script.actions[script.next].boundary <= steps.index)
	{
		run_action(steps, script.actions[script.next++]);
		if (steps.engine.session.pending_end == guard_failed)
			return false;
		if (takeover.redispatch)
			return true;
	}
	if (script.answer && steps.playback.replay.takeover && takeover.phase == pbd::replay_takeover::phase::end_prompt)
	{
		if (*std::exchange(script.answer, std::nullopt) == pbd::replay_takeover::action::again)
			steps.try_again();
		else
			steps.return_to_replay();
	}
	return takeover.redispatch;
}

bool pbd::session_runtime::diagnostic_hooks::scripted_replay_release(replay_steps& steps, u32 polls)
{
	auto& script = steps.engine.diagnostic.replay;
	if (steps.playback.takeover.phase == pbd::replay_takeover::phase::end_prompt)
		return false;
	if (script.resume_at != session_clock::time_point{} && session_clock::now() >= script.resume_at)
	{
		script.resume_at = {};
		steps.set_pause(false);
		return true;
	}
	if (!script.steps || polls % 10 != 9)
		return false;
	if (*script.steps)
	{
		--*script.steps;
		steps.playback.replay.step = true;
	}
	else
	{
		script.steps.reset();
		steps.set_pause(false);
	}
	return true;
}

void pbd::session_runtime::diagnostic_hooks::forget_scripted_release(rollback_engine& engine)
{
	engine.diagnostic.replay.resume_at = {};
	engine.diagnostic.replay.steps.reset();
}

u32 pbd::session_runtime::diagnostic_hooks::replay_end_index(const rollback_engine& engine)
{
	return engine.diagnostic.replay.end_index;
}
