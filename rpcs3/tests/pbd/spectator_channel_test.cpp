// Mirror the native latch's include order: both headers add names to namespace pbd.
#include "pbd_test.h"

#include "Emu/PBD/core/rollback/pbd_update_script.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"
#include "Emu/PBD/core/match/pbd_spectator_channel_input.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include <iterator>
#include <optional>
#include <cstdlib>
#include <stdexcept>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <share.h>
#endif

using pbd::test::check;
using namespace pbd::json::detail;

#include "spectator_channel_model.h"
// namespace

namespace
{
	struct paired_environment
	{
		std::array<std::string, 2> previous;
		std::array<bool, 2> present{};
		static constexpr std::array<const char*, 2> names{"PBD_SPECTATOR_NATIVE_2", "PBD_SPECTATOR_NATIVE_3"};
		static void set(const char* name, const char* text)
		{
#ifdef _WIN32
			_putenv_s(name, text ? text : "");
#else
			if (text)
				setenv(name, text, 1);
			else
				unsetenv(name);
#endif
			pbd::configuration::capture();
		}
		paired_environment()
		{
			for (std::size_t i = 0; i < names.size(); ++i)
			{
				if (const auto* text = std::getenv(names[i]))
				{
					present[i] = true;
					previous[i] = text;
				}
				set(names[i], "1");
			}
		}
		~paired_environment()
		{
			for (std::size_t i = 0; i < names.size(); ++i)
				set(names[i], present[i] ? previous[i].c_str() : nullptr);
		}
	};
	// Host-local words can differ between the pair, while rules and gameplay words agree.
	value paired_generators(u32 ambient)
	{
		std::vector<value> words;
		words.reserve(624);
		for (u32 i = 0; i < 624; ++i)
			words.push_back(value::number(ambient + 17 * i));
		return value::object({{"sharedLibc140Hex", value::string(std::string(280, '0'))},
			{"flowLcg", value::array({value::number(41), value::number(79)})},
			{"mt", value::object({{"index", value::number(ambient % 625)}, {"words", value::array(std::move(words))}})},
			{"network", value::object({{"matchSeedLcg", value::number(7)}, {"state", value::number(9)}, {"count", value::number(2)}})},
			{"mokujin", value::object({{"stylesHex", value::string(std::string(36, '0'))},
				{"eligibilityHex", value::string(std::string(16, '0'))}})}});
	}

	value paired_capsule(const manifest& m, u32 ambient, u32 source, u32 segment)
	{
		namespace carry = pbd::replay_carry;
		carry::game_values saved;
		saved.history = carry::vs_match_history{1, {1, 0}};
		saved.flow.emplace();
		saved.planar.emplace();
		saved.descriptor_derived_flag = std::uint8_t{1};
		saved.transform_sum.emplace();
		saved.descriptor_code.emplace();
		saved.descriptor_deltas.emplace();
		saved.reaction_cursor.emplace();
		saved.motion_step.emplace();
		saved.last_reaction_code.emplace();
		saved.reaction_conditions.emplace();
		saved.bone_segments.emplace();
		saved.bone_segments->ports[0][0].end_bits[0] = 0x3f800000;
		saved.reaction_result.emplace();
		saved.hit_contacts.emplace();
		saved.segment_deltas.emplace();
		saved.prior_life.emplace();
		saved.reaction_scalar.emplace();
		saved.previous_blend_weight.emplace();
		saved.records.emplace();
		for (std::size_t side = 0; side < 2; ++side)
			saved.records->bytes[side * pbd::replay_memory::actor_stride + pbd::replay_memory::actor_bone_root] =
				static_cast<std::uint8_t>(ambient + side);
		auto retained = carry::encode_game_values(saved);
		retained.fields.emplace_back("nativeOrdinal", value::number(1));
		retained.fields.emplace_back("appliedHandicapPercent", value::array({value::number(100), value::number(100)}));
		retained.fields.emplace_back("nativeInputContext", value::object({{"schema", value::string("dr-native-keyread-clock-draft-1")},
			{"counter", value::number(source + ambient)}}));
		retained.fields.emplace_back("nativeReplayFlag", value::number(0));
		retained.fields.emplace_back("styleProducer", value::object({{"nativeReplayFlag", value::number(0)},
			{"nativeOrdinal", value::number(1)}, {"leftRow", value::number(m.left)}, {"rightRow", value::number(m.right)},
			{"generatorContext", paired_generators(ambient + 8)}}));
		retained.fields.emplace_back("styleProducerBoundary", value::number(source - 2));
		retained.fields.emplace_back("roundOptionBytesHex", value::string(std::string(26, '0')));
		retained.fields.emplace_back("roundsOptionHex", value::string("03"));
		retained.fields.emplace_back("gameRuleWordsHex", value::string("000000000000000200000003" + std::string(64, '0')));

		const pbd::throw_break::lookahead_setting lookahead{{1, 1}, false};
		return value::object({{"schema", value::string(std::string(pbd::throw_break::capsule_schema(lookahead)))},
			{"anchor", value::string("before-native-match-initializer")}, {"initializer", value::number(2)},
			{"sessionSeed", value::number(m.seed)},
			{"selection", value::object({{"stage", value::number(m.stage)}, {"leftRow", value::number(m.left)},
				{"rightRow", value::number(m.right)}, {"roundsToWin", value::number(m.rounds)}, {"roundTimeIndex", value::number(2)}})},
			{"hostContext", value::object({{"sourceSegment", value::number(segment)}, {"matchReseedsBefore", value::number(2)},
				{"mobBatchesBefore", value::number(7)}, {"segmentCounter", value::number(source)}})},
			{"generatorContext", paired_generators(ambient)}, {"carryOver", std::move(retained)},
			{"throwBreakLookahead", pbd::throw_break::record_json(lookahead)}});
	}

	std::string paired_fixture(u32 variant)
	{
		using pbd::set_channel::detail::serialize;
		const auto m = identity();
		const u32 source = 440 + 103 * variant, origin = source - 5 - variant, first = source + 1 - origin;
		const u32 game = 2 + variant, segment = 4 + variant, input_segment = segment + variant;
		const auto left = paired_capsule(m, 13 + variant, source, segment);
		const auto right = paired_capsule(m, 21 + variant, source, segment);
		const auto envelope = [&](const value& capsule, u32 generation, char identity_digit)
		{
			const auto text = serialize(value::object({{"schema", value::string("pbd-game-start-capsule-envelope-1")},
				{"game", value::number(game)}, {"sourceBoundary", value::number(source)}, {"capsule", capsule},
				{"build", value::object({{"emulatorSha256", value::string(m.emulator)},
					{"gameExecutableSha256", value::string(std::string(64, 'd'))}, {"capsuleSchema", *capsule.find("schema")}})}}));
			// The local watcher checks the identifier's shape. Network authentication is outside this test.
			return value::object({{"generation", value::string(std::to_string(generation))},
				{"envelope", value::string(text)}, {"envelopeIdentity", value::string(std::string(64, identity_digit))}});
		};
		std::vector<std::uint8_t> facts(48);
		put(facts, 0, source + 1, 4);
		put(facts, 4, input_segment, 4);
		put(facts, 8, 0x8000004du + source + 1, 4);
		put(facts, 12, 17, 4);
		put(facts, 16, 7, 4);
		put(facts, 24, 11, 8);
		put(facts, 32, 22, 8);
		put(facts, 40, 33, 8);
		const auto proof = value::object({{"encoding", value::string("pbd-sync-facts-v1")},
			{"definition", value::string("pbd-peer-sync-v3")}, {"firstFrame", value::number(first)},
			{"factsHex", value::string(pbd::json::lower_hex(facts))}});
		const auto pair = value::object({{"schema", value::string("pbd-paired-game-start-1")}, {"source", value::string("left")},
			{"captures", value::object({{"left", envelope(left, 41, 'e')}, {"right", envelope(right, 52, 'f')}})},
			{"proof", proof}});
		const auto start = value::object({{"gameNumber", value::number(game)}, {"sourceGame", value::number(game)},
			{"firstFrame", value::number(first)}, {"sourceBoundary", value::number(source)}, {"gameOrigin", value::number(origin)},
			{"sourceSegment", value::number(segment)}, {"inputSegment", value::number(input_segment)},
			{"recordingEmulatorSha256", value::string(m.emulator)}, {"capsule", left}, {"pairedStart", pair}});
		const auto policy = value::object({{"sessionStartSkip", value::boolean(false)}, {"exitGate", value::boolean(false)},
			{"phaseDelay", value::boolean(false)}, {"keyedDraws", value::boolean(false)}, {"battleClockVersion", value::number(1)},
			{"menuHashMask", value::number(7)}});
		return serialize(value::object({{"schema", value::string("pbd-spectator-session-2")},
			{"generation", value::string(std::to_string(m.generation))}, {"bindingDigest", value::string(hex(m.binding))},
			{"seed", value::number(m.seed)}, {"build", value::string(m.build)}, {"compat", value::string(m.compat)},
			{"titleId", value::string(m.title)}, {"emulatorSha256", value::string(m.emulator)},
			{"checkpointSha256", value::string(m.checkpoint)}, {"recipeSha256", value::string(m.recipe)},
			{"stageId", value::number(m.stage)}, {"leftCharacterRow", value::number(m.left)}, {"rightCharacterRow", value::number(m.right)},
			{"roundsPerGame", value::number(m.rounds)}, {"syncEncoding", value::string("pbd-sync-facts-v1")},
			{"syncDefinition", value::string("pbd-peer-sync-v3")}, {"appliedEncoding", value::string("pbd-applied-pad-v1")},
			{"inputPolicy", policy}, {"capsuleStart", start}}));
	}
	value& edit(value& item, std::string_view key)
	{
		for (auto& field : item.fields)
			if (field.first == key)
				return field.second;
		throw std::runtime_error("missing_fixture_field");
	}
} // namespace

PBD_TEST(PbdSpectatorChannel, OriginalPairedGameStartsRequireTheirOwnSessionVersion)
{
	const paired_environment environment;
	for (const u32 variant : {0u, 1u})
	{
		sample_document f(750);
		const auto text = paired_fixture(variant);
		f.write("spectator-session.json", text);
		const auto admitted = read_manifest(f.directory);
		check(admitted.value, "both synthetic peer pairs and their first-frame proofs admit");
		auto root = pbd::set_channel::detail::json_parser(text, 16384, 262144, 262144).parse();
		check(root.value);
		edit(*root.value, "schema") = value::string("pbd-spectator-session-1");
		f.write("spectator-session.json", pbd::set_channel::detail::serialize(*root.value));
		check(!read_manifest(f.directory).value, "paired data cannot use the older exact-agreement session");
		paired_environment::set("PBD_SPECTATOR_NATIVE_3", nullptr);
		f.write("spectator-session.json", text);
		check(!read_manifest(f.directory).value, "the new native capability must be enabled");
		paired_environment::set("PBD_SPECTATOR_NATIVE_3", "1");
		edit(*root.value, "schema") = value::string("pbd-spectator-session-2");
		auto& pair = edit(edit(*root.value, "capsuleStart"), "pairedStart");
		auto& capture = edit(edit(pair, "captures"), "right");
		auto envelope = pbd::set_channel::detail::json_parser(edit(capture, "envelope").text, 16384, 65536, 65536).parse();
		check(envelope.value);
		auto& flow = edit(edit(edit(*envelope.value, "capsule"), "generatorContext"), "flowLcg");
		u32 flow_word = 0;
		check(pbd::json::detail::number32(&flow.items[0], 0, 0xffffffffu, flow_word));
		flow.items[0] = value::number(flow_word ^ 1u);
		edit(capture, "envelope") = value::string(pbd::set_channel::detail::serialize(*envelope.value));
		f.write("spectator-session.json", pbd::set_channel::detail::serialize(*root.value));
		check(!read_manifest(f.directory).value, "an unlisted generator difference refuses");
	}
}

