#include "pbd_test_directory.h"
#include "test_switches.h"
#include "failing_allocations.h"
#include "custom_catalogue_fixture.h"
#include "replay_game_file_fixture.h"

#include "Emu/PBD/core/match/pbd_spectator_presentation.h"
#include "Emu/PBD/core/practice/pbd_throw_break_record.h"
#include "Emu/PBD/core/replay/pbd_replay_carry_codec.h"
#include "Emu/PBD/core/replay/pbd_replay_game_file.h"
#include "Emu/PBD/core/replay/pbd_replay_notices.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"
#include "Emu/PBD/emulator/replay/pbd_direct_match.h"
#include "Emu/PBD/emulator/replay/pbd_replay_capsule_start.h"
#include "Emu/PBD/emulator/replay/pbd_replay_file_source.h"
#include "Emu/PBD/emulator/replay/pbd_replay_standby.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// From a recording to the running game: the start that it names, the file on the disk and the held game that takes it.
namespace
{
	namespace replay = pbd::replay_game_file;
	using pbd::test::check;
	using pbd::test::closed_game;
	using pbd::test::open_game_capsule;
	using pbd::test::recorded_build;
	using pbd::test::replace;
	using pbd::test::with_sync_facts;

	pbd::json::result<pbd::replay_start::capsule_start> read_start_text(std::string_view text, std::uint32_t seed)
	{
		const auto parsed = pbd::replay_start::parse_capsule(text);
		if (!parsed.value)
			return {{}, parsed.error};
		return pbd::replay_start::read_capsule_start(*parsed.value, seed);
	}
} // namespace

// Every form in which a recorder stored a game passes each reader between the file and the running game: the first game and
// a later one, a start with every value that the game before it left, with none of them, and without any one of them.
PBD_TEST(PbdReplayGameFile, EveryStoredFormOfAGameLoads)
{
	using namespace pbd::replay_carry;
	using json = replay::json;
	game_values values{vs_match_history{3, {2, 1}}, previous_game_flow{{11, 1, 0, 44, 45}},
		actor_planar_terms{}, std::uint8_t{0}, actor_transform_sum{}, actor_descriptor_code{}, actor_descriptor_deltas{},
		actor_reaction_cursor{}, actor_motion_step{}, actor_last_reaction_code{}, actor_reaction_conditions{},
		actor_bone_segments{}, actor_reaction_result{}, actor_hit_contacts{}, actor_segment_deltas{},
		actor_scalar_bits{}, actor_scalar_bits{}, actor_scalar_bits{}, actor_records{}};
	values.camera.emplace();
	values.effects.emplace();
	values.background.emplace();
	values.projection = stage_projection{1159772150};
	const auto whole = encode_game_values(values);
	const auto check_loads = [](const json& carried, std::string_view number, const std::string& form)
	{
		auto start = open_game_capsule();
		start.fields.emplace_back("qualified", json::boolean(false));
		for (auto& [name, value] : start.fields)
			if (name == "carryOver")
				value.fields.insert(value.fields.end(), carried.fields.begin(), carried.fields.end());
		auto text = replace(closed_game, R"({"qualified":false,"selection":{"roundsToWin":1,"stage":17}})", pbd::json::serialize(start));
		text = replace(text, R"("roundsToWin":1,"stage":17,"score":{"left":1)", R"("roundsToWin":3,"stage":17,"score":{"left":3)");
		text = replace(text, R"("games":[{"number":1)", R"("games":[{"number":)" + std::string(number));
		text = replace(text, R"("match":{"number":1)", R"("match":{"number":)" + std::string(number));
		const auto file = replay::parse(with_sync_facts(text));
		check(replay::playback_refusal(file).empty(), form + " does not read: " + replay::playback_refusal(file));
		const auto read = pbd::replay_start::read_capsule_start(file.value->capsule, 123);
		check(read.value, form + " does not start: " + read.error);
		check(pbd::json::serialize(encode_game_values(read.value->carry)) == pbd::json::serialize(carried), form + " starts with other values");
	};
	check_loads(whole, "1", "a first game");
	check_loads(whole, "2", "a later game");
	check_loads(json::object({}), "1", "a start without the values");
	for (std::size_t i = 0; i < whole.fields.size(); ++i)
	{
		auto part = whole;
		part.fields.erase(part.fields.begin() + static_cast<std::ptrdiff_t>(i));
		check_loads(part, "1", "a start without " + whole.fields[i].first);
	}
}

