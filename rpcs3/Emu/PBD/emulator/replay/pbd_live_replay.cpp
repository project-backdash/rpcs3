#include "stdafx.h"
#include "pbd_live_replay.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"
#include "Emu/PBD/emulator/match/pbd_character_rule_native.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/emulator/practice/pbd_practice_native.h"
#include "Emu/PBD/emulator/game/pbd_anchor_dump.h"
#include "Emu/PBD/emulator/replay/pbd_replay_carry.h"
#include "Emu/PBD/core/replay/pbd_replay_carry_codec.h"
#include "Emu/PBD/core/replay/pbd_replay_game_file.h"
#include "Emu/PBD/emulator/match/pbd_rank_screens.h"
#include "Emu/PBD/core/replay/pbd_replay_notices.h"
#include "Emu/PBD/emulator/replay/pbd_replay_capsule_start.h"
#include "Emu/PBD/core/practice/pbd_throw_break_record.h"
#include "Emu/PBD/core/match/pbd_lobby_set_driver.h"
#include "Emu/PBD/core/match/pbd_paired_game_start.h"
#include "Emu/PBD/core/match/pbd_stage_rule.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "Emu/PBD/core/util/pbd_file_host.h"
#include "Emu/PBD/core/session/pbd_stall_metrics.h"
#include "Emu/PBD/core/replay/pbd_replay_journal.h"
#include "Emu/PBD/core/util/pbd_base64.h"
#include "Emu/PBD/emulator/game/pbd_supported_executable.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/System.h"
#include "Emu/Memory/vm.h"
#include "Utilities/File.h"

#include <atomic>
#include <cstdlib>
#include <mutex>
#include <string_view>
#include <vector>

LOG_CHANNEL(pbd_record_log, "PBD_REPLAY_RECORD");

namespace
{
	using pbd::json::json_value;
	std::atomic<pbd::live_replay*> active{nullptr};

	// Only the live recorder reads these guest generator observations.
	json_value guest_hex(u32 address, usz count, bool& read)
	{
		std::vector<u8> buffer(count);
		if (!pbd::guest_memory::access(address, buffer.data(), count, false))
		{
			read = false;
			return {};
		}
		return json_value::string(pbd::json::lower_hex(buffer));
	}
	json_value number(u32 address, bool& read)
	{
		u32 value = 0;
		if (!pbd::guest_memory::read(address, value))
		{
			read = false;
			return {};
		}
		return json_value::number(value);
	}
	json_value shared_libc(ppu_thread& owner, bool& read)
	{
		const u32 tls = static_cast<u32>(owner.gpr[13]);
		auto seed = guest_hex(tls - pbd::supported_game::random_tls::seed_before_r13, 4, read);
		auto tail = guest_hex(tls + pbd::supported_game::random_tls::flag_after_r13, pbd::supported_game::random_tls::state_bytes, read);
		if (seed.kind != pbd::json::json_kind::string || tail.kind != pbd::json::json_kind::string)
			return {};
		return json_value::string(seed.text + tail.text);
	}
	json_value generators(ppu_thread& owner, bool& read)
	{
		u32 index = 0, table = 0;
		if (!pbd::guest_memory::read(pbd::game_address::mt_index_toc_slot, index) || !pbd::guest_memory::read(pbd::game_address::mt_state_toc_slot, table) ||
			index != pbd::game_address::mt_index || table != pbd::game_address::mt_state)
			read = false;
		// A stable owner sample does not assert that another guest producer was parked.
		std::vector<be_t<u32>> mt(pbd::game_address::mt_words), again(pbd::game_address::mt_words);
		u32 first = 0, last = 0;
		const bool stable =
			index && table && pbd::guest_memory::read(index, first) && pbd::guest_memory::access(table, mt.data(), pbd::game_address::mt_words * 4, false) &&
			pbd::guest_memory::access(table, again.data(), pbd::game_address::mt_words * 4, false) && pbd::guest_memory::read(index, last) && mt == again && first == last;
		if (!stable || first > pbd::game_address::mt_words)
			read = false;
		std::vector<json_value> words;
		for (const auto value : mt)
			words.push_back(json_value::number(u32{value}));
		return json_value::object({{"sharedLibc140Hex", shared_libc(owner, read)},
			{"flowLcg", json_value::array({number(pbd::game_address::flow_random[0], read), number(pbd::game_address::flow_random[1], read)})},
			{"mt", json_value::object({{"index", json_value::number(first)}, {"words", json_value::array(std::move(words))},
					   {"stableSample", json_value::boolean(stable)}, {"globallyCoherent", json_value::boolean(false)}})},
			{"network", json_value::object({{"matchSeedLcg", number(pbd::game_address::network_seed, read)},
							{"state", number(pbd::game_address::network_state, read)}, {"count", number(pbd::game_address::network_count, read)}})},
			{"mokujin", json_value::object({{"stylesHex", guest_hex(pbd::game_address::generated_styles, 18, read)},
							{"eligibilityHex", guest_hex(pbd::game_address::character_unlocks, 8, read)}})},
			{"inventoryExhaustive", json_value::boolean(false)}});
	}
} // namespace

