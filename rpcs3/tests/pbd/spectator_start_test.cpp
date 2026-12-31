#include "spectator_channel_fixture.h"

#include "Emu/PBD/core/match/pbd_paired_game_start.h"
#include "Emu/PBD/core/match/pbd_spectator_local_channel.h"
#include "Emu/PBD/core/replay/pbd_replay_difference.h"
#include "Emu/PBD/core/replay/pbd_replay_notices.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_bytes.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

using namespace watch_fixture;

PBD_TEST(PbdSpectatorChannel, TheFirstFlowCounterCanBeZero)
{
	for (const u32 actual : {0u, 0x8000004du})
	{
		sample_document f;
		f.prepare();
		f.begin();
		const auto facts = pbd::lobby_set::sync_record({0, 1, actual, 17, 7, 0, {11, 22, 33}, true});
		f.packet(1, 1, 0, 0, 1, false, 0x40, {}, 1, 17, &facts);
		check(f.input.poll_input(test_hash) && f.input.reserve());
		check(f.input.verify_state(0, 1, 17, actual, 7, {11, 22, 33}));
		check(f.input.commit(0x01000000, 0x12efc, 0, f.completed(), {0x40, 0x20}));
	}
}

PBD_TEST(PbdSpectatorChannel, OriginalPairedGameStartsRequireTheirOwnSessionVersion)
{
	paired_environment environment;
	for (const u32 variant : {0u, 1u})
	{
		sample_document f;
		const auto text = paired_fixture(variant);
		f.write("spectator-session.json", text);
		const auto admitted = read_manifest(f.directory);
		check(admitted.value, "both synthetic peer pairs and their first-frame proofs admit");
		auto root = pbd::json::json_parser(text, 16384, 262144, 262144).parse();
		check(root.value);
		edit(*root.value, "schema") = value::string("pbd-spectator-session-1");
		f.write("spectator-session.json", pbd::json::serialize(*root.value));
		check(!read_manifest(f.directory).value, "paired data cannot use the older exact-agreement session");
		environment.set("PBD_SPECTATOR_NATIVE_3", std::nullopt);
		f.write("spectator-session.json", text);
		check(!read_manifest(f.directory).value, "the new native capability must be enabled");
		environment.set("PBD_SPECTATOR_NATIVE_3", "1");
		edit(*root.value, "schema") = value::string("pbd-spectator-session-2");
		auto& pair = edit(edit(*root.value, "capsuleStart"), "pairedStart");
		auto& capture = edit(edit(pair, "captures"), "right");
		auto envelope = pbd::json::json_parser(edit(capture, "envelope").text, 16384, 65536, 65536).parse();
		check(envelope.value);
		auto& flow = edit(edit(edit(*envelope.value, "capsule"), "generatorContext"), "flowLcg");
		u32 flow_word = 0;
		check(pbd::json::number32(&flow.items[0], 0, 0xffffffffu, flow_word));
		flow.items[0] = value::number(flow_word ^ 1u);
		edit(capture, "envelope") = value::string(pbd::json::serialize(*envelope.value));
		f.write("spectator-session.json", pbd::json::serialize(*root.value));
		check(!read_manifest(f.directory).value, "an unlisted generator difference refuses");
	}
}

PBD_TEST(PbdSpectatorChannel, APairsBackgroundPeopleMayStandApartButAreTheSamePeople)
{
	const paired_environment environment;
	const auto admits = [&](auto change)
	{
		return !!read_changed_right([&](value&, value& envelope)
			{
				change(edit(edit(edit(envelope, "capsule"), "carryOver"), "backgroundCharacters"));
			}).value;
	};
	const auto person = [](value& people, std::size_t index) -> value&
	{
		return edit(people, "characters").items[index];
	};
	check(admits([&](value& people)
			  {
				  edit(person(people, 0), "words").items[7] = value::number(0xffffffff);
				  edit(person(people, 1), "quiet") = value::number(0xffffffff);
			  }),
		"any place and any rest");
	check(!admits([&](value& people)
			  {
				  edit(person(people, 1), "kind") = value::number(10);
			  }),
		"another person");
	check(!admits([&](value& people)
			  {
				  std::swap(person(people, 0), person(people, 1));
			  }),
		"another order");
	check(!admits([&](value& people)
			  {
				  edit(people, "characters").items.pop_back();
				  edit(people, "count") = value::number(1);
			  }),
		"one person fewer");
}

