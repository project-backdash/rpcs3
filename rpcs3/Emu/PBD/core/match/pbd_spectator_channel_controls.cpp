// The launcher's controls (spectator-control-N.json): the games of the set, what the screen shows and the end of the watch.

#include "Emu/PBD/core/match/pbd_spectator_local_channel.h"

#include "Emu/PBD/core/match/pbd_corner_chat.h"
#include "Emu/PBD/core/match/pbd_player_name.h"
#include "Emu/PBD/core/match/pbd_rematch_json.h"
#include "Emu/PBD/core/match/pbd_set_length.h"
#include "Emu/PBD/core/practice/pbd_throw_break_record.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

namespace pbd::spectator
{
	using pbd::json::is;
	using pbd::json::json_kind;
	using pbd::json::number32;

	namespace
	{
		constexpr u32 maximum_serial = 131072;
		// How far a watch may be said to run behind the players: one minute.
		constexpr u32 maximum_delay_frames = 3600;
		constexpr const char* retired_rule = pbd::throw_break::retired_refusal;

		// Whether a control names the game `number`.
		bool names_game(const value& root, u32 number)
		{
			u32 game = 0;
			return number32(root.find("gameNumber"), 1, pbd::set_length::max_games, game) && game == number;
		}

		bool is_boolean(const value* item)
		{
			return item && item->kind == json_kind::boolean;
		}
	} // namespace

	bool local_channel::poll_control(const read_options& actual_options, std::chrono::steady_clock::time_point now)
	{
		if (!healthy())
			return false;
		if (!m_reports.poll())
			return refuse("report_publish_failed");
		if (m_pending_start)
		{
			if (game_active())
				return true;
			if (!apply_control(*m_pending_start, actual_options, now))
				return false;
			m_pending_start.reset();
			m_controls.take();
			return true;
		}
		const auto text = m_controls.next();
		if (!text.value)
			return text.error == "unavailable" || refuse("control_invalid");
		auto parsed = pbd::json::json_parser(*text.value).parse();
		if (!parsed.value)
			return refuse("control_invalid");
		const auto& root = *parsed.value;
		u64 serial = 0;
		if (!is(root.find("schema"), "pbd-spectator-control-1") || !is(root.find("generation"), std::to_string(m_identity.generation)) ||
			!is(root.find("bindingDigest"), hex(m_identity.binding)) || !pbd::json::number(root.find("serial"), 1, maximum_serial, serial) ||
			serial != m_controls.taken() + 1)
			return refuse("control_binding_mismatch");
		// The source can start another game while the watch is still playing the tail it announced.
		// Keep this serial pending until finish_game has read the exit and can check the successor.
		if (m_end && game_active() && is(root.find("type"), "begin_game"))
		{
			m_pending_start = std::move(parsed.value);
			return true;
		}
		if (!apply_control(root, actual_options, now))
			return false;
		m_controls.take();
		return true;
	}

	bool local_channel::apply_control(const value& root, const read_options& actual_options,
		std::chrono::steady_clock::time_point now)
	{
		const auto* type = root.find("type");
		const bool of_game = is(type, "end_game") || is(type, "game_picks") || is(type, "game_witness");
		// After a drawn game the lobby replays it under its own number. This watch goes on with the load that starts the
		// replay; markers of a replay that starts any other way end it with draw_replay.
		if (drawn() && (of_game || (is(type, "begin_game") && !root.find("load"))))
			return close("draw_replay");
		if (is(type, "stop"))
		{
			m_ending = ending::stopped;
			draw_end();
			return true;
		}
		if (is(type, "begin_game"))
			return begin_game(root, actual_options);
		if (is(type, "game_witness"))
			return name_round(root);
		if (is(type, "end_game"))
			return end_game(root);
		if (is(type, "game_picks"))
			return report_picks(root);
		if (is(type, "presentation"))
			return change_presentation(root);
		if (is(type, "chat"))
			return add_chat(root);
		if (is(type, "waiting"))
			return keep_waiting(root, now);
		if (is(type, "watch_ui"))
			return change_ui(root);
		return refuse("unknown_control");
	}