PBD_TEST(PbdReplayGameFile, AnOpenGameStartReadsWithoutFinalScoreOrInputs)
{
	const auto cap = open_game_capsule();
	const auto text = pbd::json::serialize(cap);
	const auto start = read_start_text(std::string_view(text), 123);
	check(start.value, "a live start needs a finalized game file");
	check(start.value->left == 0 && start.value->right == 1 && start.value->stage == 17 &&
			  start.value->prior == 2 && start.value->mob_batches == 7 && start.value->counter == 90,
		"the live capsule start lost its resource choices or reseed context");
	check(start.value->handicaps == std::array<std::uint32_t, 2>{100, 125} && start.value->before_match->mt_index == 624,
		"the live capsule start lost its rules or random generator context");
	check(!pbd::replay_start::read_capsule_start(cap, 124).value, "another session's start is admitted");
	for (const auto* absent : {"\"stage\":14", "\"stage\":16", "\"stage\":35", "\"stage\":36", "\"stage\":38"})
		check(!read_start_text(
				  std::string_view(replace(text, "\"stage\":17", absent)), 123)
				  .value,
			"an unsupported stage is admitted");
	for (const auto* loadable : {"\"stage\":0", "\"stage\":13", "\"stage\":15", "\"stage\":37"})
	{
		const auto with_stage = replace(text, "\"stage\":17", loadable);
		const auto stage_start = read_start_text(std::string_view(with_stage), 123);
		check(stage_start.value && stage_start.value->stage == std::stoul(std::string(loadable).substr(8)),
			"an original stage or the boss stage is refused at a replay's start");
	}
	check(!read_start_text(
			  std::string_view(replace(text, "\"roundsOptionHex\":\"03\"", "\"roundsOptionHex\":\"02\"")), 123)
			  .value,
		"contradictory round settings are admitted");
	// Five wins to a game make nine rounds at most, and only two sides can hold a player.
	const auto with_rules = [&](const char* rounds_at_most, const char* players)
	{
		const auto rules = "000000000000000200000003" + std::string(rounds_at_most) + std::string(16, '0') + players;
		return read_start_text(
			std::string_view(replace(text, "000000000000000200000003" + std::string(32, '0'), rules)), 123);
	};
	check(with_rules("00000005", "00000003").value && with_rules("00000009", "00000003").value, "the game's own rules are refused");
	check(with_rules("0000000a", "00000003").error == "capsule_start_rules", "a tenth round is admitted");
	check(with_rules("00000005", "00000004").error == "capsule_start_rules", "a third player is admitted");
}

PBD_TEST(PbdReplayGameFile, GameStartRetainsTheFullRecordedReseedCount)
{
	const auto text = pbd::json::serialize(open_game_capsule());
	for (const auto count : {0u, 125u, 126u, 127u, 300u, 0xffffffffu})
	{
		const auto capsule = replace(text, "\"matchReseedsBefore\":2", "\"matchReseedsBefore\":" + std::to_string(count));
		const auto parsed = read_start_text(std::string_view(capsule), 123);
		check(parsed.value && parsed.value->prior == count, "the replay needs the recorded seed count without saturation");
	}
	const auto invalid = replace(text, "\"matchReseedsBefore\":2", "\"matchReseedsBefore\":4294967296");
	check(!read_start_text(std::string_view(invalid), 123).value,
		"the count must fit the replay epoch");
}