PBD_TEST(PbdSpectatorChannel, PairedFirstFrameMustExecuteItsOriginalFullProof)
{
	const paired_environment environment;
	sample_document source(751);
	const auto text = paired_fixture(0);
	source.write("spectator-session.json", text);
	const auto parsed = read_manifest(source.directory);
	check(parsed.value && parsed.value->watch_paired, "the watch starts from a verified paired manifest");
	auto binding = *parsed.value;
	binding.binding = identity().binding;
	binding.generation = 123;
	const auto root = pbd::set_channel::detail::json_parser(text, 16384, 262144, 262144).parse();
	check(root.value);
	const auto* pair = root.value->find("capsuleStart")->find("pairedStart");
	std::array<std::uint8_t, 48> facts{};
	check(pbd::json::parse_lower_hex(pair->find("proof")->find("factsHex")->text, facts));
	const auto boundary = le32(facts.data()), segment = le32(facts.data() + 4), counter = le32(facts.data() + 8), scene = le32(facts.data() + 12);
	// Test the original proof, a substituted first packet, a fighter difference, an exact background difference,
	// an allowed background difference in normal mode, and an input-history difference.
	for (unsigned variant = 0; variant < 6; ++variant)
	{
		auto watched = binding;
		watched.exact_hashes = variant == 3;
		sample_document f(752 + variant, false, watched);
		check(f.input.prepare(9, 0x01000000, 0, 0x8000004d, binding.checkpoint, binding.emulator));
		f.control("\"type\":\"begin_game\",\"gameNumber\":2,\"originBoundary\":" + std::to_string(binding.watch_game_origin) +
			",\"originCounter\":2147483725,\"kind\":\"capsule_start\",\"stageId\":" + std::to_string(binding.stage) +
			",\"leftCharacterRow\":" + std::to_string(binding.left) + ",\"rightCharacterRow\":" + std::to_string(binding.right) + ",\"roundsPerGame\":3,\"throwBreakLookahead\":" +
			pbd::set_channel::detail::serialize(*root.value->find("capsuleStart")->find("capsule")->find("throwBreakLookahead")));
		auto packet_facts = facts;
		if (variant == 1)
			packet_facts[24] ^= 1;
		// The declared throw-break rule holds one successor while the first frame executes.
		f.packet(1, 2, binding.watch_first_frame, boundary, 2, false, 0x40, {}, segment, scene, &packet_facts);
		check(f.input.poll_input(test_hash) == (variant != 1));
		if (variant == 1) { check(f.input.reason() == "capsule_proof_mismatch"); continue; }
		check(f.input.set_native_anchor(900));
		check(f.input.reserve());
		std::array<u64, 3> combat{le64(facts.data() + 24), le64(facts.data() + 32), le64(facts.data() + 40)};
		if (variant == 2)
			combat[0] ^= 1;
		if (variant == 3 || variant == 4)
			combat[1] ^= 1;
		if (variant == 5)
			combat[2] ^= 1;
		std::vector<u32> noted;
		const auto note = [&noted](u32 region)
		{
			noted.push_back(region);
		};
		const bool may_continue = variant == 0 || variant == 4;
		check(f.input.verify_state(900, segment, scene, counter, 7, combat, note) == may_continue);
		if (!may_continue)
			check(f.input.reason() == "peer_sync_hash_mismatch" && f.input.consumed() == binding.watch_first_frame,
				"the required hash on a paired first frame cannot be skipped");
		if (variant == 4)
			check(noted == std::vector<u32>{pbd::replay_difference::background_region});
		else
			check(noted.empty(), "a matching or refused paired first frame does not report a continued difference");
	}
}

template <typename Manifest>
void bind_capsule_input_segment(Manifest& binding, u32 segment)
{
	// Older manifests have no explicit input-segment member; the coordinate assertions still exercise their reader.
	if constexpr (requires { binding.input_segment; })
		binding.input_segment = segment;
}

PBD_TEST(PbdSpectatorChannel, CapsuleBindsTheFirstConfirmedInputSegment)
{
	for (const auto segment : {19u, 20u, 21u})
	{
		auto binding = identity();
		binding.start_capsule = "{}";
		binding.capsule_game = 2;
		binding.source_origin = 13893;
		binding.watch_game_origin = 13553;
		binding.watch_first_frame = 341;
		binding.source_segment = 19;
		bind_capsule_input_segment(binding, 20);
		sample_document f(710 + segment, false, binding);
		f.prepare();
		f.control("\"type\":\"begin_game\",\"gameNumber\":2,\"originBoundary\":13553,\"originCounter\":2147483725,"
				  "\"kind\":\"capsule_start\"," +
				  fixed_picks + "\"roundsPerGame\":3");
		f.packet(1, 2, 341, 13894, 2, false, 0x40, {}, segment, 17);
		check(f.input.poll_input(test_hash) == (segment == 20));
		if (segment == 20)
		{
			check(f.input.set_native_anchor(900));
			const auto first = f.input.reserve();
			check(first && first->boundary == 13894 && first->segment == 20 && first->scene == 17);
			check(f.input.watch_native_boundary(first->boundary) == 900);
			check(f.input.verify_state(900, 20, 17, 0x8000004d + 13894, 7, {11, 22, 33}));
		}
		else
			check(f.input.reason() == "capsule_coordinate_mismatch");
	}
}

PBD_TEST(PbdSpectatorChannel, TableSlotsTravelBesideTheWatchedButtons)
{
	auto binding = identity(true);
	binding.custom_fields = true;
	sample_document f(701, true, binding);
	f.prepare();
	f.begin();
	f.packet(1, 1, 0, 0, 2, false, 0x40, {3, 10});
	check(f.input.poll_input(test_hash));
	const auto frame = f.input.reserve();
	check(frame && frame->look_slots == std::array<u32, 2>{3, 10});
	check(frame->pads == std::array<std::uint16_t, 2>{0x40, 0x20});
}

PBD_TEST(PbdSpectatorChannel, OrdinaryBindingsStillRequireTheOriginalPadBytes)
{
	sample_document f(702);
	f.prepare();
	f.begin();
	f.packet(1, 1, 0, 0, 2, false, 0x40, {3, 0});
	check(!f.input.poll_input(test_hash));
	check(f.input.reason() == "noncanonical_pad");
}

PBD_TEST(PbdSpectatorChannel, BroadcastControlsFollowTheCurrentWatchGeneration)
{
	presentation shown;
	shown.broadcast = true;
	publish_presentation(901, shown);
	check(broadcast_active(901));
	check(!broadcast_active(0) && !broadcast_active(902));
	shown.active = false;
	publish_presentation(901, shown);
	check(!broadcast_active(901));
	shown.active = true;
	shown.broadcast = false;
	publish_presentation(902, shown);
	check(!broadcast_active(901) && !broadcast_active(902));
}

PBD_TEST(PbdSpectatorChannel, AdoptedWatchOwnsTheHudOnlyForItsNativeGeneration)
{
	check(!active(903) && !load_presentation(903).active);
	presentation shown;
	publish_presentation(903, shown);
	check(active(903) && load_presentation(903).hidden);
	shown.hidden = false;
	publish_presentation(903, shown);
	check(active(903) && !load_presentation(903).hidden);
	check(!active(904) && !load_presentation(904).active && !active(0));
	shown.active = false;
	publish_presentation(903, shown);
	check(!active(903) && !load_presentation(903).active);
}

PBD_TEST(PbdSpectatorChannel, StandbyPresentationCanEnterAndLeaveBroadcast)
{
	sample_document f(313, true);
	f.prepare();
	check(!broadcast_active(9));
	const std::string fields = R"(,"hidden":false,"catchUp":false,"leftName":"Left","rightName":"Right","score":{"left":0,"right":0},"delayFrames":180)";
	f.control(R"("type":"presentation","mode":"broadcast")" + fields);
	check(broadcast_active(9));
	check(!broadcast_active(10));
	f.control(R"("type":"presentation","mode":"watch")" + fields);
	check(!broadcast_active(9));
	f.control(R"("type":"presentation","mode":"broadcast")" + fields);
	check(broadcast_active(9));
}

PBD_TEST(PbdSpectatorChannel, InitialResourceLoadingStaysHidden)
{
	auto m = identity();
	m.direct_start = true;
	sample_document f(310, false, m);
	f.prepare();
	f.begin();
	check(load_presentation(9).hidden);
}

// A game's start may name the values the players' games wrote for the stock Ranked screens; the watcher writes the same.
// Display only: a malformed value shows none rather than ending the watch.
PBD_TEST(PbdSpectatorChannel, BeginGameCarriesTheRankScreens)
{
	sample_document f(311);
	f.prepare();
	check(!f.input.rank_screens());
	f.begin(1, 0, nullptr, true, fixed_picks + R"("rankScreens":{"stakeLeft":1,"stakeRight":2,"promoteLeft":11,"promoteRight":-1},)");
	pbd::rank_stakes::game_values written;
	written.stake = {1, 2};
	written.promote = {11, -1};
	check(f.input.rank_screens() == written);
	sample_document odd(312);
	odd.prepare();
	odd.begin(1, 0, nullptr, true, fixed_picks + R"("rankScreens":{"stakeLeft":7,"stakeRight":0,"promoteLeft":-1,"promoteRight":-1},)");
	check(odd.input.healthy() && !odd.input.rank_screens());
}

PBD_TEST(PbdSpectatorChannel, CapsuleStartKeepsOriginalCoordinatesAndChecksEveryExecutedInput)
{
	for (const u32 game : {2u, 19u})
		for (const u32 origin : {50u, 70000u, 0xffffff80u})
		{
			auto m = identity();
			m.start_capsule = "fixture";
			m.capsule_game = game;
			m.watch_source_game = game;
			m.watch_first_frame = 7;
			m.source_origin = origin + 56;
			m.watch_game_origin = origin;
			// The input segment is the source segment, as a manifest without inputSegment gives; the packets carry segment 1.
			m.source_segment = m.input_segment = 1;
			sample_document f(300 + game, false, m);
			f.prepare();
			check(f.input.set_native_anchor(5));
			check(f.input.set_native_anchor(5));
			check(f.input.recorded_boundary(5) == origin + 57);
			check(f.input.watch_native_boundary(origin + 57) == 5);
			f.control("\"type\":\"begin_game\",\"gameNumber\":" + std::to_string(game) + ",\"originBoundary\":" + std::to_string(origin) + ",\"originCounter\":2147483825,"
																																		   "\"kind\":\"capsule_start\"," +
					  fixed_picks + "\"roundsPerGame\":3");
			check(load_presentation(9).native_through == 0);
			f.packet(1, game, 7, origin + 57);
			check(f.input.poll_input(test_hash));
			for (u32 i = 0; i < 2; ++i)
			{
				const auto frame = f.input.reserve();
				check(frame && frame->boundary == origin + 57 + i);
				check(f.input.verify_state(5 + i, 1, 17, 0x8000004d + origin + 57 + i, 7, {11, 22, 33}));
				check(f.input.commit(0x01000000, 0x12efc, 5 + i, f.completed(), {0x40, 0x20}));
			}
			const auto report = json_parser(f.report(4)).parse();
			u32 boundary = 0;
			check(f.input.consumed() == 9 && report.value && number32(report.value->find("boundaryThrough"), origin + 59, origin + 59, boundary));
		}
}

PBD_TEST(PbdSpectatorChannel, CapsuleBoundaryMappingRefusesOverflow)
{
	auto m = identity();
	m.start_capsule = "fixture";
	m.source_origin = 106;
	sample_document f(303, false, m);
	f.prepare();
	check(f.input.set_native_anchor(70000));
	check(f.input.recorded_boundary(70000) == 107);
	check(f.input.watch_native_boundary(107) == 70000);
	check(f.input.recorded_boundary(69999) == ~0u);
	check(f.input.watch_native_boundary(106) == ~0u);
	check(f.input.watch_native_boundary(maximum_boundary) == ~0u);
	check(f.input.watch_native_boundary(~0u) == ~0u);
	m.source_origin = maximum_boundary - 1;
	sample_document near_end(304, false, m);
	near_end.prepare();
	check(near_end.input.set_native_anchor(5));
	check(near_end.input.recorded_boundary(5) == maximum_boundary);
	check(near_end.input.recorded_boundary(6) == ~0u);
	check(near_end.input.watch_native_boundary(maximum_boundary) == 5);
}

