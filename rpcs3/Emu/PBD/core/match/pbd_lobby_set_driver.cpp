#include "Emu/PBD/core/match/pbd_lobby_set_driver.h"
#include "Emu/PBD/core/match/pbd_set_leave.h"
#include "Emu/PBD/core/match/pbd_stage_rule.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/peer/pbd_peer_recovery.h"

#include "Emu/PBD/core/match/pbd_paired_game_start.h"
#include "Emu/PBD/core/practice/pbd_throw_break_record.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"

#include <algorithm>
#include <new>
#include <utility>

namespace pbd::lobby_set
{
	namespace
	{
		// The rank a player shows: one, or one for each group of characters.
		json_value rank_profile(const fighter& player)
		{
			if (!player.ranks)
				return json_value::object({{"rank", json_value::number(player.rank)}});
			std::vector<json_value> groups;
			for (const auto& group : *player.ranks)
			{
				std::vector<json_value> rows;
				for (const auto row : group.rows)
					rows.push_back(json_value::number(row));
				groups.push_back(json_value::object({{"rows", json_value::array(std::move(rows))}, {"rank", json_value::number(group.rank)}}));
			}
			return json_value::object({{"ranks", json_value::array(std::move(groups))}});
		}

		const char* side_name(pbd::match_recording::winner outcome)
		{
			return outcome == pbd::match_recording::winner::left ? "left" : "right";
		}
	} // namespace

	bool driver::event(std::string_view type, json_value value)
	{
		if (failed)
			return false;
		if (!output.write_event(type, std::move(value)))
		{
			if ((type == "game_preparing" || type == "game_started") && active() && output.output_failed())
			{
				end_stream("the set event channel could not be written");
				return true;
			}
			failed = true;
			return false;
		}
		return true;
	}

	json_value driver::picks() const
	{
		const auto& m = output.identity();
		const bool chosen = in_game(m) && observed;
		return json_value::object({{"gameNumber", json_value::number(m.game_number)}, {"stageId", json_value::number(chosen ? observed->stage : m.stage_id)},
			{"leftCharacterRow", json_value::number(chosen ? observed->left_row : m.left.row)},
			{"rightCharacterRow", json_value::number(chosen ? observed->right_row : m.right.row)}});
	}

	std::optional<pbd::rematch::sealed_state> driver::state_at(u32 end_frame) const
	{
		if (!observed || !observed->verified)
			return {};
		const auto& p = *observed;
		pbd::rematch::sealed_state value{output.identity().game_number, end_frame, current_load ? current_load->epoch : 0,
			{{p.left_row, p.right_row}, p.stage}, {p.rounds, p.time_index, p.handicap}};
		return pbd::rematch::valid(value) ? std::optional{value} : std::nullopt;
	}

	json_value driver::input_policy(bool preparing) const
	{
		auto policy = json_value::object({{"sessionStartSkip", json_value::boolean(clean.start_skip)},
			{"exitGate", json_value::boolean(clean.exit_gate)}, {"keyedDraws", json_value::boolean(false)}, // a rule that is gone
			{"banJinpachi", json_value::boolean(clean.ban_jinpachi)},
			{"phaseDelay", json_value::boolean(clean.phase_delay)},
			{"battleClockVersion", json_value::number(clean.battle_clock_version)}, {"menuHashMask", json_value::number(clean.menu_hash_mask)}});
		if (clean.direct_start)
			policy.fields.emplace_back("directStart", json_value::boolean(true));
		// A selection origin precedes the delay decision, even on a rematch. Only the round witness
		// can fill the rule in for a watcher. It cannot replace last game's L once published.
		if (!preparing && clean.throw_break.any())
			policy.fields.emplace_back(std::string(pbd::throw_break::record_key), pbd::throw_break::record_json(clean.throw_break));
		return policy;
	}