PBD_TEST(PbdReplayGameFile, TheThrowBreakRuleComesFromTheGameStart)
{
	// A recording names the throw break rule's L per side at its game start, only while some L is above 0, with the version of
	// the rule that ran. A game start that names it has its own schema, which builds without the rule refuse. One from before
	// the rule names none and plays without it; anything else in its place refuses the file.
	using json = replay::json;
	auto cap = open_game_capsule();
	const auto older = pbd::replay_start::read_capsule_start(cap, 123);
	check(older.value && !older.value->throw_break.any(), "an older start plays without the rule");
	const auto recorded = pbd::throw_break::lookahead_setting{{3, 3}};
	check(pbd::throw_break::capsule_schema(recorded) == "pbd-game-start-capsule-draft-3" &&
			  pbd::throw_break::capsule_schema({}) == "pbd-game-start-capsule-draft-2",
		"the schema says whether the game ran the rule");
	cap.fields.emplace_back(std::string(pbd::throw_break::record_key), pbd::throw_break::record_json(recorded));
	const auto stock_schema = pbd::json::serialize(cap);
	check(read_start_text(std::string_view(stock_schema), 123).error == "capsule_start_throw_break",
		"a start that names the rule under the stock schema");
	const auto text = replace(stock_schema, "pbd-game-start-capsule-draft-2", "pbd-game-start-capsule-draft-3");
	check(text.find("\"throwBreakLookahead\":{\"version\":3,\"left\":3,\"right\":3}") != std::string::npos, "the recorded form");
	const auto start = read_start_text(std::string_view(text), 123);
	check(start.value && start.value->throw_break == recorded, "the game start's L");
	const auto legacy = read_start_text(std::string_view(replace(text, "{\"version\":3,", "{\"version\":2,")), 123);
	check(legacy.value && legacy.value->throw_break.lookahead == recorded.lookahead && legacy.value->throw_break != recorded,
		"version 2 starts keep the old rule");
	const auto tech = pbd::throw_break::lookahead_setting{{2, 5}, true};
	const auto tech_json = pbd::throw_break::record_json(tech);
	check(pbd::throw_break::read_record(&tech_json) == tech, "the developer's tech-roll switch round trips");
	for (const char* bad : {"{\"version\":3,\"left\":0,\"right\":0}", "{\"version\":3,\"left\":7,\"right\":3}", "{\"version\":3,\"left\":3}",
			 "{\"version\":3,\"left\":3,\"right\":3,\"techRolls\":false}", "{\"version\":3,\"left\":3,\"right\":3,\"x\":1}", "{\"left\":3,\"right\":3}",
			 "{\"version\":4,\"left\":3,\"right\":3}", "[3,3]", "3"})
	{
		const auto refused = read_start_text(
			std::string_view(replace(text, "{\"version\":3,\"left\":3,\"right\":3}", bad)), 123);
		check(!refused.value && refused.error == "capsule_start_throw_break", std::string("refused: ") + bad);
	}
	const auto without = read_start_text(
		std::string_view(replace(text, ",\"throwBreakLookahead\":{\"version\":3,\"left\":3,\"right\":3}", "")), 123);
	check(!without.value && without.error == "capsule_start_throw_break", "the rule's schema without the rule");
	// A recording of the retired rule, which read the held fighter's whole word ahead, refuses with its own reason.
	check(read_start_text(std::string_view(replace(text, "{\"version\":3,", "{\"version\":1,")), 123).error ==
			  pbd::throw_break::retired_refusal,
		"a game start of the retired rule");
	check(read_start_text(std::string_view(replace(text, "capsule-draft-3", "capsule-draft-5")), 123).error ==
			  "capsule_start_identity",
		"an unknown schema");
}