PBD_TEST(PbdSpectatorChannel, CapsuleStartCannotChangeItsAnchorOrSkipARequiredHash)
{
	auto m = identity();
	m.start_capsule = "fixture";
	m.capsule_game = 3;
	m.watch_first_frame = 7;
	m.source_origin = 106;
	m.watch_game_origin = 100;
	m.source_segment = m.input_segment = 1;
	{
		sample_document f(301, false, m);
		f.prepare();
		check(f.input.set_native_anchor(5));
		check(!f.input.set_native_anchor(6) && f.input.reason() == "capsule_native_anchor_changed");
	}
	const std::array<std::array<u64, 3>, 2> mismatches{{
		{{99, 22, 33}},
		{{11, 22, 99}},
	}};
	u32 fixture = 742;
	for (const bool exact : {false, true})
	{
		auto watched = m;
		watched.exact_hashes = exact;
		for (u32 i = 0; i < mismatches.size(); ++i)
		{
			sample_document f(fixture++, false, watched);
			f.prepare();
			check(f.input.set_native_anchor(5));
			f.control("\"type\":\"begin_game\",\"gameNumber\":3,\"originBoundary\":100,\"originCounter\":2147483825,"
					  "\"kind\":\"capsule_start\"," +
					  fixed_picks + "\"roundsPerGame\":3");
			f.packet(1, 3, 7, 107);
			check(f.input.poll_input(test_hash) && f.input.reserve());
			std::vector<u32> noted;
			const auto note = [&noted](u32 region)
			{
				noted.push_back(region);
			};
			const bool proceeds = f.input.verify_state(5, 1, 17, 0x8000004d + 107, 7, mismatches[i], note);
			if (exact)
			{
				check(!proceeds && f.input.reason() == "peer_sync_hash_mismatch" && noted.empty(),
					"exact mode refuses the first difference without a continuation notice");
				check(f.input.consumed() == 7 && load_presentation(9).native_through == 0);
				continue;
			}
			check(proceeds && noted == std::vector<u32>{2 * i} && f.input.consumed() == 7,
				"the first unpaired difference is reported before consuming its input");
			check(f.input.commit(0x01000000, 0x12efc, 5, f.completed(), {0x40, 0x20}));
			check(f.input.reserve() && f.input.verify_state(6, 1, 17, 0x8000004d + 108, 7, mismatches[i], note));
			check(f.input.commit(0x01000000, 0x12efc, 6, f.completed(), {0x40, 0x20}));
			check(f.input.healthy() && f.input.consumed() == 9 && noted == std::vector<u32>{2 * i},
				"the second difference neither stops the watch nor reports another notice");
		}
	}
}

PBD_TEST(PbdSpectatorChannel, LaterGameStartPlaysOnThroughLocalHashDifferences)
{
	// A watch that joins at a later game of its set starts from that game's start record, as a saved replay of it does.
	// Local hash-only differences after a capsule start play on, and only the first gets a diagnostic note.
	// A fighter or input-history difference and a frame that no longer lines up still end the watch, and so does any
	// difference in exact mode or in a watch that follows its set from the start.
	const auto later_game = [](bool exact)
	{
		auto m = identity();
		m.start_capsule = "fixture";
		m.capsule_game = 3;
		m.watch_first_frame = 7;
		m.source_origin = 106;
		m.watch_game_origin = 100;
		m.source_segment = m.input_segment = 1;
		m.exact_hashes = exact;
		return m;
	};
	const auto start_watch = [](sample_document& f)
	{
		f.prepare();
		check(f.input.set_native_anchor(5));
		f.control("\"type\":\"begin_game\",\"gameNumber\":3,\"originBoundary\":100,\"originCounter\":2147483825,"
				  "\"kind\":\"capsule_start\"," +
				  fixed_picks + "\"roundsPerGame\":3");
		f.packet(1, 3, 7, 107);
		check(f.input.poll_input(test_hash) && f.input.reserve());
	};
	{
		sample_document f(320, false, later_game(false));
		start_watch(f);
		std::vector<u32> noted;
		const auto note = [&noted](u32 region)
		{
			noted.push_back(region);
		};
		check(f.input.verify_state(5, 1, 17, 0x8000004d + 107, 7, {11, 99, 33}, note), "a background-only difference");
		check(f.input.commit(0x01000000, 0x12efc, 5, f.completed(), {0x40, 0x20}));
		check(f.input.reserve() && f.input.verify_state(6, 1, 17, 0x8000004d + 108, 7, {11, 98, 33}, note));
		check(f.input.commit(0x01000000, 0x12efc, 6, f.completed(), {0x40, 0x20}));
		check(noted == std::vector<u32>{pbd::replay_difference::background_region}, "told once");
		const auto report = json_parser(f.report(4)).parse();
		u32 checked = 0;
		check(f.input.healthy() && f.input.consumed() == 9 && report.value &&
				  number32(report.value->find("hashCheckedThrough"), 9, 9, checked),
			"both frames are checked and executed");
	}
	const std::array<std::array<u64, 3>, 4> aggregates{{
		{{99, 22, 33}},
		{{99, 99, 33}},
		{{11, 22, 99}},
		{{11, 99, 99}},
	}};
	for (u32 i = 0; i < aggregates.size(); ++i)
	{
		sample_document f(321 + i, false, later_game(false));
		start_watch(f);
		std::vector<u32> noted;
		const auto note = [&noted](u32 region)
		{
			noted.push_back(region);
		};
		check(f.input.verify_state(5, 1, 17, 0x8000004d + 107, 7, aggregates[i], note),
			"local differences in the digest are not an ambiguity about the accepted input");
		check(f.input.commit(0x01000000, 0x12efc, 5, f.completed(), {0x40, 0x20}));
		check(f.input.healthy() && f.input.consumed() == 8 && noted.size() == 1,
			"the accepted input still executes and the difference is logged once");
	}
	{
		sample_document f(326, false, later_game(false));
		start_watch(f);
		check(!f.input.verify_state(5, 1, 17, 0x8000004d + 108, 7, {11, 99, 33}) &&
				  f.input.reason() == "native_coordinate_mismatch" && f.input.consumed() == 7,
			"a frame that no longer lines up still cannot be consumed");
	}
	{
		sample_document f(330, false, later_game(true));
		start_watch(f);
		check(!f.input.verify_state(5, 1, 17, 0x8000004d + 107, 7, {11, 99, 33}) && f.input.reason() == "peer_sync_hash_mismatch",
			"a background-only difference in exact mode");
	}
	{
		sample_document f(331);
		f.prepare();
		f.begin();
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash) && f.input.reserve());
		check(!f.input.verify_state(0, 1, 17, 0x8000004d, 7, {11, 99, 33}) && f.input.reason() == "peer_sync_hash_mismatch",
			"a background-only difference in a watch from its set's start");
	}
#ifdef PBD_DIAGNOSTIC_BUILD
	{
		// PBD_REPLAY_EXACT=1, as a verification of the netcode sets it, holds a later game's start to every hash.
		const paired_environment environment;
		sample_document source(332);
		source.write("spectator-session.json", paired_fixture(0));
		const char* previous = std::getenv("PBD_REPLAY_EXACT");
		const std::optional<std::string> kept = previous ? std::optional<std::string>(previous) : std::nullopt;
		paired_environment::set("PBD_REPLAY_EXACT", "1");
		const auto exact = read_manifest(source.directory);
		paired_environment::set("PBD_REPLAY_EXACT", "true");
		const auto inputs = read_manifest(source.directory);
		paired_environment::set("PBD_REPLAY_EXACT", kept ? kept->c_str() : nullptr);
		check(exact.value && exact.value->exact_hashes, "PBD_REPLAY_EXACT=1");
		check(inputs.value && !inputs.value->exact_hashes, "any other PBD_REPLAY_EXACT");
	}
#endif
}

#ifdef _WIN32
namespace
{
	class pbd_packet_lock
	{
		int m_handle = -1;

	public:
		explicit pbd_packet_lock(const std::filesystem::path& path)
		{
			check(_wsopen_s(&m_handle, path.c_str(), _O_RDWR | _O_BINARY, _SH_DENYRW, 0) == 0);
		}
		~pbd_packet_lock()
		{
			if (m_handle != -1)
				_close(m_handle);
		}
		pbd_packet_lock(const pbd_packet_lock&) = delete;
		pbd_packet_lock& operator=(const pbd_packet_lock&) = delete;
	};
} // namespace

PBD_TEST(PbdSpectatorChannel, ARoundWitnessStillToComeHoldsTheLargestLookahead)
{
	// An in-game select's begin_game cannot name the rule; its round witness may name an L from the round's first tick. Until
	// it comes the watched game holds the largest L, so the frame running when it arrives already has the frames it reads.
	sample_document f(951);
	f.prepare();
	f.begin(1, 0, nullptr, true, fixed_picks + "\"roundWitnessRequired\":true,");
	check(!f.input.throw_break_setting().any());
	check(f.input.lookahead_frames() == pbd::throw_break::max_lookahead, "the largest L while the witness may name one");
	const native_round round{4, 1, {0x1234, 0xabcd}};
	f.control("\"type\":\"game_witness\",\"gameNumber\":1,\"nativeRound\":" + pbd::set_channel::detail::serialize(round.json()));
	check(f.input.lookahead_frames() == 0, "a witness that names no L leaves none held");
	sample_document g(952);
	g.prepare();
	g.begin(1, 0, nullptr, true, fixed_picks + R"("throwBreakLookahead":{"version":2,"left":2,"right":1},)");
	check(g.input.lookahead_frames() == 2, "a named L holds only that many");
	sample_document h(953);
	h.prepare();
	h.begin();
	check(h.input.lookahead_frames() == 0, "a fixed set without the rule holds none");
}