	const char* local_channel::read_game_start(const value& root, game_start& out) const
	{
		out.first = m_phase == game_phase::before_first;
		out.capsule = out.first && !m_identity.start_capsule.empty();
		if (const auto* epoch = root.find("capsuleRematchEpoch"))
			if (!out.capsule || !pbd::json::number(epoch, 0, pbd::rematch::max_serial - 1, out.capsule_epoch))
				return "capsule_rematch_epoch_invalid";

		const u32 expected_number = out.capsule ? m_identity.capsule_game : may_follow(m_game) && names_game(root, m_game) ? m_game :
		                                                                                                                     next_game();
		const bool next = between_games() && names_game(root, expected_number);
		u32 counter = 0;
		const bool placed = number32(root.find("originBoundary"), 0, maximum_boundary, out.origin) &&
		                    number32(root.find("originCounter"), 0, 0xffffffffu, counter);
		const bool clean_start = !out.origin && counter == clean_start_counter();
		const bool right_place = out.capsule ? out.origin == m_identity.watch_game_origin : !out.first || clean_start;
		const char* kind = out.capsule ? "capsule_start" : out.first ? "clean_character_select" :
		                                                               "natural_vs";
		u32 rounds = 0;
		if (!next || !placed || !right_place || !is(root.find("kind"), kind) || !read_picks(root, out.reported) ||
			!number32(root.find("roundsPerGame"), pbd::set_length::rounds_per_game, pbd::set_length::rounds_per_game, rounds))
			return "game_control_unverified";
		out.number = expected_number;
		if (const auto* base = root.find("segmentBase"))
			if (!number32(base, 0, pbd::lobby_set::max_segment_base, out.segment_base))
				return "game_control_unverified";
		if (out.capsule && out.segment_base != m_identity.segment_base)
			return "spectator_capsule_identity_mismatch";

		if (const auto* item = root.find("nativeRound"))
		{
			out.round = read_native_round(*item);
			if (!out.round)
				return "native_round_control_invalid";
		}
		const auto* named_later = root.find("roundWitnessRequired");
		if (named_later && (!is_boolean(named_later) || !named_later->truth || !m_identity.applied))
			return "native_round_control_invalid";
		out.check = named_later ? round_check::from_later : out.round ? round_check::from_begin :
		                                                                round_check::none;

		// The throw break rule the game runs with, as the players' game_started names it (none when absent); a capsule's game
		// names it in its capsule too, and both must agree, or the watcher would run another game.
		const auto* rule = root.find(pbd::throw_break::record_key);
		if (pbd::throw_break::retired_record(rule))
			return retired_rule;
		const auto throw_break = pbd::throw_break::read_record(rule);
		if (!throw_break)
			return "game_control_unverified";
		if (out.capsule && *throw_break != m_identity.capsule_throw_break)
			return "spectator_capsule_identity_mismatch";
		out.throw_break = *throw_break;

		if (!out.first && out.check != m_round_check)
			return "native_round_contract_changed";
		return nullptr;
	}

	bool local_channel::accept_rematch(const value& root, u32 game, bool round_required, const read_options& actual)
	{
		const auto* item = root.find("load");
		if (!item)
			return (!m_rematch_epoch && game != m_game) || refuse("rematch_load_missing");
		const auto load = pbd::rematch::read_load(item);
		pbd::rematch::options options;
		if (!actual || !actual(options))
			return refuse("rematch_options_unverified");
		const bool unscored = m_phase == game_phase::unscored;
		if (!load || !round_required || (m_phase != game_phase::ended && m_phase != game_phase::drawn && !unscored) || !m_applied_picks || !m_end ||
			*m_end != m_consumed || m_rematch)
			return refuse("rematch_tail_unverified");
		const pbd::rematch::sealed_state previous{m_game, m_consumed, m_rematch_epoch,
			{{m_applied_picks->left, m_applied_picks->right}, m_applied_picks->stage}, options};
		// Without a score, a load of the same game number is the replay of a draw.
		const bool replayed = drawn() || (unscored && load->next_game == m_game);
		if (load->next_game != game || pbd::rematch::validate(*load, previous, replayed) != pbd::rematch::error::none)
			return refuse("rematch_load_changed");
		m_rematch = std::pair{*load, previous};
		m_rematch_epoch = load->epoch;
		return true;
	}