PBD_TEST(PbdReplayGameFile, RecordedPlacementNoticesFollowTheSameIntroAndRoundScreens)
{
	using namespace pbd::replay_notices;
	namespace notices = pbd::set_notices;
	notices::set_view live;
	live.mode = notices::set_mode::ranked;
	live.placements = {pbd::rank_stakes::placement{2, 5}, std::nullopt};
	auto shown = notices::compose(live);
	shown.generation = 7;
	const auto recorded = capture(shown, 7);
	check(recorded && !capture(shown, 8), "another emulation's counts were recorded");
	auto cap = open_game_capsule();
	check(!pbd::replay_start::read_capsule_start(cap, 123).value->placements, "an older start invents placement");
	cap.fields.emplace_back("placements", *recorded);
	const auto start = read_start_text(
		std::string_view(pbd::json::serialize(cap)), 123);
	check(start.value && start.value->placements, "a recorded placement does not reach the viewer start");
	check((*start.value->placements)[0] == pbd::rank_stakes::placement{2, 5} && !(*start.value->placements)[1]);
	const auto& counts = *start.value->placements;
	check(notices::intro_pill(compose(counts, 17, 1, true, {}, {}, {})), "the placing player's intro lost its pill");
	check(!notices::intro_pill(compose(counts, 17, 2, true, {}, {}, {})), "the placed opponent acquired a pill");
	check(!notices::intro_pill(compose(counts, 17, 1, false, {}, {}, {})), "a later round repeated the first intro");
	check(!notices::intro_pill(compose(counts, 17, 1, true, {}, {}, {0, 1})), "placement covers the native Ranked pill");
	for (const auto phase : {4u, 5u, 8u})
	{
		const auto round = compose(counts, 17, phase, false, {true, true}, {}, {});
		check(notices::life_plate(round, 0) && !notices::life_plate(round, 1), "the round call/fight lost the correct plate");
		check(notices::placing_words(round.sides[0].shown.done, round.sides[0].shown.total) == "Placing 2/5");
	}
	check(!notices::life_plate(compose(counts, 17, 8, false, {true, true}, {true, false}, {}), 0), "promotion leaves placement on top");
	check(!notices::life_plate(compose(counts, 17, 9, false, {true, true}, {}, {}), 0), "a result screen keeps the fight plate");
	check(!notices::life_plate(compose(counts, 17, 4, false, {}, {}, {}), 0), "a hidden native plate gains an overlay");
	const placements both{pbd::rank_stakes::placement{0, 5}, pbd::rank_stakes::placement{5, 5}};
	check(notices::intro_pill(compose(both, 16, 2, true, {}, {}, {})), "a placing right side lost its own intro");
	check(!notices::intro_pill(compose(placements{}, 17, 1, true, {}, {}, {})), "already placed players gained a notice");
	for (const auto text : {"null", "[]", "[null]", "[null,null,null]", "[{},null]", "[{\"done\":0,\"total\":0},null]",
			 "[{\"done\":6,\"total\":5},null]", "[null,{\"done\":1,\"total\":11}]", "[{\"done\":-1,\"total\":5},null]",
			 "[{\"done\":1,\"total\":5,\"extra\":0},null]"})
	{
		auto malformed = open_game_capsule();
		malformed.fields.emplace_back("placements", *pbd::json::json_parser(text).parse().value);
		const auto refused = pbd::replay_start::read_capsule_start(malformed, 123);
		check(!refused.value && refused.error == "capsule_start_placements");
		const auto saved = pbd::replay_start::read_capsule_start(malformed, 123, pbd::replay_start::source::saved_game);
		check(saved.value && !saved.value->placements, "A bad placement notice blocked the game or reached the overlay");
	}
	shown.mode = notices::set_mode::quick;
	check(!capture(shown, 7), "Quick Match was labeled as placement");
	shown.mode = notices::set_mode::ranked;
	shown.active = false;
	check(!capture(shown, 7), "an inactive set was recorded");
}

PBD_TEST(PbdReplayGameFile, RecordedRanksComeFromTheGameStartAndOlderRecordingsRemainReadable)
{
	auto cap = open_game_capsule();
	const auto older = pbd::replay_start::read_capsule_start(cap, 123);
	check(older.value && older.value->ranks == std::array<std::uint32_t, 2>{0, 0});
	cap.fields.emplace_back("players", replay::json::array({replay::json::object({{"rank", replay::json::number(22)}}),
										   replay::json::object({{"rank", replay::json::number(15)}})}));
	const auto text = pbd::json::serialize(cap);
	const auto recorded = read_start_text(std::string_view(text), 123);
	check(recorded.value && recorded.value->ranks == std::array<std::uint32_t, 2>{22, 15});
	for (const auto* bad : {"-1", "37", "1.5", "null", "\"22\""})
		check(!read_start_text(std::string_view(replace(text, "\"rank\":22", std::string("\"rank\":") + bad)), 123).value, bad);
}