	json_value driver::start_payload(bool preparing, const context* round) const
	{
		auto start = json_value::object({{"encoding", json_value::string("pbd-spectator-start-v1")},
			{"kind", json_value::string(clean.natural ? "natural_vs" : "clean_character_select")},
			{"seed", json_value::number(clean.seed)}, {"recipeSha256", json_value::string(clean.recipe_sha256)},
			{"titleId", json_value::string(clean.title_id)}, {"checkpointSha256", json_value::string(clean.checkpoint_sha256)},
			{"originBoundary", json_value::number(game_origin)}, {"originCounter", json_value::number(clean.counter)},
			{"syncEncoding", json_value::string(sync_encoding)}, {"syncDefinition", json_value::string(sync_definition)},
			{"pairedEncoding", json_value::string("pbd-paired-pad-v1")}, {"appliedEncoding", json_value::string("pbd-applied-pad-v1")},
			{"inputPolicy", input_policy(preparing)}});
		if (segment_base)
			start.fields.emplace_back("segmentBase", json_value::number(segment_base));
		if (clean.stream == stream_start::from_selection)
			start.fields.emplace_back("roundWitnessRequired", json_value::boolean(true));
		if (current_load)
			start.fields.emplace_back("load", pbd::rematch::load_json(*current_load));
		// A watcher writes the same values into its own game at the same points. Taken as the game began, so its game_preparing
		// and its game_started name the same ones.
		if (rank_values && rank_values->any())
			start.fields.emplace_back("rankScreens", pbd::rank_stakes::values_json(*rank_values));
		if (output.identity().rank_profiles)
			start.fields.emplace_back(
				"rankProfiles", json_value::object({{"left", rank_profile(output.identity().left)}, {"right", rank_profile(output.identity().right)}}));
		if (round)
			start.fields.emplace_back("nativeRound",
				json_value::object({{"encoding", json_value::string("pbd-native-round-start-v1")}, {"pendingPhase", json_value::number(round->pending_phase)},
					{"roundOrdinal", json_value::number(round->round_ordinal)},
					{"randomWords", json_value::array({json_value::number(round->round_random[0]), json_value::number(round->round_random[1])})}}));
		return json_value::object({{"gameNumber", json_value::number(output.identity().game_number)},
			{"cleanStart", json_value::object({{"seed", json_value::number(clean.seed)},
							   {"checkpointCompatibility", json_value::string(pbd::checkpoint_compatibility::key)},
							   {"recipeSha256", json_value::string(clean.recipe_sha256)}, {"titleId", json_value::string(clean.title_id)},
							   {"generation", json_value::number(clean.generation)}})},
			{"start", std::move(start)}});
	}

	bool driver::prepare_stream()
	{
		rank_values = std::exchange(next_rank_values, std::nullopt);
		// Selection can be replayed from this verified origin. Its actual round call is still checked and published later.
		bool written = true;
		if (clean.stream == stream_start::from_selection)
			stream([&]
				{
					written = event("game_preparing", start_payload(true));
				});
		return written;
	}

	void driver::count_load(u32 scene)
	{
		constexpr auto maximum = 60 * (peer_recovery::exit_gate.load_us / 1'000'000);
		const bool straight_to_vs = current_load ? !current_load->repick : clean.direct_start;
		if (straight_to_vs && scene == supported_game::scene::mode_init && init_frames < maximum)
			++init_frames;
		if (scene == supported_game::scene::pre_vs_load && vs_load_frames < maximum)
			++vs_load_frames;
		if (scene == supported_game::scene::pre_battle_load && battle_load_frames < maximum)
			++battle_load_frames;
	}

	void driver::end_stream(const char* why)
	{
		if (unsent && stream_ended)
			stream_ended(why);
		unsent.reset();
	}

	void driver::flush()
	{
		// The longest selection that presentation_limit allows, and room for the events around it.
		static_assert(
			(2 * pbd::set_channel::max_selection_seconds * 60 + presentation_margin_frames) / confirmed_chunk_frames + pbd::numbered_files::reserved_files <=
			pbd::numbered_files::queued_files);
		if (!unsent || unsent->empty() || (!started && clean.stream != stream_start::from_selection))
			return;
		stream([&]
			{
				const auto& m = output.identity();
				const bool wanted = stream_enabled && m.publish_confirmed_inputs;
				const std::span<const spectator_frame> frames = *unsent;
				for (std::size_t first = 0; wanted && first < frames.size(); first += confirmed_chunk_frames)
				{
					const auto part = frames.subspan(first, std::min<std::size_t>(confirmed_chunk_frames, frames.size() - first));
					if (!output.offer_event("confirmed_inputs", encode_spectator_chunk(m.game_number, m.local_side, chunk_first + first, part, digest),
							pbd::numbered_files::reserved_files))
					{
						end_stream("its inputs could not be queued");
						return;
					}
				}
				unsent.emplace();
				chunk_first = frame;
			});
	}