	void local_channel::read_ranks(const value& root)
	{
		// The stock Ranked screens, as the players' game_started recorded them; display only, so a malformed value shows none.
		const auto* screens = root.find("rankScreens");
		m_rank_screens = screens ? pbd::rank_stakes::read_values(screens) : std::nullopt;
		const auto* profiles = root.find("rankProfiles");
		m_rank_profiles.reset();
		if (!profiles || profiles->kind != json_kind::object)
			return;
		auto& players = m_rank_profiles.emplace();
		const std::array sides{profiles->find("left"), profiles->find("right")};
		for (std::size_t side = 0; side < sides.size(); ++side)
		{
			if (!sides[side])
				continue;
			auto& player = players[side];
			if (const auto* ranks = sides[side]->find("ranks"))
				player.ranks = pbd::set_channel::read_rank_table(ranks).value_or(std::vector<pbd::set_channel::rank_group>{});
			else
				number32(sides[side]->find("rank"), 0, pbd::set_channel::max_rank, player.rank);
		}
	}

	void local_channel::clear_game_presentation(u32 game)
	{
		m_fights = fights::none_yet;
		m_presentation.native_game = game;
		m_presentation.native_through = 0;
		m_presentation.sync_mask = 0;
		m_presentation.history = {};
		m_presentation.history_count = {};
		// The game the watch waited for has begun: its inputs, not the waiting control, keep the watch going now.
		m_presentation.notice.clear();
		m_presentation.waiting_title.clear();
		m_presentation.waiting_text.clear();
		m_alive_at.reset();
	}

	bool local_channel::begin_game(const value& root, const read_options& actual_options)
	{
		game_start start;
		if (const char* fault = read_game_start(root, start))
			return refuse(fault);
		if (!start.capsule)
		{
			if (!accept_rematch(root, start.number, start.check != round_check::none, actual_options))
				return false;
		}
		else if (root.find("load"))
			return refuse("capsule_rematch_load_unexpected");
		else
			m_rematch_epoch = start.capsule_epoch;

		m_load.reset();
		if (m_rematch)
		{
			m_load = m_rematch->first;
			if (start.reported && !keeps(*m_load, *start.reported))
				return refuse("rematch_picks_changed");
			// A repick's chooser picks in the select, so its game is known in full only at the intro.
			if (!m_load->repick)
				start.reported = fixed_picks();
		}
		if (!m_identity.in_game && (!start.reported || *start.reported != fixed_picks()))
			return refuse("game_control_unverified");

		m_round_check = start.check;
		m_expected_round = start.round;
		m_reported_picks = start.reported;
		m_applied_picks.reset();
		read_ranks(root);
		m_throw_break = start.throw_break;
		m_game = start.number;
		++m_games_begun;
		m_origin = start.origin;
		m_segment_base = start.segment_base;
		m_receipt = m_consumed = m_checked = start.capsule ? m_identity.watch_first_frame : 0;
		m_end.reset();
		m_next_game_packet = false;
		m_posted_pad.reset();
		m_phase = game_phase::opening;
		clear_game_presentation(start.number);
		draw();
		return true;
	}

	bool local_channel::name_round(const value& root)
	{
		const auto* item = root.find("nativeRound");
		const auto round = item ? read_native_round(*item) : std::nullopt;
		if (!game_active() || m_round_check != round_check::from_later || !round || !names_game(root, m_game))
			return refuse("native_round_control_invalid");
		if (m_expected_round && *m_expected_round != *round)
			return refuse("native_round_start_mismatch");
		// A selection stream's game_started may fill in the throw break setting begin_game could not name, never change
		// it.
		const auto* rule = root.find(pbd::throw_break::record_key);
		if (pbd::throw_break::retired_record(rule))
			return refuse(retired_rule);
		const auto throw_break = pbd::throw_break::read_record(rule);
		if (!throw_break || (throw_break->any() && m_throw_break.any() && *throw_break != m_throw_break))
			return refuse("native_round_control_invalid");
		if (throw_break->any())
			m_throw_break = *throw_break;
		m_expected_round = round;
		return true;
	}

	bool local_channel::end_game(const value& root)
	{
		u32 final = 0;
		if (!game_active() || !names_game(root, m_game) || !number32(root.find("finalFrame"), m_receipt, maximum_frames, final) ||
			(m_end && *m_end != final) || (m_next_game_packet && final != m_receipt))
			return refuse("end_watermark_mismatch");
		m_end = final;
		return true;
	}