// The PLAYER DATA numbers each bar showed come from the game start, for a saved replay and a watcher's capsule start alike.
// Display only: a start without them, or with an invalid pair, reads as zeros and is never refused.
PBD_TEST(PbdReplayGameFile, RecordedPlayerDataComesFromTheGameStartAndIsDisplayOnly)
{
	using pbd::game_profile::record;
	auto cap = open_game_capsule();
	const auto older = pbd::replay_start::read_capsule_start(cap, 123);
	check(older.value && older.value->records == std::array<record, 2>{}, "an older start invents PLAYER DATA numbers");
	cap.fields.emplace_back("players", replay::json::array({replay::json::object({{"rank", replay::json::number(22)}, {"wins", replay::json::number(41)},
																{"losses", replay::json::number(30)}}),
										   replay::json::object({{"rank", replay::json::number(15)}})}));
	const auto text = pbd::json::serialize(cap);
	const auto recorded = read_start_text(std::string_view(text), 123);
	check(recorded.value && recorded.value->records[0] == record{41, 30} && recorded.value->records[1] == record{});
	check(recorded.value->ranks == std::array<std::uint32_t, 2>{22, 15});
	// A watcher's capsule start hands over the parsed payload.
	const auto watched = pbd::replay_start::read_capsule_start(cap, 123);
	check(watched.value && watched.value->records[0] == record{41, 30});
	const auto most = read_start_text(std::string_view(replace(text, "\"wins\":41", "\"wins\":99999")), 123);
	check(most.value && most.value->records[0] == record{99999, 30});
	for (const auto* bad : {"-1", "100000", "1.5", "null", "\"41\""})
	{
		const auto read = read_start_text(std::string_view(replace(text, "\"wins\":41", std::string("\"wins\":") + bad)), 123);
		check(read.value && read.value->records[0] == record{} && read.value->ranks == std::array<std::uint32_t, 2>{22, 15}, bad);
	}
	// Only one of the pair reads as none.
	const auto half = read_start_text(std::string_view(replace(text, ",\"losses\":30", "")), 123);
	check(half.value && half.value->records[0] == record{});
}

// The recorder's players read back as written: the rank, and the PLAYER DATA numbers only for a side whose bar showed a record.
PBD_TEST(PbdReplayGameFile, RecordedPlayersRoundTripThroughTheGameStart)
{
	using pbd::game_profile::record;
	using pbd::replay_start::capsule_player;
	const auto left = capsule_player("p_left", "Left", 8, 1, 0, 22, record{41, 30});
	const auto right = capsule_player("p_right", "Right", 3, 0, 1, 15, std::nullopt);
	check(pbd::json::serialize(left) ==
		  R"({"id":"p_left","name":"Left","fighter":8,"costume":1,"row":0,"rank":22,"wins":41,"losses":30})");
	check(!right.find("wins") && !right.find("losses"));
	auto cap = open_game_capsule();
	cap.fields.emplace_back("players", replay::json::array({left, right}));
	const auto text = pbd::json::serialize(cap);
	const auto read = read_start_text(std::string_view(text), 123);
	check(read.value && read.value->ranks == std::array<std::uint32_t, 2>{22, 15});
	check(read.value->records == std::array<record, 2>{record{41, 30}, record{}});
	// The most the bar shows, and an explicit zero record, read back as written.
	cap = open_game_capsule();
	cap.fields.emplace_back("players", replay::json::array({capsule_player("p_left", "Left", 8, 1, 0, 0, record{99999, 99999}),
										   capsule_player("p_right", "Right", 3, 0, 1, 0, record{})}));
	const auto most = pbd::replay_start::read_capsule_start(cap, 123);
	check(most.value && most.value->records == std::array<record, 2>{record{99999, 99999}, record{}});
}