	std::optional<json_value> driver::own_start_record(u32 observed_boundary) const
	{
		const auto text = read_start_record ? read_start_record() : nullptr;
		auto record = text ? pbd::paired_start::parse_start(*text) : std::nullopt;
		const auto* capsule = record ? record->find("capsule") : nullptr;
		const auto* generation = record ? record->find("generation") : nullptr;
		if (!capsule || !generation)
			return {};
		u32 source_game = 0, boundary = 0, seed = 0;
		const auto* format = capsule->find("schema");
		const bool this_game = generation->kind == json_kind::number && generation->text == std::to_string(clean.generation) &&
		                       is(record->find("type"), "game_start") && is(record->find("source"), "live-game") &&
		                       number32(record->find("game"), 1, 65535, source_game) &&
		                       number32(record->find("boundary"), game_origin, observed_boundary, boundary) &&
		                       number32(capsule->find("sessionSeed"), 1, 0xffffffffu, seed) && seed == clean.seed;
		const bool known_schema = is(format, pbd::throw_break::capsule_schema_stock) || is(format, pbd::throw_break::capsule_schema_rule) ||
		                          is(format, pbd::custom_wire::capsule_schema);
		return this_game && known_schema ? std::move(record) : std::nullopt;
	}

	void driver::append_start_record(json_value& payload, u32 observed_boundary)
	{
		try
		{
			auto record = own_start_record(observed_boundary);
			if (!record)
				return;
			payload.fields.emplace_back("gameStartCapsule", std::move(*record));
			if (pbd::json::is_sha256(start_emulator))
				payload.fields.emplace_back("gameStartEmulatorSha256", json_value::string(start_emulator));
		}
		catch (...)
		{
			// The game is played and spectated without the record.
			if (start_record_lost)
				start_record_lost(pbd::current_exception_text());
		}
	}

	bool driver::start_game(const sample& value)
	{
		const auto& m = output.identity();
		const auto& o = value.phase;
		auto p = value.picks;
		// Missing evidence leaves admission open. The next eligible confirmed sample gets its own readback.
		if (!p.verified)
			return true;
		p.stage = pbd::stage_rule::played(p.stage);
		if (in_game(m))
		{
			// The players chose in the stock select: what the game applied is the game's picks, within the native tables,
			// under the set's three-round rule. Both games applied the same values: their battle states are hash-checked.
			if (p.rounds != m.rounds_per_game || p.stage > max_stage_id || p.left_row > max_character_row || p.right_row > max_character_row)
				return refuse("applied_selection_unverified", "The fighters, stage and three-round rule the game applied could not be read.");
		}
		else if (p.stage != m.stage_id || p.left_row != m.left.row || p.right_row != m.right.row || p.rounds != m.rounds_per_game)
			return refuse("applied_selection_mismatch", "The game did not apply the agreed fighters, stage and three-round rule.");
		if (!m.allow_jinpachi && (p.left_row >= character_rule::first_jinpachi_row || p.right_row >= character_rule::first_jinpachi_row))
			return refuse("applied_character_rule_mismatch", "The game did not apply the character rule.");
		if (p.handicap[0] != full_handicap || p.handicap[1] != full_handicap)
			return refuse("applied_handicap_uneven", "Both life bars must start full in a lobby game (applied " + std::to_string(p.handicap[0]) +
														 "/" + std::to_string(p.handicap[1]) + ").");
		observed = p;
		// A repick's chooser picked in the select (its row is checked like any in-game pick above); everything else is frozen.
		if (current_load && (!pbd::rematch::matches(*current_load, {{p.left_row, p.right_row}, p.stage}) ||
								current_load->rules != pbd::rematch::options{p.rounds, p.time_index, p.handicap}))
			return refuse("rematch_applied_state_changed", "The game did not apply the frozen Rematch choices.");
		// Only a watcher's game starts from the round call.
		const bool witnessed = p.round_verified && p.pending_phase == supported_game::battle_phase::round_call && p.round_ordinal <= 8;
		if (clean.stream != stream_start::any_intro && !witnessed)
			end_stream("the round call and its random words could not be read");
		auto payload = picks();
		// A missing witness ends the stream alone. The game record still names the applied rule.
		auto identity = start_payload(false, clean.stream != stream_start::any_intro && witnessed ? &p : nullptr);
		for (auto& field : identity.fields)
			if (field.first != "gameNumber") // picks() names it
				payload.fields.push_back(std::move(field));
		append_start_record(payload, o.boundary);
		if (!event("game_started", std::move(payload)))
			return false;
		started = true;
		return true;
	}

