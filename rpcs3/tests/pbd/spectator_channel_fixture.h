#pragma once

// The watch tests' session: its files in a fresh temporary directory, the commands and input packets a launcher would write for
// it, and the channel that reads them.
#include "pbd_test_directory.h"
#include "test_switches.h"
#include "pbd_test.h"

#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/match/pbd_paired_game_start.h"
#include "Emu/PBD/core/match/pbd_rematch_json.h"
#include "Emu/PBD/core/match/pbd_spectator_local_channel.h"
#include "Emu/PBD/core/replay/pbd_replay_carry_codec.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_bytes.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace watch_fixture
{
	using pbd::test::check;
	using namespace pbd::json;
	using namespace pbd::spectator;
	using pbd::bytes::load;
	inline digest test_hash(const std::uint8_t* bytes, std::size_t size)
	{
		digest out{};
		for (std::size_t i = 0; i < size; ++i)
			out[i % out.size()] = static_cast<std::uint8_t>((out[i % out.size()] * 33u) ^ bytes[i]);
		return out;
	}
	inline void put(std::vector<std::uint8_t>& bytes, std::size_t at, u64 value, unsigned count)
	{
		for (unsigned i = 0; i < count; ++i)
			bytes[at + i] = static_cast<std::uint8_t>(value >> (8 * i));
	}
	// A fixed set binds stage 17 and rows 12/32 for every game; an in-game set binds none.
	inline manifest identity(bool in_game = false)
	{
		manifest m;
		m.generation = 123;
		m.seed = 77;
		m.rounds = 3;
		if (in_game)
			m.in_game = true;
		else
		{
			m.stage = 17;
			m.left = 12;
			m.right = 32;
		}
		m.binding.fill(1);
		m.build = "test-build";
		m.compat = "test-compat";
		m.title = "NPUB30009";
		m.emulator = std::string(64, 'a');
		m.checkpoint = std::string(64, 'b');
		m.recipe = std::string(64, 'c');
		m.applied = true;
		return m;
	}
	inline const std::string fixed_picks = "\"stageId\":17,\"leftCharacterRow\":12,\"rightCharacterRow\":32,";
	inline std::optional<std::optional<picks>> parse_picks(const std::string& text)
	{
		const auto parsed = pbd::json::json_parser(text).parse();
		check(parsed.value);
		std::optional<picks> out;
		if (!read_picks(*parsed.value, out))
			return {};
		return out;
	}
	struct latched_words
	{
		u64 raw = 0, effective = 0, held = 0, rising = 0;
	};
	struct port
	{
		bool posted = true;
		std::optional<u32> injected_r3 = 0, stored_held = 0, stored_rising = 0;
		std::optional<latched_words> latched = latched_words{};
	};
	struct row
	{
		bool entry_seen = true, completed = true, before_read = true;
		const char* failure = nullptr;
		const char* soft = nullptr;
		std::array<port, 2> ports{};
	};
	struct sample_document
	{
		const pbd::test::temporary_directory scratch;
		const std::filesystem::path& directory = scratch.path;
		local_channel input;
		u32 controls = 0;
		explicit sample_document(bool in_game = false, std::optional<manifest> selected = {}, bool background = false)
			: input(directory, selected.value_or(identity(in_game)), background) {}
		bool finish(u32 boundary, bool draw = false)
		{
			const auto rounds = static_cast<std::int32_t>(input.identity().rounds);
			local_channel::final_score score{{rounds, draw ? rounds : 0}, std::nullopt};
			if (!draw)
				score.side = 0;
			return input.finish_game(boundary, local_channel::exit_state::left_battle, score);
		}
		void write(const std::string& name, const std::string& text)
		{
			std::ofstream out(directory / name, std::ios::binary);
			out << text;
			out.close();
			check(out);
		}
		void queue_control(const std::string& tail)
		{
			++controls;
			write("spectator-control-" + std::to_string(controls) + ".json",
				"{\"schema\":\"pbd-spectator-control-1\",\"generation\":\"123\",\"bindingDigest\":\"" + hex(identity().binding) +
					"\",\"serial\":" + std::to_string(controls) + "," + tail + "}");
		}
		bool control(const std::string& tail, bool valid = true, const pbd::rematch::options* actual = nullptr)
		{
			queue_control(tail);
			const auto result = input.poll_control([actual](pbd::rematch::options& out)
				{
					if (!actual)
						return false;
					out = *actual;
					return true;
				});
			check(result == valid);
			return result;
		}
		void begin(u32 game = 1, u32 origin = 0, const native_round* round = nullptr, bool valid = true, const std::string& picks_fields = fixed_picks)
		{
			control("\"type\":\"begin_game\",\"gameNumber\":" + std::to_string(game) + ",\"originBoundary\":" + std::to_string(origin) +
						",\"originCounter\":2147483725,\"kind\":\"" + (game == 1 ? "clean_character_select" : "natural_vs") +
						"\"," + picks_fields + "\"roundsPerGame\":3" +
						(round ? ",\"nativeRound\":" + pbd::json::serialize(round->json()) : ""),
				valid);
		}
		bool game_picks(u32 game, u32 stage, u32 left, u32 right, bool valid = true)
		{
			return control("\"type\":\"game_picks\",\"gameNumber\":" + std::to_string(game) + ",\"stageId\":" + std::to_string(stage) +
							   ",\"leftCharacterRow\":" + std::to_string(left) + ",\"rightCharacterRow\":" + std::to_string(right),
				valid);
		}
		// The report with this serial, as the native consumer wrote it.
		std::string report(u32 serial)
		{
			std::ifstream in(directory / ("spectator-native-" + std::to_string(serial) + ".json"), std::ios::binary);
			check(in);
			return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
		}
		void prepare()
		{
			check(input.prepare(9, 0x01000000, 0, 0x8000004d, identity().checkpoint, identity().emulator));
		}
		void packet(u32 serial, u32 game, u32 first, u32 boundary, u32 count = 2, bool corrupt = false, u32 raw_left = 0x40,
			const std::array<u32, 2>& look_slots = {}, u32 segment = 1, u32 scene = 17, const std::array<std::uint8_t, 48>* first_facts = nullptr)
		{
			std::vector<std::uint8_t> bytes(header_bytes + count * applied_frame_bytes);
			constexpr std::array<std::uint8_t, 8> magic{'P', 'B', 'D', 'S', 'P', 'C', '1', 0};
			std::copy(magic.begin(), magic.end(), bytes.begin());
			put(bytes, 8, 123, 8);
			put(bytes, 16, game, 4);
			put(bytes, 20, first, 4);
			put(bytes, 24, count, 2);
			put(bytes, 26, 1, 2);
			put(bytes, 28, serial, 4);
			const auto binding = identity().binding;
			std::copy(binding.begin(), binding.end(), bytes.begin() + 32);
			for (u32 i = 0; i < count; ++i)
			{
				const auto offset = header_bytes + i * applied_frame_bytes;
				put(bytes, offset, raw_left, 2);
				put(bytes, offset + 2, look_slots[0], 1);
				put(bytes, offset + 8, 0x20, 2);
				put(bytes, offset + 10, look_slots[1], 1);
				put(bytes, offset + 16, boundary + i, 4);
				put(bytes, offset + 20, segment, 4);
				put(bytes, offset + 24, 0x8000004d + boundary + i, 4);
				put(bytes, offset + 28, scene, 4);
				put(bytes, offset + 32, 7, 4);
				put(bytes, offset + 40, 11, 8);
				put(bytes, offset + 48, 22, 8);
				put(bytes, offset + 56, 33, 8);
				put(bytes, offset + 64, 0x40, 2);
				put(bytes, offset + 72, 0x20, 2);
			}
			if (first_facts)
				std::copy(first_facts->begin(), first_facts->end(), bytes.begin() + header_bytes + 16);
			auto hash = test_hash(bytes.data() + header_bytes, count * applied_frame_bytes);
			if (corrupt)
				hash[0] ^= 1;
			std::copy(hash.begin(), hash.end(), bytes.begin() + 64);
			std::ofstream out(directory / ("spectator-input-" + std::to_string(serial) + ".bin"), std::ios::binary);
			out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
			out.close();
			check(out);
		}
		row completed()
		{
			row result;
			result.ports[0].injected_r3 = 0x40;
			result.ports[0].latched->raw = result.ports[0].latched->effective = 0x40;
			result.ports[1].injected_r3 = 0x20;
			result.ports[1].latched->raw = result.ports[1].latched->effective = 0x20;
			return result;
		}
		void play(u32 boundary, bool expose = false, picks applied = {17, 12, 32})
		{
			const auto frame = input.reserve();
			check(frame && frame->boundary == boundary);
			check(input.verify_state(boundary, 1, 17, 0x8000004d + boundary, 7, {11, 22, 33}));
			if (expose)
				check(input.expose(0x01000000, boundary, applied.stage, applied.left, applied.right, 3, true));
			check(input.commit(0x01000000, 0x12efc, boundary, completed(), {0x40, 0x20}));
		}
		// The intro readback of one game with these picks, which the channel must refuse.
		void refused_intro(u32 boundary, picks applied, std::string_view reason)
		{
			const auto frame = input.reserve();
			check(frame && frame->boundary == boundary);
			check(input.verify_state(boundary, 1, 17, 0x8000004d + boundary, 7, {11, 22, 33}));
			check(!input.expose(0x01000000, boundary, applied.stage, applied.left, applied.right, 3, true));
			check(input.reason() == reason && load_presentation(9).hidden && input.consumed() == 0);
		}
	};

	// A watcher that may start at the players' game, from its recording or paired with it.
	struct paired_environment : pbd::test::test_switches
	{
		paired_environment()
			: test_switches{{"PBD_SPECTATOR_NATIVE_2", "1"}, {"PBD_SPECTATOR_NATIVE_3", "1"}}
		{
		}
	};
	// Host-local words can differ between the pair, while rules and gameplay words agree.
	inline value paired_generators(u32 ambient)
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

	inline value paired_capsule(const manifest& m, u32 ambient, u32 source, u32 segment)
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
			saved.records->bytes[side * pbd::replay_memory::actor_stride + pbd::actor_field::bone_root] =
				static_cast<std::uint8_t>(ambient + side);
		// The fight does not decide where the stage's background people stand: these stand apart in the two games.
		saved.background = carry::background_characters{{{3, {1, 2, ambient}, ambient}, {9, {ambient}, 0}}};
		auto retained = carry::encode_game_values(saved);
		retained.fields.emplace_back("nativeOrdinal", value::number(1));
		retained.fields.emplace_back("appliedHandicapPercent", value::array({value::number(100), value::number(100)}));
		retained.fields.emplace_back("nativeInputContext", value::object({{"schema", value::string("dr-native-keyread-clock-draft-1")},
															   {"counter", value::number(source + ambient)}}));
		retained.fields.emplace_back("nativeReplayFlag", value::number(0));
		retained.fields.emplace_back(
			"styleProducer", value::object({{"nativeReplayFlag", value::number(0)}, {"nativeOrdinal", value::number(1)}, {"leftRow", value::number(m.left)},
								 {"rightRow", value::number(m.right)}, {"generatorContext", paired_generators(ambient + 8)}}));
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

	inline std::string paired_fixture(u32 variant, u32 base = 0)
	{
		using pbd::json::serialize;
		const auto m = identity();
		const u32 source = 440 + 103 * variant, origin = source - 5 - variant, first = source + 1 - origin;
		const u32 game = 2 + variant, segment = 4 + variant, input_segment = segment + variant;
		auto left = paired_capsule(m, 13 + variant, source, segment);
		auto right = paired_capsule(m, 21 + variant, source, segment);
		if (base)
			for (auto* capsule : {&left, &right})
				capsule->fields.emplace_back("segmentBase", value::number(base));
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
	inline value& edit(value& item, std::string_view key)
	{
		for (auto& field : item.fields)
			if (field.first == key)
				return field.second;
		throw std::runtime_error("missing_fixture_field");
	}
	// The pair of paired_fixture(0) after `change` to its captures and to the right player's envelope.
	template <typename Change>
	inline pbd::json::result<manifest> read_changed_right(Change change)
	{
		using pbd::json::serialize;
		auto root = pbd::json::json_parser(paired_fixture(0), 16384, 262144, 262144).parse();
		check(root.value);
		auto& captures = edit(edit(edit(*root.value, "capsuleStart"), "pairedStart"), "captures");
		auto& capture = edit(captures, "right");
		auto envelope = pbd::json::json_parser(edit(capture, "envelope").text, 16384, 65536, 65536).parse();
		check(envelope.value);
		change(captures, *envelope.value);
		edit(capture, "envelope") = value::string(serialize(*envelope.value));
		sample_document f;
		f.write("spectator-session.json", serialize(*root.value));
		return read_manifest(f.directory);
	}
} // namespace watch_fixture