PBD_TEST(PbdReplayGameFile, CustomLooksRequireTheirSchemaAndPreserveTheThrowRule)
{
	using json = replay::json;
	using namespace pbd::custom_wire;
	auto cap = open_game_capsule();
	const drawn wanted{3, pack(pbd::custom_look::look{0})};
	cap.fields.emplace_back("players", json::array({pbd::replay_start::capsule_player("left", "Left", 0, 0, 0, 0, {}, wanted),
										   pbd::replay_start::capsule_player("right", "Right", 0, 1, 1, 0, {})}));
	const auto old_text = pbd::json::serialize(cap);
	check(read_start_text(std::string_view(old_text), 123).error == "capsule_start_look_schema");
	const auto text = replace(old_text, "capsule-draft-2", "capsule-draft-4");
	check(read_start_text(std::string_view(text), 123).error == "custom_catalogue_rejected");
	const pbd::test::custom_catalogue_scope fixture;
	const auto parsed = read_start_text(std::string_view(text), 123);
	check(parsed.value && parsed.value->looks[0] == wanted && !parsed.value->looks[1] && !parsed.value->throw_break.any());
	check(capsule_matches(cap, {0, 1}, {wanted, std::nullopt}));
	check(!capsule_matches(cap, {0, 1}, {}));
	check(!capsule_matches(cap, {1, 0}, {wanted, std::nullopt}));
	const auto combined = replace(text, "\"initializer\":2", "\"initializer\":2,\"throwBreakLookahead\":{\"version\":2,\"left\":3,\"right\":3}");
	const auto both = read_start_text(std::string_view(combined), 123);
	check(both.value && both.value->looks == parsed.value->looks && both.value->throw_break.lookahead == std::array<std::uint32_t, 2>{3, 3});
	for (const auto wrong : {replace(text, "\"slot\":3", "\"slot\":0"), replace(text, "00ffffffffffffffffffffff", "01ffffffffffffffffffffff"),
			 replace(text, "\"look\":", "\"missingLook\":"), replace(text, "capsule-draft-4", "capsule-draft-3")})
		check(!read_start_text(std::string_view(wrong), 123).value);
}

PBD_TEST(PbdReplayGameFile, ARefusedRecordingNamesItsReason)
{
	const pbd::test::temporary_directory directory;
	const auto path = directory.path / "game.pbdreplay";
	const auto read = [&](const std::string& text, std::string_view digest = {})
	{
		std::ofstream(path, std::ios::binary) << text;
		return replay::read_file(path, digest);
	};
	const auto playable = with_sync_facts(closed_game);
	check(read(playable).value);
	check(read("").error == "replay_file_size");
	check(read(playable, recorded_build).error == "replay_file_digest");
	check(read(closed_game).error == "replay_sync_facts_required");
	// The reader's own reason, whatever it is.
	for (const auto& wrong : {playable.substr(0, 200), replace(playable, "pbd-replay-v2", "pbd-replay-v1"), replace(playable, "\"ticks\":1", "\"ticks\":2")})
	{
		const auto expected = replay::parse(wrong).error;
		check(!expected.empty() && read(wrong).error == expected, expected);
	}
	// A start that never reaches the file names its reason too.
	pbd::direct_match direct;
	check(!*direct.refusal());
	check(!direct.configure_file(1, true, 0, path, {}) && direct.refusal() == std::string_view("replay_start_conflict"));
	check(!direct.configure_file(1, true, 1, "relative.pbdreplay", {}) && direct.refusal() == std::string_view("replay_file_path"));
	check(!direct.configure_file(1, true, 1, path, {}) && direct.refusal() == std::string_view("replay_game_version"));
}

