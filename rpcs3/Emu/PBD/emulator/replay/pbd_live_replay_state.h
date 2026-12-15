#pragma once

#include "Emu/PBD/core/game/pbd_game_addresses.h"

// Private recording lifecycle, record construction and round capture.
struct pbd_live_replay::state
{
	u64 generation = 0, written = 0;
	u32 seed = 0, game = 0, anchor = 0, next = 0;
	std::filesystem::path directory;
	std::array<player, 2> players;
	names_source names;
	records_source records;
	looks_source looks;
	throw_break_source throw_break;
	pbd::replay::journal journal;
	std::atomic<bool> failed{false};
	std::atomic<bool> closed{false};
	bool battle_seen = false, checkpoint_source = false;
	std::mutex mutex;
	json style_producer;
	std::shared_ptr<const std::string> read_start_record;
	u32 style_producer_boundary = 0;
	std::array<json, 32> round_cleanup;
	u32 round_written = 0;
	json end;
	u32 end_boundary = ~0u;
	// The most bytes one record of a game's file holds, its line end included.
	static constexpr std::size_t record_limit = 65536;
	bool append(const json& row, bool flush = false)
	{
		return append_line(pbd::set_channel::detail::serialize(row) + '\n', flush);
	}
	bool append_line(std::string text, bool flush)
	{
		pbd::stall_metrics::scope measure_write("replay_journal_write");
		const auto size = text.size();
		if (failed || !journal || size > record_limit || written > 64ull * 1024 * 1024 - size ||
			!journal.append(std::move(text), flush))
		{
			failed = true;
			return false;
		}
		written += size;
		return true;
	}
	bool open_game_journal()
	{
		anchor = pbd::fn_hook::current_tick.load();
		next = anchor + 1;
		battle_seen = false;
		end_boundary = ~0u;
		end = {};
		round_cleanup = {};
		round_written = 0;
		const auto file = directory / fmt::format("game-%u.partial.jsonl", game);
		if (!journal.open(file))
			return false;
		written = 0;

		return true;
	}
	// Ends the open game's file as incomplete. A fault in one game costs that game's recording only: the next game start
	// opens a new file.
	void abandon_game(const char* reason)
	{
		if (!journal)
			return;
		append(json::object({{"type", json::string("game_incomplete")}, {"game", json::number(game)},
			{"confirmedThrough", json::number(next)}, {"reason", json::string(reason)}}));
		journal.close();
	}
	bool start(ppu_thread& owner, u32 kind)
	{
		// The start record of the game before is not this game's, whether or not this start is captured.
		read_start_record.reset();
		// A game still open when the next one starts never reached its end: its file ends here, so the two cannot splice.
		abandon_game("next_game_started");
		// Every game start takes a number, recorded or not, so a game after an unrecorded one keeps its own.
		++game;
		bool read = true;
		u32 left = 0, right = 0, stage = 0, counter = 0, time = 0, rounds = 0, mode = 0;
		u32 input_counter_pointer = 0, input_counter = 0;
		std::array<be_t<u16>, 2> handicaps{};
		if (!word(pbd::game_address::selected_rows[0], left) || !word(pbd::game_address::selected_rows[1], right) || !word(pbd::supported_game::stage_address, stage) ||
			!word(pbd::supported_game::frame_counter, counter) || !word(pbd::game_address::round_time_index, time) || !word(pbd::game_address::rounds_to_win, rounds) ||
			!word(pbd::supported_game::game_mode_address, mode) || mode != 4 || left >= 85 || right >= 85 || stage >= 40 ||
			time > 4 || rounds < 1 || rounds > 5)
			return false;
		// These applied VS percentages survive selection and determine each fighter's maximum vitality.
		// Capture the live settings, never infer them from observed health or a preceding game.
		if (!vm::try_access(pbd::game_address::handicaps[0], &handicaps[0], 2, false) ||
			!vm::try_access(pbd::game_address::handicaps[1], &handicaps[1], 2, false) ||
			!handicaps[0] || handicaps[0] > 200u || !handicaps[1] || handicaps[1] > 200u)
			return false;
		// The native key-read clock is distinct from the host reseed counter. Scene 8 can consume its inherited value
		// before the title resets it, so capture it at game start rather than infer it later.
		if (!word(pbd::supported_game::toc - 0x4ad0, input_counter_pointer) || input_counter_pointer != pbd::game_address::input_counter ||
			!word(input_counter_pointer, input_counter))
			return false;
		std::vector<json> selected;
		// The PLAYER DATA numbers the bars show in this game, so replays and watchers name what the players saw.
		const auto labels = names ? names() : std::array<std::string, 2>{players[0].name, players[1].name};
		const auto shown = records ? records() : std::array<std::optional<pbd::game_profile::record>, 2>{};
		const auto worn = looks ? looks() : pbd::custom_wire::pair{};
		for (u32 side = 0; side < 2; ++side)
		{
			const u32 row = side ? right : left;
			std::array<be_t<u16>, 2> definition{};
			u8 rank = 0;
			if (!vm::try_access(0x4403c0 + row * 0x24, definition.data(), sizeof(definition), false))
				return false;
			if (!vm::try_access(pbd::game_profile::rank_address(side), &rank, sizeof(rank), false))
				return false;
			selected.push_back(pbd::replay_start::capsule_player(players[side].id, labels[side], u16{definition[0]}, u16{definition[1]},
				row, pbd::game_profile::rank_byte(rank), shown[side], worn[side]));
		}
		const auto epoch = pbd::fn_hook::takeover_counters();
		auto rng = generators(owner, read);
		const auto saved_carry = pbd::replay_carry::capture_game_values(owner, generation);
		if (!saved_carry)
			return false;
		auto carry = pbd::replay_carry::encode_game_values(*saved_carry);
		const std::vector<std::pair<std::string, json>> rules_carry{
			{"nativeOrdinal", number(pbd::game_address::round_ordinal, read)},
			{"appliedHandicapPercent", json::array({json::number(u16{handicaps[0]}), json::number(u16{handicaps[1]})})},
			{"nativeInputContext", json::object({{"schema", json::string("dr-native-keyread-clock-draft-1")},
									   {"counter", json::number(input_counter)}})},
			{"nativeReplayFlag", number(pbd::game_address::replay_mode_flag, read)}, {"styleProducer", style_producer},
			{"styleProducerBoundary", json::number(style_producer_boundary)},
			{"roundOptionBytesHex", bytes(pbd::game_address::round_options, 13, read)},
			{"roundsOptionHex", bytes(pbd::game_address::rounds_option, 1, read)},
			{"gameRuleWordsHex", bytes(pbd::game_address::game_rules, 44, read)}};
		carry.fields.insert(carry.fields.end(), rules_carry.begin(), rules_carry.end());
		if (!read || style_producer.kind == pbd::set_channel::json_kind::null)
			return false;
		// The rule as this game starts with it. No press is tracked before a game, so nothing here means the delay is not yet
		// applied, and the game would not play back as played.
		const auto lookahead = throw_break ? throw_break(false) : std::optional<pbd::throw_break::lookahead_setting>{pbd::throw_break::lookahead_setting{}};
		if (!lookahead)
			return false;
		if (!open_game_journal())
			return false;
		auto record = json::object({{"type", json::string("game_start")}, {"draftRevision", json::number(2)},
			{"source", json::string(checkpoint_source ? "fixture-live-runtime" : "live-game")},
			{"recordedAt", json::string(pbd::set_channel::utc_now())},
			{"syncEncoding", json::string("pbd-sync-facts-v1")}, {"syncDefinition", json::string("pbd-peer-sync-v3")},
			{"game", json::number(game)}, {"generation", json::number(generation)}, {"boundary", json::number(anchor)},
			{"gameExecutableSha256", json::string(supported_executable_digest)},
			{"capsule", json::object({{"schema", json::string(std::string(worn[0] || worn[1] ? pbd::custom_wire::capsule_schema : pbd::throw_break::capsule_schema(*lookahead)))},
							{"anchor", json::string("before-native-match-initializer")}, {"initializer", json::number(kind)},
							{"sessionSeed", json::number(seed)}, {"players", json::array(std::move(selected))},
							{"selection", json::object({{"leftRow", json::number(left)}, {"rightRow", json::number(right)},
											  {"allowJinpachi", json::boolean(!pbd::character_rule::banned(generation))},
											  {"stage", json::number(stage)}, {"roundsToWin", json::number(rounds)}, {"roundTimeIndex", json::number(time)}})},
							{"hostContext", json::object({{"matchReseedsBefore", json::number(epoch.first)},
												{"mobBatchesBefore", json::number(epoch.second)},
												{"sourceSegment", json::number(pbd::fn_hook::keyed_segment.load())}, {"segmentCounter", json::number(counter)}})},
							{"generatorContext", std::move(rng)}, {"carryOver", std::move(carry)},
							{"nativeResourceState", json{}}, {"qualified", json::boolean(false)}})}});
		// The values the stock Ranked screens write in this game, so the replay viewer writes the same.
		if (const auto values = pbd::rank_screens::armed(); pbd::rank_screens::configured().screens && values.any())
			for (auto& [name, value] : record.fields)
				if (name == "capsule")
					value.fields.emplace_back("rankScreens", pbd::rank_stakes::values_json(values));
		if (const auto placements = pbd::replay_notices::capture(pbd::set_notices::load(), generation))
			for (auto& [name, value] : record.fields)
				if (name == "capsule")
					value.fields.emplace_back("placements", *placements);
		if (lookahead->any())
			for (auto& [name, value] : record.fields)
				if (name == "capsule")
					value.fields.emplace_back(std::string(pbd::throw_break::record_key), pbd::throw_break::record_json(*lookahead));
		if (!append(record, true))
			return false;
		read_start_record = std::make_shared<const std::string>(pbd::set_channel::detail::serialize(record));
		return true;
	}
	bool capture_round(ppu_thread& owner, u32 kind)
	{
		if (!journal || end_boundary != ~0u || get_current_cpu_thread() != &owner || owner.gpr[2] != pbd::supported_game::toc ||
			pbd::practice::native::in_native_call())
			return true;
		u32 ordinal = 0;
		const u32 boundary = pbd::fn_hook::current_tick.load();
		if (!word(pbd::game_address::round_ordinal, ordinal) || ordinal >= round_cleanup.size() || boundary <= anchor ||
			boundary - anchor >= 100000 || (round_written & (u32{1} << ordinal)))
			return true;
		bool read = true;
		std::array<std::array<be_t<s16>, 2>, 2> scores{};
		if (!vm::try_access(pbd::game_address::actor(0) + pbd::game_address::actor_result, scores[0].data(), sizeof(scores[0]), false) ||
			!vm::try_access(pbd::game_address::actor(1) + pbd::game_address::actor_result, scores[1].data(), sizeof(scores[1]), false))
			return true;
		for (const auto& score : scores)
			if (score[0] < 0 || score[0] > 5 || score[1] < -1 || score[1] > 2)
				return true;
		const auto signed_number = [](s16 value)
		{
			auto out = json::number(0);
			out.text = std::to_string(value);
			return out;
		};
		auto carry = pbd::replay_carry::capture_game_values(owner, generation);
		auto point = json::object({{"initializer", json::number(kind)}, {"nativeOrdinal", json::number(ordinal)},
			{"frameCounter", number(pbd::supported_game::frame_counter, read)}, {"inputOffset", json::number(boundary - anchor)},
			{"spawnSelector", number(pbd::game_address::spawn_selector, read)},
			{"sourceSegment", json::number(pbd::fn_hook::keyed_segment.load())},
			{"scoreResult", json::array({json::array({signed_number(scores[0][0]), signed_number(scores[0][1])}),
								json::array({signed_number(scores[1][0]), signed_number(scores[1][1])})})},
			{"generatorContext", generators(owner, read)}});
		if (carry)
			point.fields.emplace_back("carryOver", pbd::replay_carry::encode_game_values(*carry));
		else
			pbd_record_log.warning("Round %u retained values unavailable; the recording keeps its round coordinates.", ordinal + 1);
		if (!read)
		{
			pbd_record_log.warning("Round %u snapshot unavailable; the live game recording continues.", ordinal + 1);
			return true;
		}
		if (kind == 6)
		{
			round_cleanup[ordinal] = std::move(point);
			return true;
		}
		if ((kind == 4 && ordinal != 0) || (kind == 5 && (ordinal == 0 || round_cleanup[ordinal].kind == pbd::set_channel::json_kind::null)))
			return true;
		// A replay jumping to this round starts it with nothing carried from the rounds before, so a round where the throw
		// break rule still tracks a press it moved gets no start: playback reaches it only by playing through.
		const auto lookahead = throw_break ? throw_break(true) : std::optional<pbd::throw_break::lookahead_setting>{pbd::throw_break::lookahead_setting{}};
		if (!lookahead)
		{
			pbd_record_log.warning("Round %u starts while the throw break rule tracks a press; the recording keeps no start for it.", ordinal + 1);
			return true;
		}
		const bool complete = carry && (kind == 4 || round_cleanup[ordinal].find("carryOver"));
		auto capsule = json::object({{"schema", json::string(complete ? "pbd-round-start-capsule-draft-2" : "pbd-round-start-capsule-draft-1")}, {"anchor", json::string("before-native-round-initializer")}, {"round", json::number(ordinal + 1)}, {"cleanup", kind == 4 ? json{} : round_cleanup[ordinal]}, {"ready", std::move(point)}, {"qualified", json::boolean(false)}});
		// Only a complete start (draft-2) names the rule's setting: an incomplete one (draft-1) keeps its coordinates
		// only, and the launcher refuses the whole game when a draft-1 round names it.
		if (complete && lookahead->any())
			capsule.fields.emplace_back(std::string(pbd::throw_break::record_key), pbd::throw_break::record_json(*lookahead));
		auto line = pbd::set_channel::detail::serialize(json::object({{"type", json::string("round_start")}, {"game", json::number(game)},
						   {"boundary", json::number(boundary)}, {"capsule", std::move(capsule)}})) +
					'\n';
		// A round start carries the stage's background characters twice, so a crowded stage can outgrow one record. The
		// game stays recorded; playback reaches this round by playing through.
		if (line.size() > record_limit)
		{
			pbd_record_log.warning("Round %u start is %u bytes, over the %u one record holds; the recording keeps no start for it.",
				ordinal + 1, static_cast<u32>(line.size()), static_cast<u32>(record_limit));
			return true;
		}
		if (!append_line(std::move(line), true))
			return false;
		round_written |= u32{1} << ordinal;
		return true;
	}
};