	json_value driver::result_payload(const pbd::match_recording::event& row, const pbd::rematch::sealed_state& rematch_state) const
	{
		auto payload = picks();
		// A drawn game names no winner and does not count: the score stays, and the next continuation replays this game number.
		if (row.outcome == pbd::match_recording::winner::draw)
		{
			payload.fields.emplace_back("winner", json_value{});
			payload.fields.emplace_back("outcome", json_value::string("draw"));
		}
		else
			payload.fields.emplace_back("winner", json_value::string(side_name(row.outcome)));
		payload.fields.emplace_back(
			"roundWins", json_value::object({{"left", json_value::number(row.score_left)}, {"right", json_value::number(row.score_right)}}));
		// This watermark describes executed digital updates, including presentation, rather than a live room score.
		payload.fields.emplace_back("finalFrame", json_value::number(frame));
		payload.fields.emplace_back("rematchState", pbd::rematch::state_json(rematch_state));
		if (read_performance)
			if (const auto timing = read_performance(game_origin, row.boundary))
				payload.fields.emplace_back("performance", json_value::object({{"schema", json_value::string("pbd-fight-timing-1")},
															   {"fightFrames", json_value::number(timing->fight_frames)},
															   {"onTimeFrames", json_value::number(timing->on_time_frames)}}));
		return payload;
	}

	bool driver::finish_game(const pbd::match_recording::event& row)
	{
		using namespace pbd::match_recording;
		const auto& m = output.identity();
		// The lifecycle admits a draw only when both fighters reached the rounds to win on the same final round.
		const bool drawn = row.outcome == winner::draw;
		if (row.outcome != winner::left && row.outcome != winner::right && !drawn)
			return refuse("native_result_unverified", "The native match phases or result could not be verified.");
		if (!started)
		{
			// The fight reached its natural exit without readable picks. Neither a result nor a continuation has an identity.
			constexpr auto reason = "the applied picks could not be read during the fight";
			if (!unsent && start_record_lost)
				start_record_lost(reason);
			end_stream(reason);
			return refuse("applied_selection_unverified", reason);
		}
		flush();
		const auto rematch_state = state_at(frame);
		if (!rematch_state)
			return refuse("rematch_state_unverified", "The completed game settings could not be read.");
		if (!event("game_result", result_payload(row, *rematch_state)))
			return false;
		if (row.outcome == winner::left)
			++games.left;
		else if (row.outcome == winner::right)
			++games.right;
		const bool terminal = !drawn && (games.left == m.first_to_games || games.right == m.first_to_games);
		if (terminal)
		{
			if (!event("set_ended", json_value::object({{"winner", json_value::string(side_name(row.outcome))},
										{"score", json_value::object({{"left", json_value::number(games.left)}, {"right", json_value::number(games.right)}})},
										{"reason", json_value::string("completed")}})))
				return false;
		}
		else if (!event("between_games_ready", json_value::object({{"gameNumber", json_value::number(m.game_number)}})))
			return false;
		// Only a confirmed observation reaches here. Keep the local seal while its exact records wait
		// in order. No successor can use it until both records are on disk.
		const bool chosen = in_game(m) && observed;
		sealed = sealed_game_result{.game_number = m.game_number,
			.end_boundary = row.boundary,
			.final_frame = frame,
			.games = games,
			.outcome = row.outcome,
			.terminal = terminal,
			.rows = {chosen ? observed->left_row : m.left.row, chosen ? observed->right_row : m.right.row}};
		return true;
	}

	std::optional<decided_game> driver::decided() const
	{
		using pbd::match_recording::winner;
		if (!sealed || (sealed->outcome != winner::left && sealed->outcome != winner::right))
			return {};
		return decided_game{sealed->rows, sealed->outcome == winner::left ? side::left : side::right};
	}

	bool driver::can_start_at(const pbd::match_recording::observation& observed_phase) const
	{
		using pbd::match_recording::phase;
		const auto at = lifecycle.resolve(observed_phase).native_phase;
		return !started && (clean.stream != stream_start::any_intro ? at == phase::round_intro :
																	  (at == phase::character_intro || at == phase::round_intro || at == phase::fight));
	}