// pbd::live_replay::state runs the recording's lifecycle, builds its records and captures each round.
struct pbd::live_replay::state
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
	std::atomic<bool> closed{false};
	bool battle_seen = false, checkpoint_source = false;
	std::mutex mutex;
	json_value style_producer;
	std::shared_ptr<const std::string> read_start_record;
	u32 style_producer_boundary = 0;
	std::array<json_value, 32> round_cleanup;
	u32 round_written = 0;
	json_value end;
	u32 end_boundary = ~0u;
	// One record of a game's file, its line end included.
	static constexpr std::size_t record_limit = pbd::replay::journal::max_append_bytes;
	bool append(const json_value& row, bool flush = false)
	{
		return append_line(pbd::json::serialize(row) + '\n', flush);
	}
	bool append_line(std::string text, bool flush)
	{
		pbd::stall_metrics::scope measure_write("replay_journal_write");
		const auto size = text.size();
		if (!journal || size > record_limit || written > 64ull * 1024 * 1024 - size || !journal.append(std::move(text), flush))
			return false;
		written += size;
		return true;
	}
	bool finish_game()
	{
		return journal.finish_game(next, end_boundary, [&] { return append(end, true); });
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
		if (!journal.open(file, game))
			return false;
		written = 0;

		return true;
	}
	// Ends the open game's file as incomplete. A fault in one game costs that game's recording only: the next game start
	// opens a new file.
	void abandon_game(const char* reason) noexcept
	{
		if (!journal)
			return;
		try
		{
			// Past the recording's own size limit too, so a game that reached it still says how it ended.
			const auto row = json_value::object({{"type", json_value::string("game_incomplete")}, {"game", json_value::number(game)},
				{"confirmedThrough", json_value::number(next)}, {"reason", json_value::string(reason)}});
			journal.append(pbd::json::serialize(row) + '\n', false);
		}
		catch (...)
		{
			pbd_record_log.warning("Game %u ends without its last record: %s", game, pbd::current_exception_text());
		}
		journal.close();
	}
	// The Versus settings a game starts with.
	struct game_settings
	{
		u32 left = 0, right = 0, stage = 0, time = 0, rounds = 0, counter = 0, input_counter = 0;
		std::array<u16, 2> handicaps{};
	};
	// Nothing when one cannot be read or is not one the game allows.
	static std::optional<game_settings> read_settings()
	{
		using pbd::guest_memory::read;
		namespace at = pbd::game_address;
		game_settings out;
		u32 mode = 0;
		const bool readable = read(at::selected_rows[0], out.left) && read(at::selected_rows[1], out.right) &&
		                      read(pbd::supported_game::stage_address, out.stage) && pbd::guest_memory::read_word(pbd::supported_game::frame_counter, out.counter) &&
		                      read(at::round_time_index, out.time) && read(at::rounds_to_win, out.rounds) &&
		                      read(pbd::supported_game::game_mode_address, mode);
		const bool rows_fit = out.left <= pbd::supported_game::max_character_row && out.right <= pbd::supported_game::max_character_row;
		if (!readable || mode != pbd::supported_game::versus_mode || !rows_fit || out.stage >= 40 || out.time > 4 || out.rounds < 1 || out.rounds > 5)
			return {};
		// With Jinpachi in the fight the boss stage keeps the number of the stage list, under which no replay or watcher can
		// load it. The set's own events name it by the number it is loaded under, and so does the record.
		out.stage = pbd::stage_rule::played(out.stage);
		// These applied VS percentages survive selection and determine each fighter's maximum vitality.
		// Capture the live settings, never infer them from observed health or a preceding game.
		for (u32 side = 0; side < 2; ++side)
			if (auto& percent = out.handicaps[side]; !read(at::handicaps[side], percent) || !percent || percent > 200u)
				return {};
		// The native key-read clock is distinct from the host reseed counter. The load before the VS screen can consume its
		// inherited value before the title resets it, so capture it at game start rather than infer it later.
		u32 input_counter_pointer = 0;
		if (!read(at::input_counter_toc_slot, input_counter_pointer) || input_counter_pointer != at::input_counter ||
			!read(input_counter_pointer, out.input_counter))
			return {};
		return out;
	}
	// Both players as this game's bars show them, so replays and spectators name what the players saw.
	std::optional<std::vector<json_value>> shown_players(const game_settings& settings, const pbd::custom_wire::pair& worn) const
	{
		const auto labels = names ? names() : std::array<std::string, 2>{players[0].name, players[1].name};
		const auto shown = records ? records() : std::array<std::optional<pbd::game_profile::record>, 2>{};
		std::vector<json_value> out;
		for (u32 side = 0; side < 2; ++side)
		{
			const u32 row = side ? settings.right : settings.left;
			std::array<be_t<u16>, 2> definition{};
			u8 rank = 0;
			if (!pbd::guest_memory::read_array(pbd::game_address::character_row(row), definition) ||
				!pbd::guest_memory::read(pbd::game_profile::rank_address(side), rank))
				return {};
			out.push_back(pbd::replay_start::capsule_player(players[side].id, labels[side], u16{definition[0]}, u16{definition[1]},
				row, pbd::game_profile::rank_byte(rank), shown[side], worn[side]));
		}
		return out;
	}
	// What this game takes over from the one before it, then the rules it is played by. Nothing when a value cannot be read.
	std::optional<json_value> start_carry(ppu_thread& owner, const game_settings& settings) const
	{
		const auto values = pbd::replay_carry::capture_game_values(owner, generation);
		if (!values || style_producer.kind == pbd::json::json_kind::null)
			return {};
		bool read = true;
		auto carry = pbd::replay_carry::encode_game_values(*values);
		const std::vector<std::pair<std::string, json_value>> rules{
			{"nativeOrdinal", number(pbd::game_address::round_ordinal, read)},
			{"appliedHandicapPercent", json_value::array({json_value::number(settings.handicaps[0]), json_value::number(settings.handicaps[1])})},
			{"nativeInputContext", json_value::object({{"schema", json_value::string("dr-native-keyread-clock-draft-1")},
									   {"counter", json_value::number(settings.input_counter)}})},
			{"nativeReplayFlag", number(pbd::game_address::replay_mode_flag, read)}, {"styleProducer", style_producer},
			{"styleProducerBoundary", json_value::number(style_producer_boundary)},
			{"roundOptionBytesHex", guest_hex(pbd::game_address::round_options, 13, read)},
			{"roundsOptionHex", guest_hex(pbd::game_address::rounds_option, 1, read)},
			{"gameRuleWordsHex", guest_hex(pbd::game_address::game_rules, 44, read)}};
		carry.fields.insert(carry.fields.end(), rules.begin(), rules.end());
		return read ? std::optional(std::move(carry)) : std::nullopt;
	}
	bool start(ppu_thread& owner, u32 kind)
	{
		// The start record of the game before is not this game's, whether or not this start is captured.
		read_start_record.reset();
		// A game still open when the next one starts never reached its end: its file ends here, so the two cannot splice.
		abandon_game("next_game_started");
		// Every game start takes a number, recorded or not, so a game after an unrecorded one keeps its own.
		++game;
		const auto settings = read_settings();
		if (!settings)
			return false;
		const auto worn = looks ? looks() : pbd::custom_wire::pair{};
		auto selected = shown_players(*settings, worn);
		if (!selected)
			return false;
		const auto epoch = pbd::fn_hook::takeover_counters();
		bool read = true;
		auto rng = pbd::paired_start::start_generators(generators(owner, read));
		auto carry = start_carry(owner, *settings);
		if (!read || !carry)
			return false;
		// The rule as this game starts with it. No press is tracked before a game, so nothing here means the delay is not yet
		// applied, and the game would not play back as played.
		const auto lookahead = throw_break ? throw_break(false) : std::optional<pbd::throw_break::lookahead_setting>{pbd::throw_break::lookahead_setting{}};
		if (!lookahead)
			return false;
		if (!open_game_journal())
			return false;
		const auto schema = worn[0] || worn[1] ? pbd::custom_wire::capsule_schema : pbd::throw_break::capsule_schema(*lookahead);
		auto capsule = json_value::object({{"schema", json_value::string(std::string(schema))},
			{"anchor", json_value::string("before-native-match-initializer")}, {"initializer", json_value::number(kind)},
			{"sessionSeed", json_value::number(seed)}, {"players", json_value::array(std::move(*selected))},
			{"selection", json_value::object({{"leftRow", json_value::number(settings->left)}, {"rightRow", json_value::number(settings->right)},
							  {"allowJinpachi", json_value::boolean(!pbd::character_rule::banned(generation))}, {"stage", json_value::number(settings->stage)},
							  {"roundsToWin", json_value::number(settings->rounds)}, {"roundTimeIndex", json_value::number(settings->time)}})},
			{"hostContext",
				json_value::object({{"matchReseedsBefore", json_value::number(epoch.first)}, {"mobBatchesBefore", json_value::number(epoch.second)},
					{"sourceSegment", json_value::number(pbd::fn_hook::current_segment.load())}, {"segmentCounter", json_value::number(settings->counter)}})},
			{"generatorContext", std::move(rng)}, {"carryOver", std::move(*carry)}, {"nativeResourceState", json_value{}},
			{"qualified", json_value::boolean(false)}});
		// The values the stock Ranked screens write in this game, so the replay viewer writes the same.
		if (const auto values = pbd::rank_screens::armed(); pbd::rank_screens::enabled() && values.any())
			capsule.fields.emplace_back("rankScreens", pbd::rank_stakes::values_json(values));
		if (const auto placements = pbd::replay_notices::capture(pbd::set_notices::load(), generation))
			capsule.fields.emplace_back("placements", *placements);
		if (lookahead->any())
			capsule.fields.emplace_back(std::string(pbd::throw_break::record_key), pbd::throw_break::record_json(*lookahead));
		const auto record = json_value::object({{"type", json_value::string("game_start")}, {"draftRevision", json_value::number(2)},
			{"source", json_value::string(checkpoint_source ? "fixture-live-runtime" : "live-game")},
			{"recordedAt", json_value::string(pbd::file_host::utc_now())},
			{"syncEncoding", json_value::string(pbd::lobby_set::sync_encoding)}, {"syncDefinition", json_value::string(pbd::lobby_set::sync_definition)},
			{"game", json_value::number(game)}, {"generation", json_value::number(generation)}, {"boundary", json_value::number(anchor)},
			{"gameExecutableSha256", json_value::string(pbd::supported_game::executable_sha256)}, {"capsule", std::move(capsule)}});
		auto text = pbd::json::serialize(record);
		if (!append_line(text + '\n', true))
			return false;
		read_start_record = std::make_shared<const std::string>(std::move(text));
		return true;
	}
	// The round that starts now, unless its start is not to be written: no game is open or this one has ended, one of our own
	// calls into the game made it, or it is written already.
	std::optional<u32> round_to_record(ppu_thread& owner, u32 boundary) const
	{
		if (!journal || !journal.healthy() || end_boundary != ~0u || get_current_cpu_thread() != &owner ||
			owner.gpr[2] != pbd::supported_game::toc || pbd::practice::native::in_native_call())
			return {};
		u32 ordinal = 0;
		if (!pbd::guest_memory::read(pbd::game_address::round_ordinal, ordinal) || ordinal >= round_cleanup.size() || boundary <= anchor ||
			boundary - anchor >= pbd::replay_game_file::max_inputs || (round_written & (u32{1} << ordinal)))
			return {};
		return ordinal;
	}
	// Each side's rounds won and round marker, as [won, marker]. Nothing when they are not a running game's.
	static std::optional<json_value> read_scores()
	{
		std::vector<json_value> sides;
		for (u32 side = 0; side < 2; ++side)
		{
			std::array<be_t<s16>, 2> score{};
			if (!pbd::guest_memory::read_array(pbd::game_address::actor(side) + pbd::actor_field::result, score) ||
				score[0] < 0 || score[0] > 5 || score[1] < -1 || score[1] > 2)
				return {};
			auto marker = json_value::number(0);
			marker.text = std::to_string(s16{score[1]});
			sides.push_back(json_value::array({json_value::number(static_cast<u16>(s16{score[0]})), std::move(marker)}));
		}
		return json_value::array(std::move(sides));
	}
	bool capture_round(ppu_thread& owner, u32 kind)
	{
		namespace match_kind = pbd::replay_memory::match_kind;
		const u32 boundary = pbd::fn_hook::current_tick.load();
		const auto due = round_to_record(owner, boundary);
		if (!due)
			return true;
		const u32 ordinal = *due;
		auto scores = read_scores();
		if (!scores)
			return true;
		bool read = true;
		auto carry = pbd::replay_carry::capture_game_values(owner, generation);
		auto point = json_value::object({{"initializer", json_value::number(kind)}, {"nativeOrdinal", json_value::number(ordinal)},
			{"frameCounter", number(pbd::supported_game::frame_counter, read)}, {"inputOffset", json_value::number(boundary - anchor)},
			{"spawnSelector", number(pbd::game_address::spawn_selector, read)},
			{"sourceSegment", json_value::number(pbd::fn_hook::current_segment.load())},
			{"scoreResult", std::move(*scores)}, {"generatorContext", generators(owner, read)}});
		if (carry)
			point.fields.emplace_back("carryOver", pbd::replay_carry::encode_game_values(*carry));
		else
			pbd_record_log.warning("Round %u retained values unavailable; the recording keeps its round coordinates.", ordinal + 1);
		if (!read)
		{
			pbd_record_log.warning("Round %u snapshot unavailable; the live game recording continues.", ordinal + 1);
			return true;
		}
		if (kind == match_kind::round_cleanup)
		{
			round_cleanup[ordinal] = std::move(point);
			return true;
		}
		if ((kind == match_kind::first_round && ordinal != 0) ||
			(kind == match_kind::later_round && (ordinal == 0 || round_cleanup[ordinal].kind == pbd::json::json_kind::null)))
			return true;
		// A round start holds nothing of the rounds before it, so a round where the throw break rule still tracks a press
		// it moved gets none.
		const auto lookahead = throw_break ? throw_break(true) : std::optional<pbd::throw_break::lookahead_setting>{pbd::throw_break::lookahead_setting{}};
		if (!lookahead)
		{
			pbd_record_log.warning("Round %u starts while the throw break rule tracks a press; the recording keeps no start for it.", ordinal + 1);
			return true;
		}
		const bool complete = carry && (kind == match_kind::first_round || round_cleanup[ordinal].find("carryOver"));
		auto capsule = json_value::object(
			{{"schema", json_value::string(complete ? "pbd-round-start-capsule-draft-2" : "pbd-round-start-capsule-draft-1")},
				{"anchor", json_value::string("before-native-round-initializer")},
				{"round", json_value::number(ordinal + 1)},
				{"cleanup", kind == match_kind::first_round ? json_value{} : round_cleanup[ordinal]},
				{"ready", std::move(point)},
				{"qualified", json_value::boolean(false)}});
		// Only a complete start (draft-2) names the rule's setting: an incomplete one (draft-1) keeps its coordinates
		// only, and the launcher refuses the whole game when a draft-1 round names it.
		if (complete && lookahead->any())
			capsule.fields.emplace_back(std::string(pbd::throw_break::record_key), pbd::throw_break::record_json(*lookahead));
		auto line = pbd::json::serialize(json_value::object({{"type", json_value::string("round_start")}, {"game", json_value::number(game)},
						{"boundary", json_value::number(boundary)}, {"capsule", std::move(capsule)}})) +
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

pbd::live_replay::live_replay() noexcept = default;
void pbd::live_replay::drain(const char* reason) noexcept
{
	if (!data)
		return;
	try
	{
		data->journal.finish(data->mutex, [&]
			{
				data->closed = true;
				data->abandon_game(reason);
			});
	}
	catch (...)
	{
		data->closed = true;
		pbd_record_log.error("Replay drain failed: %s", pbd::current_exception_text());
	}
}
bool pbd::live_replay::enabled() const noexcept
{
	// A failed observer must leave the confirmed-prefix path before it can turn journal refusal into session failure.
	// Between games there is no file, so no row is prepared.
	return data && !data->closed.load(std::memory_order_acquire) && data->journal.taking();
}
std::shared_ptr<const std::string> pbd::live_replay::game_start_record(u64 generation) const noexcept
{
	try
	{
		if (!data || data->generation != generation || data->checkpoint_source)
			return {};
		std::lock_guard lock(data->mutex);
		if (data->closed)
			return {};
		return data->read_start_record;
	}
	catch (...)
	{
		pbd_record_log.warning("Game-start record unavailable: %s", pbd::current_exception_text());
		return {};
	}
}
namespace
{
	// Binds one optional recording source under the replay's lock. A failed lock leaves the previous binding intact;
	// optional recording must not interrupt play.
	template <typename State, typename Source>
	void bind_source(State* data, Source State::* member, Source source) noexcept
	{
		try
		{
			if (!data)
				return;
			std::lock_guard lock(data->mutex);
			data->*member = std::move(source);
		}
		catch (...)
		{
			pbd_record_log.warning("Recording source not bound: %s", pbd::current_exception_text());
		}
	}
} // namespace
void pbd::live_replay::record_throw_break(throw_break_source source) noexcept
{
	bind_source(data.get(), &state::throw_break, std::move(source));
}
void pbd::live_replay::record_player_names(names_source source) noexcept
{
	bind_source(data.get(), &state::names, std::move(source));
}
void pbd::live_replay::record_player_stats(records_source source) noexcept
{
	bind_source(data.get(), &state::records, std::move(source));
}
void pbd::live_replay::record_custom_looks(looks_source source) noexcept
{
	bind_source(data.get(), &state::looks, std::move(source));
}
pbd::live_replay::~live_replay()
{
	auto* self = this;
	active.compare_exchange_strong(self, nullptr);
	close_incomplete("runtime_closed");
}
void pbd::live_replay::close_incomplete(const char* reason) noexcept
{
	if (!data)
		return;
	try
	{
		std::lock_guard lock(data->mutex);
		data->closed = true;
		data->abandon_game(reason);
	}
	catch (...)
	{
		pbd_record_log.error("Closing the replay recording failed: %s", pbd::current_exception_text());
		data->closed = true;
	}
}
void pbd::live_replay::abandon_game(const char* reason) noexcept
{
	if (!data)
		return;
	try
	{
		std::lock_guard lock(data->mutex);
		if (!data->closed)
			data->abandon_game(reason);
	}
	catch (...)
	{
		pbd_record_log.error("Abandoning the recorded game failed: %s", pbd::current_exception_text());
		data->closed = true;
	}
}
bool pbd::live_replay::requested() noexcept
{
	const char* text = pbd::configuration::current().find("PBD_REPLAY_V2_RECORD");
	return text && std::string_view(text) == "1";
}
bool pbd::live_replay::configure(u64 generation, const std::filesystem::path& run, bool session, bool lifecycle,
	bool playback_or_practice, u32 seed, std::array<player, 2> players, bool checkpoint_source) noexcept
{
	if (!requested())
		return true;
	try
	{
		if (data || !session || !lifecycle || playback_or_practice || !seed || !run.is_absolute() ||
			!pbd::supported_executable::running())
			return false;
		for (const auto& value : players)
			if (value.id.empty() || value.id.size() > 128 || value.name.empty() || value.name.size() > 128 ||
				!pbd::json::valid_utf8(value.id) || !pbd::json::valid_utf8(value.name))
				return false;
		auto s = std::make_unique<state>();
		s->generation = generation;
		s->seed = seed;
		s->players = std::move(players);
		s->checkpoint_source = checkpoint_source;
		s->directory = run / "replay-v2-live";
		s->journal.start([](u32 game, const char* error)
			{
				pbd_record_log.warning("Game %u is not fully recorded: %s", game, error);
			});
		if (!std::filesystem::create_directory(s->directory))
			return false;
		auto* empty = static_cast<pbd::live_replay*>(nullptr);
		data = std::move(s);
		if (!active.compare_exchange_strong(empty, this))
		{
			data.reset();
			return false;
		}
		return true;
	}
	catch (...)
	{
		pbd_record_log.warning("Replay recording setup failed: %s", pbd::current_exception_text());
		data.reset();
		return false;
	}
}
bool pbd::live_replay::function_event(ppu_thread& owner, u32 address) noexcept
{
	auto* recorder = active.load(std::memory_order_acquire);
	if (!recorder || !recorder->data || owner.id != pbd::supported_game::main_ppu_id)
		return true;
	auto& s = *recorder->data;
	namespace mem = pbd::replay_memory;
	try
	{
		if (s.generation != static_cast<u64>(Emu.GetEmulationIdentifier()) || pbd::fn_hook::current_pass.load())
			return true;
		if (address != mem::style_producer && address != mem::match_initialize)
			return true;
		std::lock_guard lock(s.mutex);
		if (s.closed)
			return true;
		if (address == mem::style_producer)
		{
			// The sample of the game before is not this one's, whether or not this one can be built.
			s.style_producer = {};
			bool read = true;
			s.style_producer = json_value::object({{"generatorContext", pbd::paired_start::start_generators(generators(owner, read))},
				{"nativeOrdinal", number(pbd::game_address::round_ordinal, read)}, {"nativeReplayFlag", number(pbd::game_address::replay_mode_flag, read)},
				{"leftRow", number(pbd::game_address::selected_rows[0], read)}, {"rightRow", number(pbd::game_address::selected_rows[1], read)}});
			s.style_producer_boundary = pbd::fn_hook::current_tick.load();
			if (!read)
			{
				// A game start without this sample is refused, so only the coming game goes unrecorded.
				s.style_producer = {};
				return false;
			}
		}
		if (address == mem::match_initialize && (owner.gpr[3] == mem::match_kind::versus_game || owner.gpr[3] == mem::match_kind::arcade_game))
			if (!s.start(owner, static_cast<u32>(owner.gpr[3])))
			{
				// This game has no recording and no start for watchers; the next game start is captured afresh.
				s.abandon_game("game_start_refused");
				pbd_record_log.warning("Game-start capture refused at 0x%x; this game is not recorded, gameplay continues.", address);
				return false;
			}
		if (address == mem::match_initialize && owner.gpr[3] == mem::match_kind::versus_game)
			pbd::anchor_dump::write(s.game, "live");
		if (address == mem::match_initialize && mem::match_kind::of_a_round(owner.gpr[3]))
			if (!s.capture_round(owner, static_cast<u32>(owner.gpr[3])))
			{
				s.abandon_game("round_start_refused");
				return false;
			}
		return true;
	}
	catch (...)
	{
		pbd_record_log.error("This game's recording stopped at 0x%x: %s", address, pbd::current_exception_text());
		recorder->abandon_game("recording_failed");
		return false;
	}
}
void pbd::live_replay::observe_boundary(u32 boundary, u32 scene) noexcept
{
	if (!data)
		return;
	auto& s = *data;
	try
	{
		std::lock_guard lock(s.mutex);
		if (s.closed || !s.journal || boundary <= s.anchor || s.end_boundary != ~0u)
			return;
		if (pbd::supported_game::battle_scene(scene))
			s.battle_seen = true;
		else if (s.battle_seen)
		{
			// Preserve results at the actual owner boundary, not when a delayed confirmed prefix catches up.
			bool read = true;
			auto left = guest_hex(pbd::game_address::actor(0) + pbd::actor_field::result, 4, read);
			auto right = guest_hex(pbd::game_address::actor(1) + pbd::actor_field::result, 4, read);
			if (!read)
			{
				s.abandon_game("game_result_unavailable");
				return;
			}
			s.end_boundary = boundary;
			s.end = json_value::object({{"type", json_value::string("game_end")}, {"game", json_value::number(s.game)},
				{"boundary", json_value::number(boundary)}, {"scoreLeftHex", std::move(left)},
				{"scoreRightHex", std::move(right)}, {"resultQualified", json_value::boolean(false)}});
			if (!s.finish_game())
				s.abandon_game("recording_failed");
		}
	}
	catch (...)
	{
		pbd_record_log.error("This game's recording stopped at boundary %u: %s", boundary, pbd::current_exception_text());
		abandon_game("recording_failed");
	}
}
bool pbd::live_replay::confirmed(u32 boundary, u32 segment, u32 counter, std::array<u16, 2> input,
	u32 scene, bool executed, const pbd::lobby_set::sync_facts& sync) noexcept
{
	if (!data)
		return true;
	auto& s = *data;
	try
	{
		std::lock_guard lock(s.mutex);
		if (s.closed || !s.journal.healthy())
			return false;
		if (!s.journal || boundary < s.next)
			return true;
		if (boundary > s.next)
			return false;
		++s.next;
		if (!executed)
			return s.append(json_value::object({{"type", json_value::string("alignment_gap")},
				{"boundary", json_value::number(boundary)}, {"sourceSegment", json_value::number(segment)}})) && s.finish_game();
		if (scene != pbd::supported_game::scene::pre_vs_load && !pbd::supported_game::battle_scene(scene))
			return false; // No character-select input in a game recording.
		if (!sync.verified || sync.boundary != boundary || sync.segment != segment || sync.scene != scene ||
			(pbd::supported_game::battle_scene(scene) && sync.mask != pbd::lobby_set::all_sync_regions))
			return false;
		const auto encoded = pbd::lobby_set::sync_record(sync);
		// Persistence runs on the journal writer; this callback only queues the captured immutable record.
		return s.append(json_value::object({{"type", json_value::string("input")}, {"boundary", json_value::number(boundary)},
			{"sourceSegment", json_value::number(segment)}, {"counter", json_value::number(counter)},
			{"leftDigital", json_value::number(input[0])}, {"rightDigital", json_value::number(input[1])},
			{"syncFacts", json_value::string(pbd::base64::encode(encoded, pbd::base64::alphabet::url))}})) && s.finish_game();
	}
	catch (...)
	{
		pbd_record_log.error("This game's recording stopped at boundary %u: %s", boundary, pbd::current_exception_text());
		abandon_game("recording_failed");
		return false;
	}
}