PBD_TEST(PbdReplayGameFile, StandbyBindRequiresACompletedFileAndEveryReadyIdentity)
{
	namespace standby = pbd::replay_standby;
#ifdef _WIN32
	const std::string path = "C:/replays/game.pbdreplay";
#else
	const std::string path = "/replays/game.pbdreplay";
#endif
	const std::string digest(64, 'a');
	const std::string text = "{\"schema\":\"pbd-replay-standby-bind-1\",\"nativeGeneration\":\"18446744073709551615\","
	                         "\"seed\":4294967295,\"replayFile\":\"" +
	                         path + "\",\"checkpointSha256\":\"" + digest +
	                         "\",\"emulatorSha256\":\"" + digest + "\",\"recipeSha256\":\"" + digest + "\",\"replaySha256\":\"" + digest + "\"}";
	const auto parsed = standby::parse(text);
	check(parsed.value && parsed.value->generation == UINT64_MAX && parsed.value->seed == UINT32_MAX);
	for (const auto& invalid : {
			 replace(text, "18446744073709551615", "18446744073709551616"),
			 replace(text, "18446744073709551615", "0"), replace(text, "4294967295", "0"),
			 replace(text, "4294967295", "4294967296"), replace(text, "4294967295", "-1"),
			 replace(text, path, "game.pbdreplay"), replace(text, ".pbdreplay", ".json"),
			 replace(text, "\"replaySha256\"", "\"unknown\""), replace(text, digest, std::string(64, 'A')),
			 text + std::string(8192, ' ')})
		check(!standby::parse(invalid).value, "standby admitted an incomplete or malformed bind");
	struct ready_identity
	{
		std::uint64_t native_generation;
		std::string checkpoint, emulator, recipe;
	};
	ready_identity ready{UINT64_MAX, digest, digest, digest};
	check(!standby::identity_refusal(*parsed.value, ready));
	ready.native_generation = 1;
	check(std::string_view(standby::identity_refusal(*parsed.value, ready)) == "replay_standby_generation");
	ready.native_generation = UINT64_MAX;
	for (auto* field : {&ready.checkpoint, &ready.emulator, &ready.recipe})
	{
		*field = std::string(64, 'b');
		check(standby::identity_refusal(*parsed.value, ready));
		*field = digest;
	}
	const auto bound = pbd::json::json_parser(standby::bound_text(*parsed.value), 64).parse();
	check(bound.value && pbd::json::is(bound.value->find("type"), "bound") &&
		  pbd::json::is(bound.value->find("replaySha256"), digest));
}

PBD_TEST(PbdReplayGameFile, SavedReplayAdoptionRetiresOnlyItsLiveWatchingCover)
{
	namespace standby = pbd::replay_standby;
	namespace held = pbd::held_presentation;
	namespace spectator = pbd::spectator;
	const standby::bind_record binding{123, 456, {}, std::string(64, 'a'), std::string(64, 'b'),
		std::string(64, 'c'), std::string(64, 'd')};
	spectator::publish_presentation(binding.generation, {});
	check(spectator::load_presentation(binding.generation).active && spectator::load_presentation(binding.generation).hidden);
	check(!spectator::load_presentation(binding.generation + 1).active, "an unpublished generation acquired a live cover");
	held::lifecycle match(held::purpose::match);
	check(!standby::bind_presentation({}, binding, match));
	check(spectator::load_presentation(binding.generation).active, "a refused replay bind removed the live cover");
	held::lifecycle replay(held::purpose::replay);
	check(standby::bind_presentation({}, binding, replay));
	check(!spectator::load_presentation(binding.generation).active, "the live preparation cover still obscures the saved game");
	check(!replay.can_show(), "retiring the cover bypassed the held game's picture gate");
	check(!spectator::load_presentation(binding.generation + 1).active, "saved playback activated an unpublished generation");
	spectator::presentation watching;
	watching.hidden = false;
	watching.left_name = "Ant";
	spectator::publish_presentation(binding.generation + 1, watching);
	check(!standby::bind_presentation({}, binding, replay), "the same held game bound twice");
	const auto replacement = spectator::load_presentation(binding.generation + 1);
	check(replacement.active && !replacement.hidden && replacement.left_name == watching.left_name,
		"a refused replay bind changed the replacement watch");
	check(!spectator::load_presentation(binding.generation).active, "the replacement watch reactivated the saved game's cover");
	standby::current_report() = {};
	spectator::publish_presentation(0, {});
}

PBD_TEST(PbdReplayGameFile, AFailedPathCopyCannotTurnAReplayIntoAnOrdinaryGame)
{
	const pbd::test::temporary_directory directory;
	const auto path = directory.path / (std::string(120, 'x') + ".pbdreplay");
	const pbd::test::test_switches switches{{"PBD_REPLAY_V2_GAME", pbd::env::to_utf8(path)}};
	pbd::direct_match control;
	check(!control.configure(1, true, 1) && std::string_view(control.refusal()) != "replay_file_path");
	pbd::direct_match direct;
	bool requested = false, configured = true;
	{
		const pbd::test::failing_allocations fail{100};
		requested = pbd::direct_match::requested();
		configured = direct.configure(1, true, 1);
	}
	check(requested && !configured && std::string_view(direct.refusal()) == "replay_file_path");
}