PBD_TEST(PbdSpectatorChannel, APlacementCountThatReachedOnePlayerLateDoesNotRefuseTheWatch)
{
	const paired_environment environment;
	const auto counts = [](std::optional<pbd::rank_stakes::placement> left)
	{
		pbd::set_notices::set_view view;
		view.mode = pbd::set_notices::set_mode::ranked;
		view.placements = {left, std::nullopt};
		auto shown = pbd::set_notices::compose(view);
		shown.generation = 7;
		return *pbd::replay_notices::capture(shown, 7);
	};
	const auto refusal = [&](const value& right)
	{
		const auto read = read_changed_right([&](value&, value& envelope)
			{
				edit(envelope, "capsule").fields.emplace_back("placements", right);
			});
		return std::string(read.value ? "" : read.error);
	};
	check(refusal(counts(pbd::rank_stakes::placement{2, 5})).empty(), "the left player's launcher had not sent the count yet");
	check(refusal(counts(std::nullopt)).empty(), "only one game knew the set is Ranked");
	check(refusal(value::string("2/5")) == "spectator_paired_start_invalid: right.envelope.capsule.placements", "counts of another form");
}

PBD_TEST(PbdSpectatorChannel, APairOfTwoEmulatorFilesNeedsOneBuildFamily)
{
	const paired_environment environment;
	const std::string family(64, '5'), other(64, '6');
	// The refusal, empty for an admitted pair.
	const auto refusal = [&](std::string_view left, std::string_view right, auto change)
	{
		const auto read = read_changed_right([&](value& captures, value& envelope)
			{
				if (!left.empty())
					edit(captures, "left").fields.emplace_back("buildFamily", value::string(std::string(left)));
				if (!right.empty())
					edit(captures, "right").fields.emplace_back("buildFamily", value::string(std::string(right)));
				edit(edit(envelope, "build"), "emulatorSha256") = value::string(std::string(64, '7'));
				change(envelope);
			});
		return std::string(read.value ? "" : read.error);
	};
	const auto only_file = [](value&) {};
	check(refusal(family, family, only_file).empty(), "two files of one family are one build");
	check(refusal(family, other, only_file) == "spectator_paired_start_build_family", "two families");
	check(refusal("", "", only_file) == "spectator_paired_start_invalid: right.envelope.build.emulatorSha256", "two files without a family");
	for (const auto& [left, right] : {std::pair{family.c_str(), ""}, {"", family.c_str()}, {"5", "5"}})
		check(refusal(left, right, only_file) == "spectator_paired_start_invalid: buildFamily", "two files whose family is not known");
	check(refusal(family, family, [](value& envelope)
			  {
				  edit(edit(envelope, "build"), "gameExecutableSha256") = value::string(std::string(64, '8'));
			  }) == "spectator_paired_start_invalid: build.gameExecutableSha256",
		"another game executable");
	check(refusal(family, family, [](value& envelope)
			  {
				  edit(edit(edit(envelope, "capsule"), "generatorContext"), "flowLcg").items[0] = value::number(42);
			  }) == "spectator_paired_start_invalid: capsule.generatorContext.flowLcg.0",
		"another generator value");
	check(refusal(family, family, [](value& envelope)
			  {
				  edit(edit(envelope, "build"), "emulatorSha256") = value::string("7");
			  }) == "spectator_paired_start_invalid: right.envelope.build.emulatorSha256",
		"a file hash of another shape");
}