PBD_TEST(PbdSpectatorChannel, TheThrowBreakRuleHoldsFramesAheadAndKeepsEachPacketsReport)
{
	// A watched game that reads ahead (its begin_game's throwBreakLookahead) runs a tick only once the stream holds the frames
	// L past it, so the next packet is read before the current one is consumed; each packet still gets its own consumed
	// report when its last frame runs. The game's last frames run without frames after them.
	sample_document f(330);
	f.prepare();
	f.begin(1, 0, nullptr, true, fixed_picks + R"("throwBreakLookahead":{"version":2,"left":3,"right":2},)");
	check(f.input.throw_break_setting() == pbd::throw_break::lookahead_setting{{3, 2}});
	f.packet(1, 1, 0, 0, 2);
	check(f.input.poll_input(test_hash));
	check(!f.input.reserve(), "two frames are not enough to run the first with L 3");
	f.packet(2, 1, 2, 2, 2);
	check(f.input.poll_input(test_hash));
	check(!f.input.queued_pad(0, 0), "nothing is read before a frame is reserved");
	const auto first = f.input.reserve();
	check(first && first->boundary == 0, "the first frame, with three more held");
	check(f.input.queued_pad(3, 0) == std::uint16_t{0x40} && f.input.queued_pad(2, 1) == std::uint16_t{0x20} && !f.input.queued_pad(4, 0),
		"the pads of the frames held, and none past them");
	check(f.input.verify_state(0, 1, 17, 0x8000004d, 7, {11, 22, 33}) && f.input.commit(0x01000000, 0x12efc, 0, f.completed(), {0x40, 0x20}));
	check(f.input.queued_pad(0, 0) == std::uint16_t{0x40} && f.input.queued_pad(3, 1) == std::uint16_t{0x20},
		"the battle's throw read follows the two-port post and still needs that tick and its queued lookahead");
	check(!f.input.reserve(), "the second frame waits for the frame L past it");
	f.packet(3, 1, 4, 4, 3);
	check(f.input.poll_input(test_hash));
	f.play(1);
	check(!f.input.queued_pad(0, 0), "only the most recent posted tick is retained behind the queue");
	// The consumed report of packet `chunk`, as many as there are.
	const auto consumed = [&](u32 chunk, u32 through)
	{
		u32 found = 0;
		for (u32 serial = 1; std::filesystem::exists(f.directory / ("spectator-native-" + std::to_string(serial) + ".json")); ++serial)
		{
			const auto text = f.report(serial);
			found += text.find("\"consumed\"") != std::string::npos && text.find("\"chunkSerial\":" + std::to_string(chunk) + ",") != std::string::npos &&
			         text.find("\"through\":" + std::to_string(through) + ",") != std::string::npos;
		}
		return found;
	};
	check(consumed(1, 2) == 1 && !consumed(2, 4), "packet 1's report when its last frame runs, and not yet packet 2's");
	f.play(2);
	f.play(3);
	check(consumed(2, 4) == 1, "packet 2's report");
	f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":7");
	f.play(4);
	f.play(5);
	f.play(6);
	check(consumed(3, 7) == 1 && consumed(1, 2) == 1 && f.input.consumed() == 7, "the last frames run once the game's end is known");
	// Without the rule, a packet is read only once the one before is consumed, as before.
	sample_document plain(331);
	plain.prepare();
	plain.begin();
	plain.packet(1, 1, 0, 0, 2);
	plain.packet(2, 1, 2, 2, 2);
	check(plain.input.poll_input(test_hash) && plain.input.poll_input(test_hash));
	plain.play(0);
	plain.play(1);
	check(!plain.input.reserve(), "the second packet waits until the first is consumed");
	check(plain.input.poll_input(test_hash));
	plain.play(2);
}

PBD_TEST(PbdSpectatorChannel, EachGameNamesItsThrowBreakRule)
{
	// The rule a game runs with comes with that game, as the players' game_started names it: an automatic delay is applied
	// after the stream's first game_preparing, so the stream's policy cannot name it. Absent, the game runs without it.
	const auto rule = [](const std::string& record)
	{
		return fixed_picks + "\"throwBreakLookahead\":" + record + ",";
	};
	{
		sample_document f(332);
		f.prepare();
		f.begin();
		check(!f.input.throw_break_setting().any(), "a game from before the rule plays without it");
		sample_document g(337);
		g.prepare();
		g.begin(1, 0, nullptr, true, rule(R"({"version":2,"left":3,"right":2})"));
		check(g.input.throw_break_setting() == pbd::throw_break::lookahead_setting{{3, 2}}, "L per side");
		sample_document h(338);
		h.prepare();
		h.begin(1, 0, nullptr, true, rule(R"({"version":2,"left":2,"right":4,"techRolls":true})"));
		check(h.input.throw_break_setting() == pbd::throw_break::lookahead_setting{{2, 4}, true}, "the developer's tech-roll switch");
	}
	for (const char* bad : {R"({"version":2,"left":0,"right":0})", R"({"version":2,"left":7,"right":3})", R"({"version":2,"left":3})",
			 R"({"version":2,"left":3,"right":3,"techRolls":false})", R"({"version":2,"left":3,"right":3,"other":1})", R"({"left":3,"right":3})",
			 R"({"version":3,"left":3,"right":3})", "3"})
	{
		sample_document f(333);
		f.prepare();
		f.begin(1, 0, nullptr, false, rule(bad));
		check(f.input.reason() == "game_control_unverified", std::string("refused: ") + bad);
	}
	{
		// A game of the retired rule, which read the held fighter's whole word ahead, refuses with its own reason.
		sample_document f(339);
		f.prepare();
		f.begin(1, 0, nullptr, false, rule(R"({"version":1,"left":3,"right":3})"));
		check(f.input.reason() == pbd::throw_break::retired_refusal, "a begin_game of the retired rule");
	}
	{
		// A selection stream begins its game before the delay is applied; the witness from its game_started names the rule.
		sample_document f(334);
		f.prepare();
		f.begin(1, 0, nullptr, true, fixed_picks + "\"roundWitnessRequired\":true,");
		check(!f.input.throw_break_setting().any());
		const native_round round{4, 1, {0x1234, 0xabcd}};
		const auto witness = "\"type\":\"game_witness\",\"gameNumber\":1,\"nativeRound\":" + pbd::set_channel::detail::serialize(round.json());
		f.control(witness + R"(,"throwBreakLookahead":{"version":2,"left":3,"right":3})");
		check(f.input.throw_break_setting() == pbd::throw_break::lookahead_setting{{3, 3}}, "the witness fills it in");
		f.control(witness);
		check(f.input.throw_break_setting() == pbd::throw_break::lookahead_setting{{3, 3}}, "a witness that names none keeps it");
		f.control(witness + R"(,"throwBreakLookahead":{"version":2,"left":2,"right":2})", false);
		check(f.input.reason() == "native_round_control_invalid", "and none changes it");
		sample_document g(340);
		g.prepare();
		g.begin(1, 0, nullptr, true, fixed_picks + "\"roundWitnessRequired\":true,");
		g.control(witness + R"(,"throwBreakLookahead":{"version":1,"left":3,"right":3})", false);
		check(g.input.reason() == pbd::throw_break::retired_refusal, "a witness of the retired rule");
	}
	{
		// A capsule's game names the rule in its capsule and in its begin_game, which must agree.
		auto m = identity();
		m.start_capsule = "fixture";
		m.capsule_game = 3;
		m.watch_first_frame = 7;
		m.source_origin = 106;
		m.watch_game_origin = 100;
		m.capsule_throw_break = {{3, 3}};
		const auto capsule_start = [](const std::string& fields)
		{
			return "\"type\":\"begin_game\",\"gameNumber\":3,\"originBoundary\":100,\"originCounter\":2147483825,\"kind\":\"capsule_start\"," + fields +
			       "\"roundsPerGame\":3";
		};
		sample_document same(335, false, m);
		same.prepare();
		same.control(capsule_start(rule(R"({"version":2,"left":3,"right":3})")));
		check(same.input.throw_break_setting() == pbd::throw_break::lookahead_setting{{3, 3}});
		sample_document other(336, false, m);
		other.prepare();
		other.control(capsule_start(fixed_picks), false);
		check(other.input.reason() == "spectator_capsule_identity_mismatch", "a begin_game that names another rule than its capsule");
	}
}

PBD_TEST(PbdSpectatorChannel, ABriefInputLockKeepsTheReceiptUntilThePacketCanBeChecked)
{
	sample_document f(240);
	f.prepare();
	f.begin();
	f.packet(1, 1, 0, 0);
	const std::chrono::steady_clock::time_point start{};
	{
		pbd_packet_lock locked(f.directory / "spectator-input-1.bin");
		check(f.input.poll_input(test_hash, start));
		check(f.input.poll_input(test_hash, start + std::chrono::milliseconds(999)));
		check(f.input.healthy() && f.input.consumed() == 0 && !f.input.reserve());
	}
	check(f.input.poll_input(test_hash, start + std::chrono::seconds(1)));
	f.play(0);
	f.play(1);
	check(f.input.healthy() && f.input.consumed() == 2);
}

PBD_TEST(PbdSpectatorChannel, AnInputLockThatPersistsForASecondRefusesWithoutConsuming)
{
	sample_document f(241);
	f.prepare();
	f.begin();
	f.packet(1, 1, 0, 0);
	const std::chrono::steady_clock::time_point start{};
	pbd_packet_lock locked(f.directory / "spectator-input-1.bin");
	check(f.input.poll_input(test_hash, start));
	check(!f.input.poll_input(test_hash, start + std::chrono::seconds(1)));
	check(f.input.reason() == "input_read_failed" && f.input.consumed() == 0 && !f.input.reserve());
}
#endif

static void countdown_packets_and_sync_facts()
{
	{
		// Two 99 s countdowns and a 3,600-frame margin: bounded packets, not one giant start record.
		constexpr u32 intro = 15480;
		sample_document f(101);
		f.prepare();
		f.begin();
		u32 serial = 0;
		for (u32 first = 0; first <= intro;)
		{
			const u32 count = std::min<u32>(static_cast<u32>(packet_frames), intro + 1 - first);
			f.packet(++serial, 1, first, first, count);
			check(f.input.poll_input(test_hash));
			for (u32 i = 0; i < count; ++i)
			{
				if (first + i < intro)
					check(!f.input.visible());
				f.play(first + i, first + i == intro);
			}
			first += count;
			check(f.input.healthy() && f.input.consumed() == first);
		}
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":" + std::to_string(intro + 1));
		check(f.input.end(intro + 1, true));
	}
	{
		sample_document f(102);
		f.prepare();
		f.begin();
		f.packet(1, 1, 0, ~0u, 1);
		check(!f.input.poll_input(test_hash) && f.input.reason() == "sync_facts_invalid");
	}
	{
		sample_document f(100);
		const auto session = [&](const std::string& keyed, const std::string& ban = "", const std::string& direct = "")
		{
			const std::string policy = "\"sessionStartSkip\":true,\"exitGate\":true,\"phaseDelay\":false,\"battleClockVersion\":2,\"menuHashMask\":0" +
			                           (keyed.empty() ? "" : ",\"keyedDraws\":" + keyed) +
			                           (ban.empty() ? "" : ",\"banJinpachi\":" + ban) +
			                           (direct.empty() ? "" : ",\"directStart\":" + direct);
			f.write("spectator-session.json", "{\"schema\":\"pbd-spectator-session-1\",\"generation\":\"123\",\"bindingDigest\":\"" + hex(identity().binding) +
												  "\",\"build\":\"test-build\",\"compat\":\"test-compat\",\"titleId\":\"NPUB30009\",\"emulatorSha256\":\"" + identity().emulator +
												  "\",\"checkpointSha256\":\"" + identity().checkpoint + "\",\"recipeSha256\":\"" + identity().recipe +
												  "\",\"seed\":77,\"stageId\":17,\"leftCharacterRow\":12,\"rightCharacterRow\":32,\"roundsPerGame\":3,"
												  "\"syncEncoding\":\"pbd-sync-facts-v1\",\"syncDefinition\":\"pbd-peer-sync-v3\",\"appliedEncoding\":\"pbd-applied-pad-v1\",\"inputPolicy\":{" +
												  policy + "}}");
			return read_manifest(f.directory);
		};
		for (const auto& keyed : {std::string("false"), std::string("true")})
		{
			const auto parsed = session(keyed);
			check(parsed.value && parsed.value->policy_present);
			const bool actual = keyed == "true";
			check(parsed.value->keyed_draws == actual && keyed_policy_matches(*parsed.value, actual));
			check(!keyed_policy_matches(*parsed.value, !actual));
		}
		for (const auto& keyed : {std::string(), std::string("0"), std::string("\"false\"")})
			check(session(keyed).error == "spectator_input_policy_invalid");
		check(session("false", "true").value->ban_jinpachi);
		check(!session("false", "false").value->ban_jinpachi);
		for (const auto& ban : {std::string("null"), std::string("1"), std::string("\"true\"")})
			check(session("false", ban).error == "spectator_input_policy_invalid");
		check(session("false", "false", "true").value->direct_start);
		check(!session("false", "false", "false").value->direct_start);
		for (const auto& direct : {std::string("null"), std::string("1"), std::string("\"true\"")})
			check(session("false", "false", direct).error == "spectator_input_policy_invalid");
	}
}

