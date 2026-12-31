#include "Emu/PBD/core/replay/pbd_match_recording.h"

#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

#include <string_view>

namespace pbd::match_recording
{
	bool replay_recording_requested() noexcept
	{
		const char* text = pbd::configuration::current().find("PBD_MATCH_REPLAY_RECORD");
		return text && std::string_view(text) == "1";
	}

	classified_phase classify(u32 scene, u32 pending, bool round_closed, bool match_decided) noexcept
	{
		if (scene == supported_game::scene::pre_vs_load)
			return {phase::vs, true};
		if (!supported_game::battle_scene(scene))
			return {phase::loading, true};
		namespace battle_phase = supported_game::battle_phase;
		switch (pending)
		{
		case 0:
		case battle_phase::left_intro:
		case battle_phase::right_intro:
		case battle_phase::last_before_round_call:
			// The round load runs again between rounds. Its preparation does not repeat the first character intro.
			return {round_closed && scene == supported_game::scene::round_load ? phase::round_result : phase::character_intro, true};
		case battle_phase::round_call: return {phase::round_intro, true};
		case battle_phase::fight: return {phase::fight, true};
		case battle_phase::first_knockout:
		case battle_phase::middle_knockout:
		case battle_phase::last_knockout:
		case battle_phase::first_result:
		case battle_phase::second_result:
		case battle_phase::third_result:
		case battle_phase::last_result: return {phase::round_result, true};
		case battle_phase::round_exit:
			// Stock result handlers leave round_exit pending before the round load runs the next round, or before the round's play scene
			// exits a decided match. Both belong to the verified closed round; the terminal path additionally requires a committed
			// score.
			return round_closed && (scene == supported_game::scene::round_load || (scene == supported_game::scene::round_play && match_decided)) ?
			           classified_phase{phase::round_result, true} :
			           classified_phase{};
		default: return {};
		}
	}

	events lifecycle::reject(refusal reason) noexcept
	{
		m_active = false;
		m_refusal = reason;
		events output{};
		output.refused = reason;
		return output;
	}

	void lifecycle::emit(events& output, kind type, u32 boundary, winner outcome) const noexcept
	{
		output.values[output.count++] = {type, m_match, m_round, boundary, 0, m_score_left, m_score_right, outcome};
	}

	refusal lifecycle::observe_vs(events& output, const observation& o) noexcept
	{
		if (m_intro || m_round_open)
			return refusal::presentation_order;
		if (!m_vs)
		{
			m_vs = true;
			emit(output, kind::vs, o.boundary);
		}
		return refusal::none;
	}

	refusal lifecycle::observe_character_intro(events& output, const observation& o) noexcept
	{
		if (!m_vs || m_round)
			return refusal::presentation_order;
		if (!m_intro)
		{
			m_intro = true;
			emit(output, kind::intro, o.boundary);
		}
		return refusal::none;
	}

	refusal lifecycle::observe_round_intro(events& output, const observation& o) noexcept
	{
		if (!m_intro)
			return refusal::presentation_order;
		if (m_phase != phase::round_intro)
		{
			if (m_round_open || (m_phase != phase::character_intro && m_phase != phase::round_result))
				return refusal::round_order;
			if (m_round >= max_rounds)
				return refusal::round_limit;
			++m_round;
			m_round_open = true;
			m_round_fighting = false;
			emit(output, kind::round_start, o.boundary);
		}
		return refusal::none;
	}

	refusal lifecycle::observe_fight(events& output, const observation& o) noexcept
	{
		if (!m_round_open || (m_phase != phase::round_intro && m_phase != phase::fight))
			return refusal::round_order;
		if (!m_round_fighting)
		{
			m_round_fighting = true;
			emit(output, kind::round_fight, o.boundary);
		}
		m_last_fight = o.boundary;
		return refusal::none;
	}

	// The counts of the closed rounds, from the first observation that could read them. Until then nothing is known about who
	// won, and the match goes on.
	refusal lifecycle::score_rounds(events& output, const observation& o) noexcept
	{
		if (!m_unscored || !o.result_verified)
			return refusal::none;
		if (o.score_left < m_score_left || o.score_right < m_score_right ||
			o.score_left > m_rounds_to_win || o.score_right > m_rounds_to_win ||
			o.score_left - m_score_left > m_unscored || o.score_right - m_score_right > m_unscored)
			return refusal::score_invalid;
		// A decided round raises its winner's count; a draw raises both in the same update. The counts identify
		// a draw, not the round markers.
		if (o.score_left - m_score_left + o.score_right - m_score_right < m_unscored)
			return refusal::outcome_invalid;
		m_score_left = o.score_left;
		m_score_right = o.score_right;
		m_round_lost = m_round_lost || m_unscored > 1;
		m_unscored = 0;
		output.values[output.count++] = {kind::round_end, m_match, m_unscored_round, m_unscored_boundary, 0, m_score_left, m_score_right, winner::none};
		return refusal::none;
	}