PBD_TEST(PbdSpectatorChannel, ARefusedSessionFileNamesTheFieldThatBrokeARule)
{
	// A viewer tries to join from an incomplete or inconsistent session file.
	const paired_environment environment;
	sample_document f;
	const auto whole = pbd::json::json_parser(paired_fixture(0), 16384, 262144, 262144).parse();
	check(whole.value);
	const auto refusal = [&](auto change)
	{
		auto root = *whole.value;
		change(root);
		f.write("spectator-session.json", pbd::json::serialize(root));
		return read_manifest(f.directory).error;
	};
	for (const auto& broken : {std::pair{"schema", value::string("pbd-spectator-session-3")}, {"generation", value::string("0")},
			 {"bindingDigest", value::string("1")}, {"titleId", value::string("NPUB00000")}, {"recipeSha256", value::string("c")},
			 {"seed", value::number(0)}, {"roundsPerGame", value::number(2)}, {"syncDefinition", value::string("pbd-peer-sync-v2")}})
		check(refusal([&](value& root)
				  {
					  edit(root, broken.first) = broken.second;
				  }) == std::string("spectator_session_invalid: ") + broken.first,
			broken.first);
	check(refusal([](value& root)
			  {
				  edit(root, "seed") = value::number(0);
				  edit(root, "build") = value::string("");
			  }) == "spectator_session_invalid: build",
		"the first of two broken fields in the order of the reader");
	check(refusal([](value& root)
			  {
				  edit(edit(root, "capsuleStart"), "gameNumber") = value::number(0);
			  }) == "spectator_capsule_invalid: gameNumber",
		"a field of the start");
	check(refusal([](value& root)
			  {
				  edit(edit(edit(root, "capsuleStart"), "capsule"), "sessionSeed") = value::number(1);
			  }) == "spectator_capsule_identity_mismatch: sessionSeed",
		"a start of another set");
}

PBD_TEST(PbdSpectatorChannel, OnlyTheUnusedGeneratorSeedIsLeftOutOfAGameStart)
{
	using pbd::json::serialize;
	const auto captured = [](u32 seed)
	{
		auto out = paired_generators(13);
		edit(out, "flowLcg").items[1] = value::number(seed);
		return out;
	};
	const auto agree = [](const value& left, const value& right)
	{
		const auto start = [](const value& generators)
		{
			return value::object({{"capsule", value::object({{"generatorContext", generators}})}});
		};
		return !pbd::paired_start::difference(start(left), start(right));
	};
	const auto recorded = pbd::paired_start::start_generators(captured(920));
	check(!agree(captured(920), captured(989)), "the comparison itself makes no exception for this value");
	check(serialize(recorded) == serialize(pbd::paired_start::start_generators(captured(989))), "two such games record one start");

	const auto other = [&](std::string_view generator, auto change, bool compared = true)
	{
		auto out = captured(920);
		change(edit(out, generator));
		out = pbd::paired_start::start_generators(std::move(out));
		check(serialize(out) != serialize(recorded), "every other generator value is recorded");
		check(agree(recorded, out) != compared, "and compared, except for the ambient sound's own generator");
	};
	other("flowLcg", [](value& item)
		{
			item.items[0] = value::number(42);
		});
	other("sharedLibc140Hex", [](value& item)
		{
			item.text[0] = '1';
		});
	for (const auto name : {"matchSeedLcg", "state", "count"})
		other("network", [&](value& item)
			{
				edit(item, name) = value::number(77);
			});
	for (const auto name : {"stylesHex", "eligibilityHex"})
		other("mokujin", [&](value& item)
			{
				edit(item, name).text[0] = '1';
			});
	other("mt", [](value& item)
		{
			edit(item, "index") = value::number(99);
		},
		false);
	other("mt", [](value& item)
		{
			edit(item, "words").items[623] = value::number(1);
		},
		false);
}