static void source_coordinates_and_input_faults()
{
	{
		sample_document f(1);
		check(f.input.healthy() && !f.input.reserve());
		f.prepare();
		f.begin();
		check(!f.input.reserve());
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		check(f.input.consumed() == 0); // Receiving does not establish execution.
		f.play(0, true);
		f.play(1);
		check(f.input.consumed() == 2);
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
		check(f.input.awaiting_end() && f.input.end(2, true));
		check(!f.input.awaiting_end()); // The next owner poll waits for game 2 instead of proving game 1's end twice.
		f.begin(2, 2);
		f.packet(2, 2, 0, 2);
		check(f.input.poll_input(test_hash));
		f.play(2, true);
		f.play(3);
		check(f.input.consumed() == 2 && f.input.healthy()); // Same process/token, monotonically increasing packet serial.
	}
	{
		sample_document f(2);
		f.prepare();
		f.begin();
		f.packet(1, 1, 0, 0, 2, true);
		check(!f.input.poll_input(test_hash) && f.input.consumed() == 0 && !f.input.healthy());
	}
	{
		sample_document f(3);
		f.prepare();
		f.begin();
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		check(f.input.reserve());
		check(!f.input.verify_state(0, 1, 17, 0x8000004d, 7, {11, 99, 33}));
		check(f.input.reason() == "peer_sync_hash_mismatch" && f.input.consumed() == 0);
	}
	{
		sample_document f(4);
		f.prepare();
		f.begin();
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		check(f.input.reserve());
		check(f.input.verify_state(0, 1, 17, 0x8000004d, 7, {11, 22, 33}));
		auto row = f.completed();
		row.ports[1].posted = false;
		check(!f.input.commit(0x01000000, 0x12efc, 0, row, {0x40, 0x20}) && f.input.consumed() == 0);
	}
}

static void end_watermark_and_integrity()
{
	{
		sample_document f(5);
		f.prepare();
		f.begin();
		f.control("\"type\":\"presentation\",\"hidden\":false,\"catchUp\":false,\"mode\":\"watch\",\"leftName\":\"Left\",\"rightName\":\"Right\",\"score\":{\"left\":0,\"right\":0},\"delayFrames\":180");
		check(load_presentation(9).hidden); // Host presentation cannot expose a game before actual native intro readback.
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.play(0, true);
		check(!load_presentation(9).hidden);
		f.control("\"type\":\"chat\",\"visible\":true,\"additions\":[{\"messageId\":\"one\",\"authorName\":\"Player\",\"text\":\"GGs\"}]");
		check(pbd::corner_chat::load().count == 1);
		f.control("\"type\":\"chat\",\"visible\":false,\"additions\":[]");
		check(!pbd::corner_chat::load().count);
		f.control("\"type\":\"stop\"");
		check(f.input.stopped() && load_presentation(9).hidden);
	}
	{
		sample_document f(6);
		f.prepare();
		f.begin();
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		check(f.input.reserve());
		check(f.input.verify_state(0, 1, 17, 0x8000004d, 7, {11, 22, 33}));
		auto row = f.completed();
		row.ports[0].injected_r3 = 0x80;
		row.ports[0].raw = row.ports[0].effective = 0x80;
		check(!f.input.commit(0x01000000, 0x12efc, 0, row, {0x80, 0x20}));
		check(f.input.reason() == "source_applied_input_mismatch" && f.input.consumed() == 0);
	}
	{
		sample_document f(7);
		f.prepare();
		f.begin();
		f.control("\"type\":\"presentation\",\"hidden\":false,\"catchUp\":false,\"mode\":\"analyze\",\"leftName\":\"Left\",\"rightName\":\"Right\",\"score\":{\"left\":0,\"right\":0},\"delayFrames\":180");
		f.packet(1, 1, 0, 0, 2, false, 0x840);
		check(f.input.poll_input(test_hash));
		check(load_presentation(9).native_through == 0 && load_presentation(9).history_count[0] == 0);
		f.play(0, true);
		const auto first = load_presentation(9);
		check(first.analyze && !first.hidden && first.native_through == 1 && first.history[0][0].held == 0x840 && first.history[0][0].applied == 0x40);
		f.play(1);
		check(load_presentation(9).history[0][0].frames == 2 && load_presentation(9).native_through == 2);
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
		check(f.input.end(2, true));
		f.begin(2, 2);
		check(load_presentation(9).hidden && load_presentation(9).native_game == 2 && load_presentation(9).history_count[0] == 0);
	}
}

static void native_round_state_checks()
{
	{
		const native_round round{4, 1, {0x1234, 0xabcd}};
		const auto fields = fixed_picks + "\"roundWitnessRequired\":true,";
		sample_document f(401);
		f.prepare();
		f.begin(1, 0, nullptr, true, fields);
		f.control("\"type\":\"presentation\",\"hidden\":false,\"catchUp\":false,\"mode\":\"watch\",\"delayFrames\":120,\"score\":{\"left\":0,\"right\":0},\"leftName\":\"Left\",\"rightName\":\"Right\"");
		check(f.input.needs_round_state() && !f.input.visible());
		f.packet(1, 1, 0, 0, 1 + pbd::throw_break::max_lookahead);
		check(f.input.poll_input(test_hash));
		check(!f.input.visible());
		f.play(0);
		check(f.input.visible() && !load_presentation(9).hidden);
		const auto round_state = "\"type\":\"game_witness\",\"gameNumber\":1,\"nativeRound\":" + pbd::set_channel::detail::serialize(round.json());
		f.control(round_state);
		f.control(round_state);
		check(f.input.reserve());
		check(f.input.verify_state(1, 1, 17, 0x8000004e, 7, {11, 22, 33}));
		check(f.input.expose(0x01000000, 1, 17, 12, 32, 3, true, &round));
		check(f.input.commit(0x01000000, 0x12efc, 1, f.completed(), {0x40, 0x20}));
		for (u32 boundary = 2; boundary <= pbd::throw_break::max_lookahead; ++boundary)
			f.play(boundary);
		const u32 final_frame = 1 + pbd::throw_break::max_lookahead;
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":" + std::to_string(final_frame));
		check(f.input.end(final_frame, true));
		f.begin(2, final_frame, nullptr, true, fields);
		check(f.input.needs_round_state() && !f.input.visible());
	}
	{
		sample_document f(402);
		f.prepare();
		f.begin(1, 0, nullptr, true, fixed_picks + "\"roundWitnessRequired\":true,");
		f.packet(1, 1, 0, 0, 1 + pbd::throw_break::max_lookahead);
		check(f.input.poll_input(test_hash));
		check(f.input.reserve());
		const native_round round{4, 1, {0x1234, 0xabcd}};
		check(!f.input.expose(0x01000000, 0, 17, 12, 32, 3, true, &round));
		check(f.input.reason() == "native_round_start_missing" && load_presentation(9).hidden);
	}
	{
		sample_document f(403);
		f.prepare();
		f.begin(1, 0, nullptr, true, fixed_picks + "\"roundWitnessRequired\":true,");
		const native_round round{4, 1, {0x1234, 0xabcd}}, wrong{4, 1, {0x1234, 0xabce}};
		f.control("\"type\":\"game_witness\",\"gameNumber\":1,\"nativeRound\":" + pbd::set_channel::detail::serialize(round.json()));
		f.control("\"type\":\"game_witness\",\"gameNumber\":1,\"nativeRound\":" + pbd::set_channel::detail::serialize(wrong.json()), false);
		check(f.input.reason() == "native_round_start_mismatch");
	}
	{
		sample_document f(404);
		f.prepare();
		f.begin(1, 0, nullptr, false, fixed_picks + "\"roundWitnessRequired\":false,");
		check(f.input.reason() == "native_round_control_invalid");
	}
}

static void round_state_mismatch_refusals()
{
	{
		const native_round round{4, 1, {0x1234, 0xabcd}};
		sample_document f(8);
		f.prepare();
		f.begin(1, 0, &round);
		check(f.input.needs_round_state());
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		check(f.input.reserve());
		check(f.input.verify_state(0, 1, 17, 0x8000004d, 7, {11, 22, 33}));
		check(f.input.expose(0x01000000, 0, 17, 12, 32, 3, true, &round));
		check(f.input.commit(0x01000000, 0x12efc, 0, f.completed(), {0x40, 0x20}));
		f.play(1);
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
		check(f.input.end(2, true));
		f.begin(2, 2, nullptr, false);
		check(f.input.reason() == "native_round_contract_changed");
	}
	{
		const native_round round{4, 1, {0x1234, 0xabcd}}, wrong{4, 1, {0x1234, 0xabce}};
		sample_document f(9);
		f.prepare();
		f.begin(1, 0, &round);
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		check(f.input.reserve());
		check(!f.input.expose(0x01000000, 0, 17, 12, 32, 3, true, &wrong));
		check(f.input.reason() == "native_round_start_mismatch" && load_presentation(9).hidden && f.input.consumed() == 0);
	}
	{
		const native_round wrong{5, 1, {0x1234, 0xabcd}};
		sample_document f(10);
		f.prepare();
		f.begin(1, 0, &wrong, false);
		check(f.input.reason() == "native_round_control_invalid");
	}
}

static void in_game_pick_binding()
{
	{
		// Pick fields in the manifest and the controls: all numbers within the native bounds, or all null or left out.
		const auto all = parse_picks("{\"stageId\":5,\"leftCharacterRow\":40,\"rightCharacterRow\":84}");
		check(all && *all && **all == (picks{5, 40, 84}));
		const auto none = parse_picks("{\"stageId\":null,\"leftCharacterRow\":null,\"rightCharacterRow\":null}");
		check(none && !*none);
		const auto left_out = parse_picks("{\"roundsPerGame\":3}");
		check(left_out && !*left_out);
		check(!parse_picks("{\"stageId\":5,\"leftCharacterRow\":null,\"rightCharacterRow\":84}"));
		check(!parse_picks("{\"stageId\":38,\"leftCharacterRow\":1,\"rightCharacterRow\":2}"));
		check(!parse_picks("{\"stageId\":1,\"leftCharacterRow\":85,\"rightCharacterRow\":2}"));
	}
	{
		// An in-game set: each game binds the picks its own intro shows, reports them as ready, and the next game may change them.
		sample_document f(12, true);
		f.prepare();
		f.begin(1, 0, nullptr, true, "");
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.play(0, true, {5, 40, 41});
		f.play(1);
		const auto ready = json_parser(f.report(3)).parse();
		u32 pick = 0;
		check(ready.value && is(ready.value->find("type"), "ready") && number32(ready.value->find("stageId"), 5, 5, pick) &&
			  number32(ready.value->find("leftCharacterRow"), 40, 40, pick) && number32(ready.value->find("rightCharacterRow"), 41, 41, pick));
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
		check(f.input.end(2, true));
		f.begin(2, 2, nullptr, true, "\"stageId\":null,\"leftCharacterRow\":null,\"rightCharacterRow\":null,");
		f.packet(2, 2, 0, 2);
		check(f.input.poll_input(test_hash));
		f.play(2, true, {0x25, 84, 0});
		f.play(3);
		check(f.input.healthy() && f.input.consumed() == 2);
		// The lobby's agreed picks after the intro only confirm what the game applied.
		check(f.game_picks(2, 0x25, 84, 0) && f.input.healthy());
	}
	{
		// The lobby's picks may come before the intro (in begin_game or a game_picks marker); the readback must then match them.
		sample_document f(13, true);
		f.prepare();
		f.begin(1, 0, nullptr, true, "");
		check(f.game_picks(1, 5, 40, 41));
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.play(0, true, {5, 40, 41});
		check(f.input.healthy());
	}
}