	bool driver::consume(const sample& value)
	{
		using namespace pbd::match_recording;
		const auto o = lifecycle.resolve(value.phase);
		in_fight = !outside_battle(o);
		if (can_start_at(o))
		{
			if (!start_game(value))
				return false;
		}
		const auto rows = lifecycle.observe(o);
		if (rows.refused != refusal::none)
		{
			rejected = rejected_observation{o, value.picks, rows.refused};
			return refuse("native_result_unverified", "The native match phases or result could not be verified.");
		}
		for (u32 i = 0; i < rows.count; ++i)
		{
			const auto& row = rows.values[i];
			if (row.type != kind::match_end)
				continue;
			if (!finish_game(row))
				return false;
		}
		return true;
	}

	driver::driver(channel& target, std::function<std::string(const std::vector<std::uint8_t>&)> hash,
		std::function<std::shared_ptr<const std::string>()> start_record, std::string source_emulator,
		std::function<std::optional<pbd::fight_timing::result>(u32, u32)> performance, std::function<void(const char*)> record_lost,
		std::function<void(const char*)> stream_end)
		: output(target), unsent(std::in_place), games(target.identity().games), digest(std::move(hash)), read_start_record(std::move(start_record)),
		  start_emulator(std::move(source_emulator)), read_performance(std::move(performance)), start_record_lost(std::move(record_lost)),
		  stream_ended(std::move(stream_end))
	{
	}

	std::optional<pbd::rematch::sealed_state> driver::rematch_state() const
	{
		return sealed ? state_at(sealed->final_frame) : std::nullopt;
	}

	std::optional<pbd::session_health::progress> driver::confirmed_progress() const
	{
		const auto wins = lifecycle.round_wins();
		if (!started || held || !active() || !wins)
			return {};
		return pbd::session_health::progress{output.identity().game_number, *wins};
	}

	std::optional<sealed_game_result> driver::sealed_game() const
	{
		return healthy() && !output.ending_pending() ? sealed : std::nullopt;
	}

	bool driver::refuse(std::string_view code, std::string_view detail)
	{
		if (failed || held)
			return false;
		held.emplace(code, detail);
		if (started && in_fight && output.valid())
			end_stream("the set was refused");
		else
			write_refusal();
		return false;
	}

	bool driver::write_refusal()
	{
		if (!held || std::exchange(failed, true))
			return true;
		try
		{
			return output.write_event(
				"contract_error", json_value::object({{"code", json_value::string(held->first)}, {"detail", json_value::string(held->second)}}));
		}
		catch (const std::bad_alloc&)
		{
			return false;
		}
	}

	bool driver::play_out(u32 through)
	{
		while (!pending.empty() && pending.begin()->first <= through)
		{
			const bool left = outside_battle(pending.begin()->second.phase);
			pending.erase(pending.begin());
			if (left)
			{
				write_refusal();
				return false;
			}
		}
		return true;
	}

	bool driver::begin(u32 origin, u32 counter, clean_start identity)
	{
		if (lifecycle.active() || lifecycle.complete() || failed)
			return false;
		clean = std::move(identity);
		if (!clean.verified)
			return refuse("clean_start_unverified", "A fresh verified checkpoint and synchronized seed are required.");
		if (clean.ban_jinpachi != !output.identity().allow_jinpachi)
			return refuse("start_character_rule_mismatch", "The game did not apply the character rule.");
		next = game_origin = origin;
		clean.counter = counter;
		const auto rows = lifecycle.begin(output.identity().game_number, origin, counter, output.identity().rounds_per_game, true);
		if (rows.refused != pbd::match_recording::refusal::none)
			return refuse("clean_start_unverified", "The native clean-start rule was refused.");
		return prepare_stream();
	}

	bool driver::record(pbd::match_recording::observation phase, context applied)
	{
		if (!active())
			return healthy();
		if (phase.boundary < next)
		{
			refuse("confirmed_observation_changed", "An already confirmed update changed.");
			return !failed;
		}
		if (pending.size() >= confirmation_window && !pending.contains(phase.boundary))
		{
			refuse("confirmation_window_exceeded", "The confirmed-input window exceeded its bound.");
			return !failed;
		}
		pending.insert_or_assign(phase.boundary, sample{phase, applied});
		return true;
	}

	void driver::rank_screens(std::optional<pbd::rank_stakes::game_values> values)
	{
		next_rank_values = values;
	}

	void driver::throw_break(const pbd::throw_break::lookahead_setting& value)
	{
		clean.throw_break = value;
	}

	bool driver::apply_stream_status(const command& value)
	{
		if (value.kind != command_kind::stream_status || !can_continue())
			return false;
		flush();
		// Publication pressure changes only this side's spectator stream, never its peer input or game progression.
		stream_enabled = value.status == "active";
		// An acknowledgement that cannot be written now is tried again with the command.
		output.try_acknowledge(value);
		return true;
	}