PBD_TEST(PbdSpectatorChannel, PairedProofStaysRelativeAcrossTheBattleBarrier)
{
	const paired_environment environment;
	sample_document source;
	source.write("spectator-session.json", paired_fixture(1, 251));
	const auto parsed = read_manifest(source.directory);
	check(parsed.value && parsed.value->session_segment() == 256);
	const auto& m = *parsed.value;
	const auto begin = R"("type":"begin_game","gameNumber":3,"originBoundary":537,"originCounter":2147483725,"kind":"capsule_start",)" +
	                   fixed_picks + R"("roundsPerGame":3,"throwBreakLookahead":)" + pbd::json::serialize(pbd::throw_break::record_json(m.capsule_throw_break));
	sample_document f(false, m);
	f.prepare();
	f.control(begin + R"(,"segmentBase":251)");
	f.packet(1, 3, m.watch_first_frame, m.source_origin + 1, 2, false, 0x40, {}, 6, 17, &m.pair_first);
	check(f.input.poll_input(test_hash) && f.input.set_native_anchor(900));
	const auto frame = f.input.reserve();
	check(frame && frame->segment == 257);
	check(f.input.verify_state(900, 257, 17, frame->counter, 7, {11, 22, 33}));
	sample_document missing(false, m);
	missing.prepare();
	missing.control(begin, false);
	check(missing.input.reason() == "spectator_capsule_identity_mismatch");
	source.write("spectator-session.json", paired_fixture(1, 0xffffff01u));
	check(!read_manifest(source.directory).value);
}