static void pick_report_mismatch_refusals()
{
	{
		sample_document f(14, true);
		f.prepare();
		f.begin(1, 0, nullptr, true, "\"stageId\":5,\"leftCharacterRow\":40,\"rightCharacterRow\":41,");
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.refused_intro(0, {5, 41, 40}, "game_picks_mismatch");
	}
	{
		// After the intro a disagreeing report refuses, and so does a report for another game or with only some picks.
		sample_document f(15, true);
		f.prepare();
		f.begin(1, 0, nullptr, true, "");
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.play(0, true, {5, 40, 41});
		f.game_picks(1, 6, 40, 41, false);
		check(f.input.reason() == "game_picks_mismatch");
	}
	{
		sample_document f(16, true);
		f.prepare();
		f.begin(1, 0, nullptr, true, "");
		f.game_picks(2, 5, 40, 41, false);
		check(f.input.reason() == "game_picks_invalid");
	}
	{
		sample_document f(17, true);
		f.prepare();
		f.begin(1, 0, nullptr, false, "\"stageId\":5,\"leftCharacterRow\":null,\"rightCharacterRow\":41,");
		check(f.input.reason() == "game_control_unverified");
	}
	{
		// An intro outside the native bounds is not a game's picks.
		sample_document f(18, true);
		f.prepare();
		f.begin(1, 0, nullptr, true, "");
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.refused_intro(0, {0x26, 1, 2}, "applied_intro_unverified");
	}
	{
		// A fixed set keeps its one binding: a game without its picks, a marker or an intro with other picks are refused.
		sample_document f(19);
		f.prepare();
		f.begin(1, 0, nullptr, false, "");
		check(f.input.reason() == "game_control_unverified");
	}
	{
		sample_document f(20);
		f.prepare();
		f.begin();
		f.game_picks(1, 5, 12, 32, false);
		check(f.input.reason() == "game_picks_mismatch");
	}
}

static void draw_end_and_replay_markers()
{
	{
		sample_document f(21);
		f.prepare();
		f.begin();
		check(f.game_picks(1, 17, 12, 32));
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.refused_intro(0, {17, 12, 33}, "applied_intro_unverified");
	}
	{
		// A drawn game ends with "outcome":"draw" and the draw's notice on the cover. The lobby replays it under its own number;
		// that begin_game ends the watch as a stop with its reason, not a fault.
		sample_document f(22, true);
		f.prepare();
		f.begin(1, 0, nullptr, true, "");
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.play(0, true, {5, 40, 41});
		f.play(1);
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
		check(f.input.awaiting_end() && f.input.end(2, true, true));
		const auto ended = json_parser(f.report(5)).parse();
		check(ended.value && is(ended.value->find("type"), "ended") && is(ended.value->find("outcome"), "draw"));
		check(f.input.draw_closed() && f.input.healthy() && load_presentation(9).hidden && load_presentation(9).notice == draw_notice);
		f.begin(1, 2, nullptr, false, "");
		check(f.input.stopped() && !f.input.healthy() && f.input.reason() == "draw_replay" && load_presentation(9).notice == draw_notice);
		const auto stopped = json_parser(f.report(6)).parse();
		check(stopped.value && is(stopped.value->find("type"), "stopped") && is(stopped.value->find("reason"), "draw_replay"));
	}
	{
		// A decided game names no outcome, and a draw still needs the native end proof.
		sample_document f(23, true);
		f.prepare();
		f.begin(1, 0, nullptr, true, "");
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.play(0, true, {5, 40, 41});
		f.play(1);
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
		check(!f.input.end(2, false, true));
		check(f.input.reason() == "natural_end_unverified" && !f.input.draw_closed());
	}
	{
		// The drawn game's replay goes through the select again: its picks marker carries the same game number with other
		// fighters. It ends the watch as the replay's begin_game does, and is never checked against the drawn game.
		sample_document f(24, true);
		f.prepare();
		f.begin(1, 0, nullptr, true, "");
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.play(0, true, {5, 40, 41});
		f.play(1);
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
		check(f.input.end(2, true, true));
		f.game_picks(1, 6, 50, 51, false);
		check(f.input.stopped() && f.input.reason() == "draw_replay");
		const auto stopped = json_parser(f.report(6)).parse();
		check(stopped.value && is(stopped.value->find("type"), "stopped") && is(stopped.value->find("reason"), "draw_replay"));
	}
}

static void draw_replay_end_watermark()
{
	{
		// So does the replay's end watermark, which no longer belongs to a game this watch is playing.
		sample_document f(25, true);
		f.prepare();
		f.begin(1, 0, nullptr, true, "");
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		f.play(0, true, {5, 40, 41});
		f.play(1);
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
		check(f.input.end(2, true, true));
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":7", false);
		check(f.input.stopped() && f.input.reason() == "draw_replay");
	}
}

#include "spectator_presentation_checks.h"

static void rematch_option_readback()
{
	for (unsigned changed = 0; changed < 6; ++changed)
	{
		sample_document f(200 + changed, true);
		f.prepare();
		f.control("\"type\":\"begin_game\",\"gameNumber\":1,\"originBoundary\":0,\"originCounter\":2147483725,"
				  "\"kind\":\"clean_character_select\",\"roundsPerGame\":3,\"roundWitnessRequired\":true");
		const native_round round{4, 0, {1, 2}};
		f.control("\"type\":\"game_witness\",\"gameNumber\":1,\"nativeRound\":" +
				  pbd::set_channel::detail::serialize(round.json()));
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		check(f.input.reserve() && f.input.verify_state(0, 1, 17, 0x8000004d, 7, {11, 22, 33}));
		check(f.input.expose(0x01000000, 0, 17, 12, 32, 3, true, &round));
		check(f.input.commit(0x01000000, 0x12efc, 0, f.completed(), {0x40, 0x20}));
		f.play(1);
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
		check(f.input.end(2, true));
		pbd::rematch::options actual;
		pbd::rematch::load load{1, 2, 2, 1, {{12, 32}, 23}, actual, true};
		switch (changed)
		{
		case 1: load.end_frame++; break;
		case 2: load.selected.rows[1]++; break;
		case 3: load.epoch++; break;
		case 4: actual.time_index++; break;
		}
		const auto text = pbd::set_channel::detail::serialize(pbd::rematch::load_json<value>(load));
		f.control("\"type\":\"begin_game\",\"gameNumber\":2,\"originBoundary\":2,\"originCounter\":2147483727,"
				  "\"kind\":\"natural_vs\",\"roundsPerGame\":3,\"roundWitnessRequired\":true,\"load\":" +
					  text,
			changed == 0, changed == 5 ? nullptr : &actual);
		if (changed)
		{
			check(f.input.reason() == (changed == 5 ? "rematch_options_unverified" : "rematch_load_changed"));
			continue;
		}
		const auto queued = f.input.take_rematch();
		check(queued && queued->first == load);
		check(queued->second.end_frame == 2 && queued->second.selected.stage == 17 && !f.input.take_rematch());
		// Its round witness has not come: the game holds the largest L before its first frame runs.
		f.packet(2, 2, 0, 2, 1 + pbd::throw_break::max_lookahead);
		check(f.input.poll_input(test_hash));
		f.play(2);
		check(!f.input.visible());
	}
}

static void rematch_load_and_game_number()
{
	{
		sample_document f(210, true);
		f.prepare();
		const native_round round{4, 0, {1, 2}};
		pbd::rematch::options actual;
		const auto begin = [&](u32 game, u32 origin, const pbd::rematch::load* load)
		{
			f.control("\"type\":\"begin_game\",\"gameNumber\":" + std::to_string(game) +
						  ",\"originBoundary\":" + std::to_string(origin) + ",\"originCounter\":2147483725,\"kind\":\"" +
						  (game == 1 ? "clean_character_select" : "natural_vs") +
						  "\",\"roundsPerGame\":3,\"roundWitnessRequired\":true" +
						  (load ? ",\"load\":" + pbd::set_channel::detail::serialize(pbd::rematch::load_json<value>(*load)) : ""),
				true, &actual);
		};
		begin(1, 0, nullptr);
		for (u32 game = 1; game <= 2; ++game)
		{
			const u32 origin = (game - 1) * 2;
			f.control("\"type\":\"game_witness\",\"gameNumber\":" + std::to_string(game) +
					  ",\"nativeRound\":" + pbd::set_channel::detail::serialize(round.json()));
			f.packet(game, game, 0, origin);
			check(f.input.poll_input(test_hash));
			check(f.input.reserve() && f.input.verify_state(origin, 1, 17, 0x8000004d + origin, 7, {11, 22, 33}));
			check(f.input.expose(0x01000000, origin, 17, 12, 32, 3, true, &round));
			check(f.input.commit(0x01000000, 0x12efc, origin, f.completed(), {0x40, 0x20}));
			f.play(origin + 1);
			f.control("\"type\":\"end_game\",\"gameNumber\":" + std::to_string(game) + ",\"finalFrame\":2");
			check(f.input.end(origin + 2, true));
			const pbd::rematch::load load{game, game + 1, 2, game, {{12, 32}, game == 1 ? 17u : 23u}, actual, game == 2};
			begin(game + 1, origin + 2, &load);
			const auto queued = f.input.take_rematch();
			check(queued && queued->first == load && queued->second.game == game && queued->second.end_frame == 2);
			check(queued->second.selected.stage == 17 && !f.input.take_rematch());
		}
		check(f.input.game() == 3 && f.input.healthy());
	}
}

static void round_state_required_per_game()
{
	// Watching from the intro (no selection stream): the round call comes with each begin_game, and a Rematch load is queued
	// the same way. A watch that checks no round call refuses the load.
	for (const bool sampled : {true, false})
	{
		sample_document f(220 + (sampled ? 1 : 0), true);
		f.prepare();
		const native_round round{4, 0, {1, 2}};
		const std::string round_field = sampled ? ",\"nativeRound\":" + pbd::set_channel::detail::serialize(round.json()) : "";
		f.control("\"type\":\"begin_game\",\"gameNumber\":1,\"originBoundary\":0,\"originCounter\":2147483725,"
				  "\"kind\":\"clean_character_select\",\"roundsPerGame\":3" +
				  round_field);
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		check(f.input.reserve() && f.input.verify_state(0, 1, 17, 0x8000004d, 7, {11, 22, 33}));
		check(f.input.expose(0x01000000, 0, 17, 12, 32, 3, true, sampled ? &round : nullptr));
		check(f.input.commit(0x01000000, 0x12efc, 0, f.completed(), {0x40, 0x20}));
		f.play(1);
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
		check(f.input.end(2, true));
		pbd::rematch::options actual;
		const pbd::rematch::load load{1, 2, 2, 1, {{12, 32}, 17}, actual, false};
		f.control("\"type\":\"begin_game\",\"gameNumber\":2,\"originBoundary\":2,\"originCounter\":2147483727,"
				  "\"kind\":\"natural_vs\",\"roundsPerGame\":3" +
					  round_field + ",\"load\":" +
					  pbd::set_channel::detail::serialize(pbd::rematch::load_json<value>(load)),
			sampled, &actual);
		if (!sampled)
		{
			check(f.input.reason() == "rematch_tail_unverified");
			continue;
		}
		const auto queued = f.input.take_rematch();
		check(queued && queued->first == load);
		check(queued->second.game == 1 && queued->second.end_frame == 2 && queued->second.selected.stage == 17);
		check(f.input.needs_round_state() && !f.input.take_rematch());
	}
}