	bool local_channel::report_picks(const value& root)
	{
		// The lobby's agreed picks for the watched game. A cross-check only: after the intro they must equal what the
		// game applied.
		std::optional<picks> reported;
		if (!m_game || !names_game(root, m_game) || !read_picks(root, reported) || !reported)
			return refuse("game_picks_invalid");
		if ((!m_identity.in_game && *reported != fixed_picks()) || (m_applied_picks && *reported != *m_applied_picks) ||
			(m_reported_picks && *reported != *m_reported_picks) || (m_load && !keeps(*m_load, *reported)))
			return refuse("game_picks_mismatch");
		m_reported_picks = reported;
		return true;
	}

	bool local_channel::change_presentation(const value& root)
	{
		const auto *hidden = root.find("hidden"), *catch_up = root.find("catchUp");
		const auto *mode = root.find("mode"), *score = root.find("score");
		const bool broadcast = is(mode, "broadcast"), analyze = is(mode, "analyze");
		if (!is_boolean(hidden) || !is_boolean(catch_up) || (!is(mode, "watch") && !broadcast && !analyze) ||
			!number32(root.find("delayFrames"), 0, maximum_delay_frames, m_presentation.delay_frames))
			return refuse("presentation_invalid");
		for (const auto& [key, name] : {std::pair{"leftName", &m_presentation.left_name}, std::pair{"rightName", &m_presentation.right_name}})
		{
			const auto* given = root.find(key);
			*name = pbd::player_name::shown(given);
			if (name->empty() && !is(given, ""))
				leave_out("player name");
		}
		// A score that cannot be read leaves the last one up.
		u32 left_score = 0, right_score = 0;
		if (score && number32(score->find("left"), 0, pbd::set_length::max_first_to, left_score) &&
			number32(score->find("right"), 0, pbd::set_length::max_first_to, right_score))
		{
			m_presentation.left_score = left_score;
			m_presentation.right_score = right_score;
		}
		else
			leave_out("set score");
		m_presentation.hidden = hidden->truth;
		m_presentation.catch_up = catch_up->truth;
		m_presentation.mode = broadcast ? view_mode::broadcast : analyze ? view_mode::analyze :
		                                                                   view_mode::watch;
		draw();
		if (broadcast)
			pbd::corner_chat::clear();
		return true;
	}

	bool local_channel::add_chat(const value& root)
	{
		const auto* visible = root.find("visible");
		bool left_out = false;
		const auto messages = pbd::corner_chat::read_additions(root.find("additions"), left_out);
		if (!is_boolean(visible) || !messages)
		{
			leave_out("chat update");
			return true;
		}
		if (left_out)
			leave_out("chat line");
		if (!pbd::corner_chat::publish(m_native_generation, visible->truth && m_presentation.mode != view_mode::broadcast && !m_presentation.hidden, *messages))
			leave_out("chat update");
		return true;
	}

	bool local_channel::keep_waiting(const value& root, std::chrono::steady_clock::time_point now)
	{
		// A between-games marker. One naming the game this watch waits for moves the input deadline; other game numbers
		// change nothing.
		u32 game = 0;
		const auto* phase = root.find("phase");
		const bool between = is(phase, "between_games");
		if (!number32(root.find("gameNumber"), 1, pbd::set_length::max_games, game) || (!between && !is(phase, "next_game")))
			return refuse("waiting_invalid");
		if (may_follow(game) && between_games())
		{
			m_alive_at = now;
			m_presentation.waiting_title = between ? "BETWEEN GAMES" : "NEXT GAME";
			m_presentation.waiting_text = between ? "Game " + std::to_string(game) + " starts when both players are ready." :
			                                        "Game " + std::to_string(game) + " is loading.";
			draw();
		}
		return true;
	}

	bool local_channel::change_ui(const value& root)
	{
		// The watcher's whole screen. A preview fades from the moment its message first shows
		// (draw_ui): the same message in a later watch_ui keeps its time, another one waits to show and starts again.
		auto next = spectator_ui::parse(root, m_ui ? m_ui->revision : 0);
		if (!next.value)
			return refuse(next.error);
		if (next.value->left_out)
			leave_out(next.value->left_out);
		const auto replaced = [](const auto& last, const auto& shown)
		{
			return shown && (!last || last->id != shown->id);
		};
		if (replaced(m_ui ? m_ui->new_line : std::nullopt, next.value->new_line))
			m_preview_since = 0;
		if (replaced(m_ui ? m_ui->notice : std::nullopt, next.value->notice))
			m_notice_since = 0;
		// An answer belongs only to the revision and turn that received the press.
		m_retry.clear();
		m_ui = std::move(*next.value);
		draw_ui();
		return true;
	}
} // namespace pbd::spectator