	bool driver::leave_seat(std::string_view cause)
	{
		if (output.retrying() || output.ending_pending())
			return false;
		return healthy() && publish_leave(output, [&]
								{
									return event("leave", json_value::object({{"action", json_value::string("leave_seat")}, {"cause", json_value::string(std::string(cause))}}));
								});
	}

	bool driver::leave_peer_wait()
	{
		return healthy() && publish_leave(output, [&]
								{
									return event("leave", json_value::object({{"action", json_value::string("peer_wait")}}));
								});
	}

	bool driver::continue_game(const command& value, u32 origin, u32 counter, u32 segment)
	{
		if (output.ending_pending())
			return false;
		// After a draw the only continuation is the replay of the same game number with the score it had; after a decided game it
		// is the next number with the score that game made. A replay marker after a decided game, or none after a draw, is refused.
		const bool drawn = sealed && sealed->outcome == pbd::match_recording::winner::draw;
		if (!healthy() || !complete() || !sealed || sealed->terminal || origin != sealed->end_boundary ||
			value.kind != command_kind::continue_game || value.replay != drawn || value.game_number != sealed->game_number + (drawn ? 0u : 1u) ||
			value.games.left != sealed->games.left || value.games.right != sealed->games.right)
			return refuse("natural_continuation_unverified", "The next game does not match the confirmed set result.");
		if (current_load && !value.rematch)
			return refuse("rematch_load_missing", "The next game lost its Rematch record.");
		if (clean.direct_start && (!value.rematch || value.rematch->repick))
			return refuse("direct_start_load_required", "A matched game needs the agreed fighters and stage for a direct start.");
		if (value.rematch)
		{
			const auto previous = rematch_state();
			// Only the player who lost the completed game may pick again (a draw has no loser and validate refuses its repick).
			const u32 loser = sealed->outcome == pbd::match_recording::winner::left ? 1u : 0u;
			if (!previous || pbd::rematch::validate(*value.rematch, *previous, drawn) != pbd::rematch::error::none ||
				(value.rematch->repick && *value.rematch->repick != loser))
				return refuse("rematch_load_changed", "The Rematch does not match the completed game.");
		}
		if (!output.continue_naturally(value, decided()))
			return refuse("natural_continuation_channel_failed", "The next game could not be acknowledged.");
		current_load = value.rematch;
		return begin_natural(value.game_number, origin, counter, segment, "natural_continuation_unverified");
	}

	bool driver::next_set(const command& value, u32 origin, u32 counter, u32 segment)
	{
		if (output.ending_pending())
			return false;
		if (!healthy() || !complete() || !sealed || !sealed->terminal || origin != sealed->end_boundary ||
			value.kind != command_kind::next_set || value.game_number != 1 || value.games.left || value.games.right)
			return refuse("next_set_unverified", "The next set does not follow a completed set.");
		const auto previous = rematch_state();
		if (clean.direct_start && (!value.rematch || value.rematch->repick))
			return refuse("direct_start_load_required", "A matched set needs the agreed fighters and stage for a direct start.");
		if (value.rematch && (!previous || pbd::rematch::validate(*value.rematch, *previous, false, true) != pbd::rematch::error::none))
			return refuse("rematch_load_changed", "The next set does not match the completed game's Rematch state.");
		if (!output.next_set(value, decided()))
			return refuse("next_set_channel_failed", "The next set could not be acknowledged.");
		games = {};
		current_load = value.rematch;
		return begin_natural(1, origin, counter, segment, "next_set_unverified");
	}

	bool driver::begin_natural(u32 game, u32 origin, u32 counter, u32 segment, std::string_view refusal)
	{
		lifecycle = {};
		pending.clear();
		unsent.emplace();
		sealed.reset();
		observed.reset();
		clean.natural = true;
		segment_base = stream_segment_base(segment);
		clean.counter = counter;
		next = game_origin = origin;
		frame = chunk_first = 0;
		init_frames = vs_load_frames = battle_load_frames = 0;
		started = in_fight = false;
		const auto rows = lifecycle.begin(game, origin, counter, output.identity().rounds_per_game, true);
		if (rows.refused != pbd::match_recording::refusal::none)
			return refuse(refusal, "The natural VS origin could not be admitted.");
		return prepare_stream();
	}
} // namespace pbd::lobby_set