static void repick_readback_matches_source()
{
	// Change character: the Right side picks again. Its select plays from the recorded input and shows like any in-game select,
	// and the intro may name any row for the chooser but must keep the other row and the stage.
	for (unsigned variant = 0; variant < 4; ++variant)
	{
		sample_document f(230 + variant, true);
		f.prepare();
		f.control("\"type\":\"presentation\",\"hidden\":false,\"catchUp\":false,\"mode\":\"watch\",\"leftName\":\"Left\",\"rightName\":\"Right\","
				  "\"score\":{\"left\":0,\"right\":0},\"delayFrames\":180");
		f.control("\"type\":\"begin_game\",\"gameNumber\":1,\"originBoundary\":0,\"originCounter\":2147483725,"
				  "\"kind\":\"clean_character_select\",\"roundsPerGame\":3,\"roundWitnessRequired\":true");
		const native_round round{4, 0, {1, 2}};
		const auto round_state = [&](u32 game)
		{
			f.control("\"type\":\"game_witness\",\"gameNumber\":" + std::to_string(game) + ",\"nativeRound\":" + pbd::set_channel::detail::serialize(round.json()));
		};
		round_state(1);
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash));
		check(f.input.reserve() && f.input.verify_state(0, 1, 17, 0x8000004d, 7, {11, 22, 33}));
		check(f.input.expose(0x01000000, 0, 17, 12, 32, 3, true, &round));
		check(f.input.commit(0x01000000, 0x12efc, 0, f.completed(), {0x40, 0x20}));
		f.play(1);
		f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
		check(f.input.end(2, true));
		pbd::rematch::options actual;
		pbd::rematch::load load{1, 2, 2, 1, {{12, 32}, 17}, actual, false};
		load.repick = 1;
		f.control("\"type\":\"begin_game\",\"gameNumber\":2,\"originBoundary\":2,\"originCounter\":2147483727,"
				  "\"kind\":\"natural_vs\",\"roundsPerGame\":3,\"roundWitnessRequired\":true,\"load\":" +
					  pbd::set_channel::detail::serialize(pbd::rematch::load_json<value>(load)),
			true, &actual);
		const auto queued = f.input.take_rematch();
		check(queued && queued->first == load && queued->first.repick == 1u);
		round_state(2);
		f.packet(2, 2, 0, 2);
		check(f.input.poll_input(test_hash));
		f.play(2);
		check(f.input.visible());
		// The lobby's report of the game is held to the same rule as the intro.
		if (variant == 3)
		{
			f.game_picks(2, 17, 13, 61, false);
			check(f.input.reason() == "game_picks_mismatch");
			continue;
		}
		if (variant == 0)
			check(f.game_picks(2, 17, 12, 61));
		const picks shown = variant == 1 ? picks{17, 13, 61} : variant == 2 ? picks{23, 12, 61} :
		                                                                      picks{17, 12, 61};
		check(f.input.reserve() && f.input.verify_state(3, 1, 17, 0x8000004d + 3, 7, {11, 22, 33}));
		const bool exposed = f.input.expose(0x01000000, 3, shown.stage, shown.left, shown.right, 3, true, &round);
		check(exposed == (variant == 0));
		if (variant)
			check(f.input.reason() == "rematch_picks_changed");
	}
}

PBD_TEST(PbdSpectatorChannel, Checks)
{
	countdown_packets_and_sync_facts();
	source_coordinates_and_input_faults();
	end_watermark_and_integrity();
	native_round_state_checks();
	round_state_mismatch_refusals();
	in_game_pick_binding();
	pick_report_mismatch_refusals();
	draw_end_and_replay_markers();
	draw_replay_end_watermark();
	watch_screen_and_game_visibility();
	input_deadline_and_wait_controls();
	publication_and_receipt_collisions();
	rematch_option_readback();
	rematch_load_and_game_number();
	round_state_required_per_game();
	repick_readback_matches_source();
}

PBD_TEST(PbdSpectatorChannel, OpenChatStaysVisibleBetweenRounds)
{
	namespace ui = pbd::spectator_ui;
	sample_document f(958, true);
	f.prepare();
	f.begin(1, 0, nullptr, true, "");
	f.control("\"type\":\"presentation\",\"hidden\":false,\"catchUp\":false,\"mode\":\"watch\",\"leftName\":\"Koi\",\"rightName\":\"Rook\",\"score\":{\"left\":0,\"right\":0},\"delayFrames\":180");
	f.packet(1, 1, 0, 0);
	check(f.input.poll_input(test_hash));
	f.play(0, true, {5, 40, 41});
	f.control("\"type\":\"watch_ui\",\"revision\":1,\"bar\":true,\"firstTo\":2,\"unread\":0");
	f.input.observe_phase(17, 4);
	check(!ui::load(9).shown);
	f.input.observe_phase(17, 5);
	check(ui::load(9).shown);
	f.control("\"type\":\"watch_ui\",\"revision\":2,\"bar\":true,\"firstTo\":2,\"unread\":0,"
			  "\"chat\":{\"tabs\":[\"Lobby\"],\"tab\":0,\"lines\":[{\"author\":\"Koi\",\"text\":\"gg\"}]}");
	const auto open = ui::load(9);
	check(open.shown && open.chat && open.chat->lines.size() == 1);
	for (const u32 phase : {6u, 7u, 8u, 9u, 10u, 11u, 12u, 37u})
	{
		f.input.observe_phase(17, phase);
		const auto round_end = ui::load(9);
		check(round_end.shown && round_end.chat == open.chat, "open chat during round end phase " + std::to_string(phase));
	}
	f.input.observe_phase(16, 0);
	check(ui::load(9).shown && ui::load(9).chat == open.chat);
	f.input.observe_phase(16, 5);
	check(ui::load(9).shown && ui::load(9).chat == open.chat);
	f.input.observe_phase(3, 0);
	check(!ui::load(9).shown);
	f.play(1);
	f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
	check(f.input.end(2, true) && !ui::load(9).shown);
	f.begin(2, 2, nullptr, true, "");
	f.packet(2, 2, 0, 2);
	check(f.input.poll_input(test_hash));
	f.play(2, true, {5, 40, 41});
	f.input.observe_phase(17, 4);
	check(!ui::load(9).shown);
	f.input.observe_phase(17, 5);
	check(ui::load(9).shown);
}

PBD_TEST(PbdSpectatorChannel, ClicksOnTheWatcherScreenPressTheirButtons)
{
	// A click on a drawn control is the press its button makes: one press per click with a release read between, a tab reached
	// with L1/R1 presses, and nothing while the in-game menu holds the controller or once the screen has no controls.
	namespace ui = pbd::spectator_ui;
	namespace mouse = pbd::spectator::mouse;
	check(ui::pad::of("{circle}") == ui::pad::circle && ui::pad::of("{start}") == ui::pad::start);
	check(ui::pad::of("{l1}/{r1}") == ui::pad::r1 && ui::pad::of("Chat") == 0 && ui::pad::of("{up}") == 0);
	sample_document f(954, true);
	f.prepare();
	f.begin(1, 0, nullptr, true, "");
	f.control("\"type\":\"presentation\",\"hidden\":false,\"catchUp\":false,\"mode\":\"watch\",\"leftName\":\"Koi\",\"rightName\":\"Rook\",\"score\":{\"left\":0,\"right\":0},\"delayFrames\":180");
	f.control("\"type\":\"watch_ui\",\"revision\":1,\"bar\":true,\"firstTo\":2,\"unread\":0");
	f.input.observe_phase(17, 5);
	f.packet(1, 1, 0, 0);
	check(f.input.poll_input(test_hash));
	f.play(0, true, {5, 40, 41});
	check(ui::load(9).shown);
	f.input.read_pad(0);
	const auto pressed = [&](u64 serial, std::string_view button)
	{
		std::ifstream in(f.directory / ("spectator-pad-" + std::to_string(serial) + ".json"), std::ios::binary);
		check(in);
		auto parsed = json_parser(std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>())).parse();
		check(parsed.value);
		return is(parsed.value->find("button"), button);
	};
	mouse::layout bar;
	bar.add({56.f, 677.f, 120.f, 32.f, mouse::kind::button, ui::pad::square});
	mouse::publish(bar);
	// The viewport is 1920x1080 at (0, 0): canvas (100, 693) is window (150, 1039.5).
	check(!mouse::pointer(150.f, 900.f, 1920.f, 1080.f, true) && mouse::active());
	check(mouse::pointer(150.f, 1039.f, 1920.f, 1080.f, true) && mouse::pointer(150.f, 1039.f, 1920.f, 1080.f, true));
	for (int read = 0; read < 4; ++read)
		f.input.read_pad(0);
	check(f.input.pad_events() == 2 && pressed(1, "square") && pressed(2, "square"));
	// The chat open on its first tab: a click on the third tab is two R1 presses; a click beside the controls is nothing.
	f.control("\"type\":\"watch_ui\",\"revision\":2,\"bar\":true,\"firstTo\":2,\"unread\":0,"
			  "\"chat\":{\"tabs\":[\"All\",\"Lobby\",\"Direct\"],\"tab\":0}");
	mouse::layout chat;
	chat.add({100.f, 198.f, 60.f, 34.f, mouse::kind::tab, 2});
	mouse::publish(chat);
	check(mouse::pointer(195.f, 320.f, 1920.f, 1080.f, true) && !mouse::pointer(360.f, 816.f, 1920.f, 1080.f, true));
	for (int read = 0; read < 6; ++read)
		f.input.read_pad(0);
	check(f.input.pad_events() == 4 && pressed(3, "r1") && pressed(4, "r1"));
	// While the in-game menu holds the controller a click presses nothing, then or after.
	check(mouse::pointer(195.f, 320.f, 1920.f, 1080.f, true));
	f.input.read_pad(0, true);
	f.input.read_pad(0);
	f.input.read_pad(0);
	check(f.input.pad_events() == 4);
	// A screen without controls drops the clicks not yet read.
	check(mouse::pointer(195.f, 320.f, 1920.f, 1080.f, true));
	mouse::publish({});
	check(!mouse::active() && !mouse::pointer(195.f, 320.f, 1920.f, 1080.f, true));
	f.input.read_pad(0);
	f.input.read_pad(0);
	check(f.input.pad_events() == 4);
}

PBD_TEST(PbdSpectatorChannel, TheScoreStripShowsThroughBroadcastsAndBetweenFights)
{
	// The tournament score strip over the life bars shows while the launcher asks for it for a set with a length, the cover is
	// down and the watch is healthy, including in broadcasts and outside battle scenes.
	namespace ui = pbd::spectator_ui;
	sample_document f(955, true);
	f.prepare();
	f.begin(1, 0, nullptr, true, "");
	const auto present = [&](bool hidden, std::string_view mode)
	{
		const std::string fields = ",\"catchUp\":false,\"mode\":\"" + std::string(mode) + "\",\"leftName\":\"Koi\",\"rightName\":\"Rook\",\"score\":{\"left\":2,\"right\":1},\"delayFrames\":180";
		f.control("\"type\":\"presentation\",\"hidden\":" + std::string(hidden ? "true" : "false") + fields);
	};
	const auto send_ui = [&](u64 revision, u32 first_to, bool strip, bool valid = true)
	{
		const std::string counts = ",\"bar\":true,\"firstTo\":" + std::to_string(first_to) + ",\"unread\":0,\"scoreStrip\":" + (strip ? "true" : "false");
		f.control("\"type\":\"watch_ui\",\"revision\":" + std::to_string(revision) + counts, valid);
	};
	present(false, "broadcast");
	send_ui(1, 3, true);
	// The cover stays up until the first intro is read back.
	check(ui::load(9).present && !ui::load(9).strip);
	f.packet(1, 1, 0, 0);
	check(f.input.poll_input(test_hash));
	f.play(0, true, {5, 40, 41});
	const auto aired = ui::load(9);
	check(aired.strip && !aired.shown && aired.first_to == 3 && aired.left_score == 2 && aired.right_score == 1 && aired.left_name == "Koi" &&
		  aired.right_name == "Rook");
	// A fight on screen and a K.O. change nothing.
	f.input.observe_phase(17, 5);
	check(ui::load(9).strip && !ui::load(9).shown);
	f.input.observe_phase(17, 6);
	check(ui::load(9).strip && !ui::load(9).shown);
	f.input.observe_phase(3, 0);
	// The cover hides it; uncovered outside a battle, it shows again without the watcher's screen.
	present(true, "watch");
	check(!ui::load(9).strip);
	present(false, "watch");
	check(ui::load(9).strip && !ui::load(9).shown);
	// The launcher turns it off, or sends no set length; then on again.
	send_ui(2, 3, false);
	check(!ui::load(9).strip);
	send_ui(3, 0, true);
	check(!ui::load(9).strip);
	send_ui(4, 3, true);
	check(ui::load(9).strip);
	// A failed watch draws none.
	send_ui(4, 3, true, false);
	check(!f.input.healthy() && !ui::load(9).strip);
}