	refusal lifecycle::observe_round_result(events& output, const observation& o) noexcept
	{
		if (m_phase != phase::round_result)
		{
			if (!m_round_open || !m_round_fighting || m_phase != phase::fight)
				return refusal::round_order;
			m_round_open = false;
			++m_unscored;
			m_unscored_round = m_round;
			m_unscored_boundary = m_last_fight;
		}
		return score_rounds(output, o);
	}

	refusal lifecycle::observe_match_end(events& output, const observation& o) noexcept
	{
		if (!m_vs || !m_intro || !m_round || m_round_open || m_phase != phase::round_result)
			return refusal::round_order;
		if (const auto reason = score_rounds(output, o); reason != refusal::none)
			return reason;
		if (m_unscored)
			return refusal::result_unverified;
		if ((o.result_verified || o.score_only) && (o.score_left != m_score_left || o.score_right != m_score_right))
			return refusal::score_invalid;
		// The confirmed rounds decide the match. The read at its end only has to agree with them, so one that failed
		// takes nothing away.
		const bool left = m_score_left == m_rounds_to_win, right = m_score_right == m_rounds_to_win;
		const winner decided = left && right ? winner::draw : left ? winner::left :
		                                                  right    ? winner::right :
		                                                             winner::none;
		if (decided == winner::none || (o.outcome != decided && (o.result_verified || o.outcome != winner::none)))
			return refusal::outcome_invalid;
		emit(output, kind::match_end, o.boundary, decided);
		m_active = false;
		m_complete = true;
		return refusal::none;
	}

	refusal lifecycle::observe_phase(events& output, const observation& o) noexcept
	{
		switch (o.native_phase)
		{
		case phase::loading: return m_intro || m_round_open ? refusal::presentation_order : refusal::none;
		case phase::vs: return observe_vs(output, o);
		case phase::character_intro: return observe_character_intro(output, o);
		case phase::round_intro: return observe_round_intro(output, o);
		case phase::fight: return observe_fight(output, o);
		case phase::round_result: return observe_round_result(output, o);
		case phase::match_end: return observe_match_end(output, o);
		default: return refusal::phase_unverified;
		}
	}

	events lifecycle::begin(u32 match, u32 boundary, u32 counter, u32 rounds_to_win, bool clean_loaded) noexcept
	{
		*this = lifecycle{};
		if (!clean_loaded || !match || match > 65535 || rounds_to_win < 1 || rounds_to_win > 5)
			return reject(refusal::clean_load_missing);
		m_match = match;
		m_origin = boundary;
		m_rounds_to_win = rounds_to_win;
		m_active = true;
		events output{};
		emit(output, kind::clean_start, boundary);
		output.values[0].counter = counter;
		return output;
	}

	void observation::battle(u32 scene, u32 word) noexcept
	{
		// Both fields fit beside the outcome. Never truncate an unknown phase into a known one.
		if (supported_game::battle_scene(scene) && word <= 0xff)
		{
			battle_scene = static_cast<std::uint8_t>(scene);
			pending = static_cast<std::uint8_t>(word);
		}
	}

	observation lifecycle::resolve(observation o) const noexcept
	{
		// A queued result may have closed the round since the exit or reload was sampled.
		if (o.battle_scene)
		{
			const auto classified = classify(o.battle_scene, o.pending, round_closed(), may_be_decided());
			o.native_phase = classified.value;
			o.phase_verified = classified.verified;
			o.battle_scene = 0;
		}
		return o;
	}

	events lifecycle::observe(const observation& sample) noexcept
	{
		const auto o = resolve(sample);
		if (o.reexecution)
			return {};
		if (!m_active)
			return reject(m_refusal == refusal::none ? refusal::not_active : m_refusal);
		if (!o.phase_verified)
			return reject(refusal::phase_unverified);
		if (o.boundary < m_origin || (m_observed && o.boundary <= m_last_boundary))
			return reject(refusal::boundary_order);
		if (o.boundary - m_origin >= max_ticks && !(o.native_phase == phase::match_end && o.boundary - m_origin == max_ticks))
			return reject(refusal::boundary_limit);
		events output{};
		// Rounds still without counts are scored before this update can open the next one.
		if (o.native_phase == phase::round_intro || o.native_phase == phase::fight)
			if (const auto reason = score_rounds(output, o); reason != refusal::none)
				return reject(reason);
		if (const auto reason = observe_phase(output, o); reason != refusal::none)
			return reject(reason);
		m_phase = o.native_phase;
		m_last_boundary = o.boundary;
		m_observed = true;
		return output;
	}
} // namespace pbd::match_recording