PBD_TEST(PbdSpectatorChannel, PairedFirstFrameMustExecuteItsOriginalFullProof)
{
	const paired_environment environment;
	sample_document source;
	const auto text = paired_fixture(0);
	source.write("spectator-session.json", text);
	const auto parsed = read_manifest(source.directory);
	check(parsed.value && parsed.value->watch_paired, "the watch starts from a verified paired manifest");
	auto binding = *parsed.value;
	binding.binding = identity().binding;
	binding.generation = 123;
	const auto root = pbd::json::json_parser(text, 16384, 262144, 262144).parse();
	check(root.value);
	const auto* pair = root.value->find("capsuleStart")->find("pairedStart");
	std::array<std::uint8_t, 48> facts{};
	check(pbd::json::parse_lower_hex(pair->find("proof")->find("factsHex")->text, facts));
	const auto boundary = load<u32>(facts, 0), segment = load<u32>(facts, 4), counter = load<u32>(facts, 8), scene = load<u32>(facts, 12);
	// Test the original proof, a substituted first packet, a fighter difference, an exact background difference,
	// an allowed background difference in normal mode, an input-history difference and a substituted source mask.
	for (unsigned variant = 0; variant < 7; ++variant)
	{
		auto watched = binding;
		watched.exact_hashes = variant == 3;
		sample_document f(false, watched);
		check(f.input.prepare(9, 0x01000000, 0, 0x8000004d, binding.checkpoint, binding.emulator));
		f.control("\"type\":\"begin_game\",\"gameNumber\":2,\"originBoundary\":" + std::to_string(binding.watch_game_origin) +
				  ",\"originCounter\":2147483725,\"kind\":\"capsule_start\",\"stageId\":" + std::to_string(binding.stage) + ",\"leftCharacterRow\":" +
				  std::to_string(binding.left) + ",\"rightCharacterRow\":" + std::to_string(binding.right) + ",\"roundsPerGame\":3,\"throwBreakLookahead\":" +
				  pbd::json::serialize(*root.value->find("capsuleStart")->find("capsule")->find("throwBreakLookahead")));
		auto packet_facts = facts;
		if (variant == 1)
			packet_facts[24] ^= 1;
		if (variant == 6)
			packet_facts[16] ^= 1;
		// The declared throw-break rule holds one successor while the first frame executes.
		f.packet(1, 2, binding.watch_first_frame, boundary, 2, false, 0x40, {}, segment, scene, &packet_facts);
		const bool substituted = variant == 1 || variant == 6;
		check(f.input.poll_input(test_hash) == !substituted);
		if (substituted)
		{
			check(f.input.reason() == "capsule_proof_mismatch");
			continue;
		}
		check(f.input.set_native_anchor(900));
		check(f.input.reserve());
		std::array<u64, 3> combat{load<u64>(facts, 24), load<u64>(facts, 32), load<u64>(facts, 40)};
		if (variant == 2)
			combat[0] ^= 1;
		if (variant == 3 || variant == 4)
			combat[1] ^= 1;
		if (variant == 5)
			combat[2] ^= 1;
		const bool may_continue = variant != 3; // only exact mode refuses a hash
		check(f.input.verify_state(900, segment, scene, counter, 7, combat) == may_continue);
		const auto told = f.input.take_hash_difference();
		if (!may_continue)
			check(f.input.reason() == "peer_sync_hash_mismatch" && f.input.consumed() == binding.watch_first_frame,
				"exact mode holds a paired first frame to its hashes");
		if (variant >= 4 || variant == 2)
			check(told == (variant == 2 ? 0u : variant == 4 ? pbd::replay_difference::background_region :
															  2u));
		else
			check(!told, "a matching or refused paired first frame does not report a continued difference");
	}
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
		binding.input_segment = 20;
		sample_document f(false, binding);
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

PBD_TEST(PbdSpectatorChannel, OrdinaryBindingsStillRequireTheOriginalPadBytes)
{
	sample_document f;
	f.prepare();
	f.begin();
	f.packet(1, 1, 0, 0, 2, false, 0x40, {3, 0});
	check(!f.input.poll_input(test_hash));
	check(f.input.reason() == "noncanonical_pad");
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
			sample_document f(false, m);
			f.prepare();
			check(f.input.set_native_anchor(5));
			check(f.input.set_native_anchor(5));
			check(f.input.recorded_boundary(5) == origin + 57);
			check(f.input.watch_native_boundary(origin + 57) == 5);
			f.control("\"type\":\"begin_game\",\"gameNumber\":" + std::to_string(game) + ",\"originBoundary\":" + std::to_string(origin) +
					  ",\"originCounter\":2147483825,"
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
	sample_document f(false, m);
	f.prepare();
	check(f.input.set_native_anchor(70000));
	check(f.input.recorded_boundary(70000) == 107);
	check(f.input.watch_native_boundary(107) == 70000);
	check(f.input.recorded_boundary(69999) == ~0u);
	check(f.input.watch_native_boundary(106) == ~0u);
	check(f.input.watch_native_boundary(maximum_boundary) == ~0u);
	check(f.input.watch_native_boundary(~0u) == ~0u);
	m.source_origin = maximum_boundary - 1;
	sample_document near_end(false, m);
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
		sample_document f(false, m);
		f.prepare();
		check(f.input.set_native_anchor(5));
		check(!f.input.set_native_anchor(6) && f.input.reason() == "capsule_native_anchor_changed");
	}
	const std::array<std::array<u64, 3>, 2> mismatches{{
		{{99, 22, 33}},
		{{11, 22, 99}},
	}};
	for (const bool exact : {false, true})
	{
		auto watched = m;
		watched.exact_hashes = exact;
		for (u32 i = 0; i < mismatches.size(); ++i)
		{
			sample_document f(false, watched);
			f.prepare();
			check(f.input.set_native_anchor(5));
			f.control("\"type\":\"begin_game\",\"gameNumber\":3,\"originBoundary\":100,\"originCounter\":2147483825,"
					  "\"kind\":\"capsule_start\"," +
					  fixed_picks + "\"roundsPerGame\":3");
			f.packet(1, 3, 7, 107);
			check(f.input.poll_input(test_hash) && f.input.reserve());
			const bool proceeds = f.input.verify_state(5, 1, 17, 0x8000004d + 107, 7, mismatches[i]);
			const auto told = f.input.take_hash_difference();
			if (exact)
			{
				check(!proceeds && f.input.reason() == "peer_sync_hash_mismatch" && !told,
					"exact mode refuses the first difference without a continuation notice");
				check(f.input.consumed() == 7 && load_presentation(9).native_through == 0);
				continue;
			}
			check(proceeds && told == 2 * i && f.input.consumed() == 7,
				"the first unpaired difference is reported before consuming its input");
			check(f.input.commit(0x01000000, 0x12efc, 5, f.completed(), {0x40, 0x20}));
			check(f.input.reserve() && f.input.verify_state(6, 1, 17, 0x8000004d + 108, 7, mismatches[i]));
			check(f.input.commit(0x01000000, 0x12efc, 6, f.completed(), {0x40, 0x20}));
			check(f.input.healthy() && f.input.consumed() == 9 && !f.input.take_hash_difference(),
				"the second difference neither stops the watch nor reports another notice");
		}
	}
}

PBD_TEST(PbdSpectatorChannel, LaterGameStartPlaysOnThroughLocalHashDifferences)
{
	// A watch that joins at a later game of its set starts from that game's start record, as a saved replay of it does.
	// Local hash-only differences after a capsule start play on, and only the first gets a diagnostic note.
	// A frame that no longer lines up still ends the watch, and so does any difference in exact mode. A watch that follows
	// its set from the start is judged the same way.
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
		sample_document f(false, later_game(false));
		start_watch(f);
		check(f.input.verify_state(5, 1, 17, 0x8000004d + 107, 7, {11, 99, 33}), "a background-only difference");
		check(f.input.take_hash_difference() == pbd::replay_difference::background_region);
		check(f.input.commit(0x01000000, 0x12efc, 5, f.completed(), {0x40, 0x20}));
		check(f.input.reserve() && f.input.verify_state(6, 1, 17, 0x8000004d + 108, 7, {11, 98, 33}));
		check(f.input.commit(0x01000000, 0x12efc, 6, f.completed(), {0x40, 0x20}));
		check(!f.input.take_hash_difference(), "told once");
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
		sample_document f(false, later_game(false));
		start_watch(f);
		check(f.input.verify_state(5, 1, 17, 0x8000004d + 107, 7, aggregates[i]),
			"local differences in the digest are not an ambiguity about the accepted input");
		check(f.input.commit(0x01000000, 0x12efc, 5, f.completed(), {0x40, 0x20}));
		check(f.input.healthy() && f.input.consumed() == 8 && f.input.take_hash_difference(),
			"the accepted input still executes and the difference is logged once");
	}
	{
		sample_document f(false, later_game(false));
		start_watch(f);
		check(!f.input.verify_state(5, 1, 17, 0x8000004d + 108, 7, {11, 99, 33}) &&
				  f.input.reason() == "native_coordinate_mismatch" && f.input.consumed() == 7,
			"a frame that no longer lines up still cannot be consumed");
	}
	{
		sample_document f(false, later_game(true));
		start_watch(f);
		check(!f.input.verify_state(5, 1, 17, 0x8000004d + 107, 7, {11, 99, 33}) && f.input.reason() == "peer_sync_hash_mismatch",
			"a background-only difference in exact mode");
	}
	{
		sample_document f;
		f.prepare();
		f.begin();
		f.packet(1, 1, 0, 0);
		check(f.input.poll_input(test_hash) && f.input.reserve());
		check(f.input.verify_state(0, 1, 17, 0x8000004d, 7, {11, 99, 33}) &&
				  f.input.take_hash_difference() == pbd::replay_difference::background_region,
			"a background-only difference in a watch from its set's start");
	}
#ifdef PBD_DIAGNOSTIC_BUILD
	{
		// PBD_REPLAY_EXACT=1, as a verification of the netcode sets it, holds a later game's start to every hash.
		paired_environment environment;
		sample_document source;
		source.write("spectator-session.json", paired_fixture(0));
		environment.set("PBD_REPLAY_EXACT", "1");
		const auto exact = read_manifest(source.directory);
		environment.set("PBD_REPLAY_EXACT", "true");
		const auto inputs = read_manifest(source.directory);
		check(exact.value && exact.value->exact_hashes, "PBD_REPLAY_EXACT=1");
		check(inputs.value && !inputs.value->exact_hashes, "any other PBD_REPLAY_EXACT");
		auto root = pbd::json::json_parser(paired_fixture(0), 16384, 262144, 262144).parse();
		check(root.value);
		edit(*root.value, "schema") = value::string("pbd-spectator-session-1");
		std::erase_if(root.value->fields, [](const auto& field) { return field.first == "capsuleStart"; });
		source.write("spectator-session.json", pbd::json::serialize(*root.value));
		environment.set("PBD_REPLAY_EXACT", "1");
		const auto clean = read_manifest(source.directory);
		check(clean.value && clean.value->exact_hashes);
		sample_document first(false, clean.value);
		first.prepare();
		first.begin();
		first.packet(1, 1, 0, 0);
		check(first.input.poll_input(test_hash) && first.input.reserve());
		check(!first.input.verify_state(0, 1, 17, 0x8000004d, 7, {11, 99, 33}) && first.input.reason() == "peer_sync_hash_mismatch");
	}
#endif
}