PBD_TEST(PbdSpectatorChannel, TheWatchersTurnShowsWheneverTheWatchIsHealthy)
{
	// A healthy watch shows the player's turn over the cover, in a fight and in a broadcast. The preview and profiles give way
	// to it. Cross names the turn wherever it appears. Start can still report outside the watcher's screen.
	namespace ui = pbd::spectator_ui;
	sample_document f(956, true);
	f.prepare();
	f.begin(1, 0, nullptr, true, "");
	const auto present = [&](bool hidden, std::string_view mode)
	{
		const std::string fields = ",\"catchUp\":false,\"mode\":\"" + std::string(mode) + "\",\"leftName\":\"Koi\",\"rightName\":\"Rook\",\"score\":{\"left\":1,\"right\":1},\"delayFrames\":180";
		f.control("\"type\":\"presentation\",\"hidden\":" + std::string(hidden ? "true" : "false") + fields);
	};
	const std::string preview = ",\"preview\":{\"id\":\"m1\",\"author\":\"Velvet\",\"text\":\"close one\"}";
	const std::string turn = ",\"turn\":{\"id\":\"turn:9:pair-1\",\"text\":\"9 s \xC2\xB7 Join Battle. The set is over.\"}";
	const std::string profiles = ",\"profiles\":{\"left\":{\"name\":\"Koi\"},\"right\":{\"name\":\"Rook\"}}";
	const auto send_ui = [&](u64 revision, const std::string& fields, bool valid = true)
	{
		f.control("\"type\":\"watch_ui\",\"revision\":" + std::to_string(revision) + ",\"bar\":true,\"firstTo\":2,\"unread\":0" + fields, valid);
	};
	// One press: a release read, then the buttons down.
	const auto press = [&](std::uint16_t buttons)
	{
		f.input.read_pad(0);
		f.input.read_pad(buttons);
	};
	const auto pad_file = [&](u64 serial)
	{
		std::ifstream in(f.directory / ("spectator-pad-" + std::to_string(serial) + ".json"), std::ios::binary);
		check(in);
		auto parsed = json_parser(std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>())).parse();
		check(parsed.value);
		return std::move(*parsed.value);
	};
	present(false, "watch");
	send_ui(1, turn + preview + profiles);
	// The cover stays up until the first intro is read back. Cross still names the turn.
	check(load_presentation(9).hidden && ui::load(9).present && ui::load(9).turn && !ui::load(9).shown && !ui::load(9).new_line);
	press(ui::pad::cross);
	const auto covered = pad_file(1);
	check(f.input.pad_events() == 1 && is(covered.find("button"), "cross") && is(covered.find("turn"), "turn:9:pair-1"));
	// Exposed, before any fight: the turn shows without the watcher's screen, and the preview waits.
	f.packet(1, 1, 0, 0);
	check(f.input.poll_input(test_hash));
	f.play(0, true, {5, 40, 41});
	const auto intro = ui::load(9);
	check(intro.turn && intro.turn->id == "turn:9:pair-1" && intro.turn->text == "9 s \xC2\xB7 Join Battle. The set is over." && !intro.shown &&
		  !intro.new_line);
	// Outside the screen Start reports and names the turn. The panel shortcuts stay silent.
	press(ui::pad::start | ui::pad::square | ui::pad::r2 | ui::pad::triangle | ui::pad::l1 | ui::pad::r1);
	const auto outside = pad_file(2);
	bool flag = true;
	check(f.input.pad_events() == 2 && is(outside.find("button"), "start") && is(outside.find("turn"), "turn:9:pair-1") &&
		  pbd::json::detail::boolean(outside.find("shown"), flag) && !flag);
	// In a fight the watcher's screen shows with the turn, still without the preview, and without the profiles, whose frames
	// would cover the turn's band; its presses name the turn. Both stay at a K.O.
	f.input.observe_phase(17, 5);
	check(ui::load(9).shown && ui::load(9).turn && !ui::load(9).new_line && !ui::load(9).profiles);
	// The launcher's profiles are open, yet the bar offers no Profiles, which the turn keeps off the screen.
	const auto fight_bar = ui::bar_items(ui::load(9));
	check(fight_bar.size() == 3 && fight_bar[0].keys == "{circle}" && fight_bar[1].keys == "{square}" && fight_bar[2].keys == "{dpad:u}");
	// Square opens chat and owns the sample, even with a simultaneous Cross.
	press(ui::pad::square | ui::pad::cross);
	const auto fight = pad_file(3);
	check(f.input.pad_events() == 3 && is(fight.find("button"), "square") && is(fight.find("turn"), "turn:9:pair-1"));
	f.input.observe_phase(17, 6);
	check(ui::load(9).turn && ui::load(9).shown);
	// A broadcast keeps the turn, and Square is hidden so Cross names it.
	present(false, "broadcast");
	check(ui::load(9).turn && !ui::load(9).shown);
	press(ui::pad::cross | ui::pad::square);
	const auto aired = pad_file(4);
	check(f.input.pad_events() == 4 && is(aired.find("button"), "cross") && is(aired.find("turn"), "turn:9:pair-1"));
	// The launcher's cover keeps it, and a press under the cover names it; uncovered, it stays.
	present(true, "watch");
	check(load_presentation(9).hidden && ui::load(9).turn && !ui::load(9).shown);
	press(ui::pad::cross);
	const auto held = pad_file(5);
	check(f.input.pad_events() == 5 && is(held.find("button"), "cross") && is(held.find("turn"), "turn:9:pair-1"));
	present(false, "watch");
	check(ui::load(9).turn);
	// A watch_ui without it ends it. The preview then shows in the fight, its time starting only now: the clock is let pass a
	// millisecond first, so a time started under the turn would read earlier than `before`.
	f.input.observe_phase(17, 5);
	check(ui::load(9).turn && !ui::load(9).new_line);
	const u64 before = ui::steady_ms();
	while (ui::steady_ms() == before)
	{
	}
	send_ui(2, preview + profiles);
	const auto after = ui::load(9);
	check(!after.turn && after.shown && after.new_line && after.new_line->id == "m1" && after.new_line_since_ms > before && after.profiles);
	press(ui::pad::cross);
	check(f.input.pad_events() == 5);
	press(ui::pad::start);
	check(f.input.pad_events() == 6 && !pad_file(6).find("turn"));
	// Between games the turn stays over the cover and Cross still names it.
	send_ui(3, turn);
	check(ui::load(9).turn);
	f.play(1);
	f.control("\"type\":\"end_game\",\"gameNumber\":1,\"finalFrame\":2");
	check(f.input.end(2, true));
	check(load_presentation(9).hidden && ui::load(9).turn && !ui::load(9).shown);
	press(ui::pad::cross);
	const auto between = pad_file(7);
	check(f.input.pad_events() == 7 && is(between.find("button"), "cross") && is(between.find("turn"), "turn:9:pair-1"));
	// A failed watch draws none.
	send_ui(3, turn, false);
	check(!f.input.healthy() && !ui::load(9).turn);
}

PBD_TEST(PbdSpectatorChannel, RecordedRankProfilesFollowTheWatchedCharacter)
{
	sample_document f(930);
	f.prepare();
	f.begin(1, 0, nullptr, true, fixed_picks + R"("rankProfiles":{"left":{"ranks":[{"rows":[12,13],"rank":19},{"rows":[7,8],"rank":34}]},"right":{"rank":10}},)");
	check(f.input.player_ranks({13, 32}) == std::array<u32, 2>{19, 10});
	check(f.input.player_ranks({8, 12}) == std::array<u32, 2>{34, 10});
	check(f.input.player_ranks({32, 12}) == std::array<u32, 2>{0, 10});
	sample_document legacy(931);
	legacy.prepare();
	legacy.begin();
	check(legacy.input.player_ranks({12, 32}) == std::array<u32, 2>{0, 0});
}

PBD_TEST(PbdSpectatorChannel, TheHudButtonChangesTheViewHereAndIsNeverReported)
{
	// D-pad Up changes the watcher's view in this game: no pad event file and nothing for the watched game. Under the cover, in a
	// broadcast and while the in-game menu holds the controller it does nothing, and so does the stick's Up. With the controls
	// hidden a click on the picture brings them back, but not the click that only brought the window forward.
	namespace ui = pbd::spectator_ui;
	namespace mouse = pbd::spectator::mouse;
	namespace hud = pbd::watch_view;
	sample_document f(957, true);
	f.prepare();
	f.begin(1, 0, nullptr, true, "");
	const auto present = [&](std::string_view mode)
	{
		f.control("\"type\":\"presentation\",\"hidden\":false,\"catchUp\":false,\"mode\":\"" + std::string(mode) +
				  "\",\"leftName\":\"Koi\",\"rightName\":\"Rook\",\"score\":{\"left\":0,\"right\":0},\"delayFrames\":180");
	};
	const auto press = [&](std::uint16_t word, bool dpad, bool menu = false)
	{
		f.input.read_pad(0, menu);
		f.input.read_pad(word, menu, dpad);
	};
	present("watch");
	f.control("\"type\":\"watch_ui\",\"revision\":1,\"bar\":true,\"firstTo\":2,\"unread\":0");
	const auto before = hud::revision();
	// The cover is up until the first intro is read back.
	press(ui::pad::up, true);
	check(hud::revision() == before && f.input.pad_events() == 0);
	f.packet(1, 1, 0, 0);
	check(f.input.poll_input(test_hash));
	f.play(0, true, {5, 40, 41});
	check(!load_presentation(9).hidden);
	// Before the first fight, the game on screen: one view on, no file.
	const auto from = hud::current();
	press(ui::pad::up, true);
	check(hud::revision() == before + 1 && hud::current() == hud::next(from) && f.input.pad_events() == 0);
	press(ui::pad::up, false);
	press(ui::pad::up, true, true);
	f.input.read_pad(0);
	check(hud::revision() == before + 1 && f.input.pad_events() == 0);
	// A click on the bar's HUD is the button, but not the press that only brought the window forward.
	mouse::layout bar;
	bar.add({56.f, 677.f, 120.f, 32.f, mouse::kind::view, ui::pad::up});
	mouse::publish(bar);
	check(mouse::pointer(150.f, 1039.f, 1920.f, 1080.f, true, 0.f, 0.f, true));
	for (int read = 0; read < 3; ++read)
		f.input.read_pad(0);
	check(hud::revision() == before + 1 && f.input.pad_events() == 0);
	check(mouse::pointer(150.f, 1039.f, 1920.f, 1080.f, true));
	for (int read = 0; read < 3; ++read)
		f.input.read_pad(0);
	check(hud::revision() == before + 2 && f.input.pad_events() == 0);
	// The controls hidden: the picture is a target, not a control.
	while (hud::current() != hud::view::clean)
		hud::cycle();
	const auto hidden = hud::revision();
	mouse::layout picture;
	picture.picture = true;
	mouse::publish(picture);
	check(mouse::active());
	check(!mouse::pointer(960.f, 400.f, 1920.f, 1080.f, true, 0.f, 0.f, true));
	f.input.read_pad(0);
	check(hud::revision() == hidden && hud::current() == hud::view::clean);
	check(!mouse::pointer(960.f, 400.f, 1920.f, 1080.f, true));
	f.input.read_pad(0);
	check(hud::revision() == hidden + 1 && hud::current() == hud::view::full && f.input.pad_events() == 0);
	mouse::publish({});
	// A broadcast shapes its own screen: Up does nothing there.
	present("broadcast");
	const auto aired = hud::revision();
	press(ui::pad::up, true);
	check(hud::revision() == aired && f.input.pad_events() == 0);
}
