#include "Emu/PBD/core/match/pbd_lobby_set_driver.h"

#include "Emu/PBD/core/match/pbd_paired_game_start.h"
#include "Emu/PBD/core/practice/pbd_throw_break_record.h"
#include "Emu/PBD/core/util/pbd_base64.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"

#include <algorithm>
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

	void driver::confirmed_inputs::add(const input_records& words, bool customs, std::size_t own_side, const sync_facts& shown)
	{
		const auto append = [](std::vector<std::uint8_t>& records, const auto& record)
		{
			records.insert(records.end(), record.begin(), record.end());
		};
		for (std::size_t port = 0; port < words.raw.size(); ++port)
		{
			auto pad = pad_record(words.raw[port]);
			pad[2] = customs ? static_cast<std::uint8_t>(words.look_slots[port]) : 0;
			append(both, pad);
			if (port == own_side)
				append(own, pad);
		}
		for (const auto word : words.applied)
			append(applied, pad_record(word));
		append(facts, sync_record(shown));
		++count;
	}

	void driver::confirmed_inputs::clear()
	{
		for (auto* records : {&own, &both, &applied, &facts})
			records->clear();
		count = 0;
	}

	bool driver::event(std::string_view type, json_value value)
	{
		if (failed || !output.write_event(type, std::move(value)))
		{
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
		pbd::rematch::sealed_state value{output.identity().game_number, end_frame, rematch_epoch,
			{{p.left_row, p.right_row}, p.stage}, {p.rounds, p.time_index, p.handicap}};
		return pbd::rematch::valid(value) ? std::optional{value} : std::nullopt;
	}

	json_value driver::input_policy() const
	{
		auto policy = json_value::object({{"sessionStartSkip", json_value::boolean(clean.start_skip)},
			{"exitGate", json_value::boolean(clean.exit_gate)}, {"keyedDraws", json_value::boolean(false)}, // a rule that is gone
			{"banJinpachi", json_value::boolean(clean.ban_jinpachi)},
			{"phaseDelay", json_value::boolean(clean.phase_delay)},
			{"battleClockVersion", json_value::number(clean.battle_clock_version)}, {"menuHashMask", json_value::number(clean.menu_hash_mask)}});
		if (clean.direct_start)
			policy.fields.emplace_back("directStart", json_value::boolean(true));
		// Watchers run the rule as the players' games do; a start before the delay is applied names none yet.
		if (clean.throw_break.any())
			policy.fields.emplace_back(std::string(pbd::throw_break::record_key), pbd::throw_break::record_json(clean.throw_break));
		return policy;
	}

	json_value driver::start_payload(const context* round) const
	{
		auto start = json_value::object({{"encoding", json_value::string("pbd-spectator-start-v1")},
			{"kind", json_value::string(clean.natural ? "natural_vs" : "clean_character_select")},
			{"seed", json_value::number(clean.seed)}, {"recipeSha256", json_value::string(clean.recipe_sha256)},
			{"titleId", json_value::string(clean.title_id)}, {"checkpointSha256", json_value::string(clean.checkpoint_sha256)},
			{"originBoundary", json_value::number(game_origin)}, {"originCounter", json_value::number(clean.counter)},
			{"syncEncoding", json_value::string(sync_encoding)}, {"syncDefinition", json_value::string(sync_definition)},
			{"pairedEncoding", json_value::string("pbd-paired-pad-v1")}, {"appliedEncoding", json_value::string("pbd-applied-pad-v1")},
			{"inputPolicy", input_policy()}});
		if (clean.publish_from_start)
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
		return !clean.publish_from_start || event("game_preparing", start_payload());
	}

	json_value driver::inputs_payload(std::size_t first, std::size_t count) const
	{
		const auto append = [&](json_value& to, const std::vector<std::uint8_t>& records)
		{
			const auto size = records.size() / unsent.count; // of one update's record
			const auto from = records.begin() + static_cast<std::ptrdiff_t>(first * size);
			const std::vector<std::uint8_t> part(from, from + static_cast<std::ptrdiff_t>(count * size));
			to.fields.emplace_back("data", json_value::string(pbd::base64::encode(part, pbd::base64::alphabet::url)));
			to.fields.emplace_back("digest", json_value::string(digest(part)));
		};
		const auto& m = output.identity();
		auto payload = json_value::object({{"gameNumber", json_value::number(m.game_number)},
			{"side", json_value::string(m.local_side == side::left ? "left" : "right")}, {"firstFrame", json_value::number(chunk_first + first)},
			{"frameCount", json_value::number(count)}, {"encoding", json_value::string("pbd-pad-v1")}});
		auto both = json_value::object({{"encoding", json_value::string("pbd-paired-pad-v1")}});
		auto applied = json_value::object({{"encoding", json_value::string("pbd-applied-pad-v1")}});
		auto facts = json_value::object({{"encoding", json_value::string(sync_encoding)}, {"definition", json_value::string(sync_definition)}});
		append(payload, unsent.own);
		append(both, unsent.both);
		append(applied, unsent.applied);
		append(facts, unsent.facts);
		payload.fields.emplace_back("pairedData", std::move(both));
		payload.fields.emplace_back("appliedData", std::move(applied));
		payload.fields.emplace_back("syncFacts", std::move(facts));
		return payload;
	}

	void driver::end_stream(const char* why)
	{
		if (!std::exchange(stream_lost, true) && stream_ended)
			stream_ended(why);
		unsent.clear();
	}

	void driver::flush()
	{
		// The longest selection that presentation_limit allows, and room for the events around it.
		static_assert(
			(2 * pbd::set_channel::max_selection_seconds * 60 + presentation_margin_frames) / confirmed_chunk_frames + pbd::numbered_files::reserved_files <=
			pbd::numbered_files::queued_files);
		if (!unsent.count || (!started && !clean.publish_from_start))
			return;
		const bool wanted = stream_enabled && output.identity().publish_confirmed_inputs;
		for (std::size_t first = 0; wanted && first < unsent.count; first += confirmed_chunk_frames)
			if (!output.offer_event("confirmed_inputs", inputs_payload(first, std::min<std::size_t>(confirmed_chunk_frames, unsent.count - first)),
					pbd::numbered_files::reserved_files))
			{
				end_stream("its inputs could not be queued");
				return;
			}
		unsent.clear();
		chunk_first = frame;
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
		const auto& p = value.picks;
		if (in_game(m))
		{
			// The players chose in the stock select: what the game applied is the game's picks, within the native tables,
			// under the set's three-round rule. Both games applied the same values: their battle states are hash-checked.
			if (!p.verified || p.rounds != m.rounds_per_game || p.stage > max_stage_id || p.left_row > max_character_row || p.right_row > max_character_row)
				return refuse("applied_selection_unverified", "The fighters, stage and three-round rule the game applied could not be read.");
		}
		else if (!p.verified || p.stage != m.stage_id || p.left_row != m.left.row || p.right_row != m.right.row || p.rounds != m.rounds_per_game)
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
		if (clean.require_round_state && !witnessed)
			end_stream("the round call and its random words could not be read");
		auto payload = picks();
		auto identity = start_payload(clean.require_round_state && witnessed ? &p : nullptr);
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
		// Only a confirmed observation reaches here, with its records accepted in order; the background writer
		// publishes them.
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

	bool driver::consume(const sample& value)
	{
		using namespace pbd::match_recording;
		const auto& o = value.phase;
		if (!started &&
			(clean.require_round_state ? o.native_phase == phase::round_intro :
										 (o.native_phase == phase::character_intro || o.native_phase == phase::round_intro || o.native_phase == phase::fight)))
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
		: output(target), games(target.identity().games), digest(std::move(hash)), read_start_record(std::move(start_record)),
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
		if (!started || !active() || !wins)
			return {};
		return pbd::session_health::progress{output.identity().game_number, *wins};
	}

	std::optional<sealed_game_result> driver::sealed_game() const
	{
		return healthy() ? sealed : std::nullopt;
	}

	bool driver::refuse(std::string_view code, std::string_view detail)
	{
		if (!failed)
			output.write_event(
				"contract_error", json_value::object({{"code", json_value::string(std::string(code))}, {"detail", json_value::string(std::string(detail))}}));
		failed = true;
		return false;
	}

	bool driver::begin(u32 origin, u32 counter, clean_start identity)
	{
		if (begun || failed)
			return false;
		clean = std::move(identity);
		if (clean.publish_from_start && !clean.require_round_state)
			return refuse("native_round_start_required", "Watching from selection needs the native round start check.");
		if (!clean.verified)
			return refuse("clean_start_unverified", "A fresh verified checkpoint and synchronized seed are required.");
		if (clean.ban_jinpachi != !output.identity().allow_jinpachi)
			return refuse("start_character_rule_mismatch", "The game did not apply the character rule.");
		next = game_origin = origin;
		clean.counter = counter;
		const auto rows = lifecycle.begin(output.identity().game_number, origin, counter, output.identity().rounds_per_game, true);
		if (rows.refused != pbd::match_recording::refusal::none)
			return refuse("clean_start_unverified", "The native clean-start rule was refused.");
		begun = true;
		return prepare_stream();
	}

	bool driver::record(pbd::match_recording::observation phase, context applied)
	{
		if (!active())
			return healthy();
		if (phase.boundary < next)
			return refuse("confirmed_observation_changed", "An already confirmed update changed.");
		if (pending.size() >= 4096 && !pending.contains(phase.boundary))
			return refuse("confirmation_window_exceeded", "The confirmed-input window exceeded its bound.");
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
		if (value.kind != command_kind::stream_status || !healthy())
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
		if (!healthy())
			return false;
		return event("leave", json_value::object({{"action", json_value::string("leave_seat")}, {"cause", json_value::string(std::string(cause))}}));
	}

	bool driver::leave_peer_wait()
	{
		if (!healthy())
			return false;
		return event("leave", json_value::object({{"action", json_value::string("peer_wait")}}));
	}

	bool driver::continue_game(const command& value, u32 origin, u32 counter)
	{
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
		if (current_load)
			rematch_epoch = current_load->epoch;
		return begin_natural(value.game_number, origin, counter, "natural_continuation_unverified");
	}

	bool driver::next_set(const command& value, u32 origin, u32 counter)
	{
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
		rematch_epoch = current_load ? current_load->epoch : 0;
		return begin_natural(1, origin, counter, "next_set_unverified");
	}

	bool driver::begin_natural(u32 game, u32 origin, u32 counter, std::string_view refusal)
	{
		lifecycle = {};
		pending.clear();
		unsent.clear();
		sealed.reset();
		observed.reset();
		clean.natural = true;
		clean.counter = counter;
		next = game_origin = origin;
		frame = chunk_first = 0;
		started = stream_lost = false;
		const auto rows = lifecycle.begin(game, origin, counter, output.identity().rounds_per_game, true);
		if (rows.refused != pbd::match_recording::refusal::none)
			return refuse(refusal, "The natural VS origin could not be admitted.");
		return prepare_stream();
	}
} // namespace pbd::lobby_set
