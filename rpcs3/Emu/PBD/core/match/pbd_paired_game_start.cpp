#include "Emu/PBD/core/match/pbd_paired_game_start.h"

#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/replay/pbd_replay_carry_codec.h"
#include "Emu/PBD/core/replay/pbd_replay_notices.h"
#include "Emu/PBD/core/replay/pbd_start_capsule.h"
#include "Emu/PBD/core/util/pbd_json.h"

#include <algorithm>

namespace pbd::paired_start
{
	using namespace pbd::json;

	namespace
	{
		// The first part that breaks a rule, or nothing.
		using broken_part = std::optional<std::string>;

		bool uint(const value& item, std::uint32_t maximum = 0xffffffffu)
		{
			std::uint32_t ignored = 0;
			return number32(&item, 0, maximum, ignored);
		}

		bool hash_text(const value* item)
		{
			return item && item->kind == json_kind::string && pbd::json::is_sha256(item->text);
		}

		bool generator_state(const value& words)
		{
			return words.kind == json_kind::array && words.items.size() == game_address::mt_words &&
			       std::all_of(words.items.begin(), words.items.end(), [](const value& word)
					   {
						   return uint(word);
					   });
		}

		// Each actor's bone root links back to that actor; apply_actor_records keeps the local object.
		bool same_actor_records(const value& left, const value& right)
		{
			std::array<std::uint8_t, pbd::replay_memory::actor_records_bytes> a{}, b{};
			if (left.kind != json_kind::string || !parse_lower_hex(left.text, a) || !parse_lower_hex(right.text, b))
				return false;
			for (const std::size_t actor : {std::size_t{0}, std::size_t{pbd::replay_memory::actor_stride}})
			{
				const auto root = static_cast<std::ptrdiff_t>(actor + pbd::actor_field::bone_root);
				std::fill_n(a.begin() + root, 4, std::uint8_t{0});
				std::fill_n(b.begin() + root, 4, std::uint8_t{0});
			}
			return a == b;
		}

		// Where one of the stage's background people stands, or how long they rest.
		bool background_person(std::string_view path)
		{
			constexpr std::string_view people = "capsule.carryOver.backgroundCharacters.characters.";
			if (!path.starts_with(people))
				return false;
			path.remove_prefix(people.size());
			path.remove_prefix(std::min(path.find('.'), path.size()));
			return path == ".quiet" || path.starts_with(".words.");
		}

		// For a field in which two games of one start may differ: whether both values are possible ones. Nothing for every
		// other field.
		std::optional<bool> possible_values(const value& left, const value& right, std::string_view path)
		{
			if (background_person(path) || path == "capsule.carryOver.nativeInputContext.counter")
				return uint(left) && uint(right);
			if (path == "capsule.generatorContext.mt.index" || path == "capsule.carryOver.styleProducer.generatorContext.mt.index")
				return uint(left, game_address::mt_words) && uint(right, game_address::mt_words);
			if (path == "capsule.generatorContext.mt.words" || path == "capsule.carryOver.styleProducer.generatorContext.mt.words")
				return generator_state(left) && generator_state(right);
			if (path == "capsule.carryOver.actorRecords.bytesHex")
				return same_actor_records(left, right);
			return {};
		}

		bool generation_number(const value& item)
		{
			return item.kind == json_kind::string && !item.text.empty() && item.text.size() <= 20 && item.text.front() != '0' &&
			       item.text.find_first_not_of("0123456789") == std::string::npos;
		}

		// A game that continues a set cannot make up what its start does not carry over from the game before.
		broken_part check_carry(const value& capsule)
		{
			const auto* carry = capsule.find("carryOver");
			if (!carry)
				return "capsule.carryOver";
			for (const std::string_view field : {"nativeInputContext", "styleProducer"})
				if (!carry->find(field))
					return std::string("capsule.carryOver.").append(field);
			for (const std::string_view field : pbd::replay_carry::carried_fields)
				if (!carry->find(field))
					return std::string("capsule.carryOver.").append(field);
			if (!pbd::replay_carry::decode_game_values(*carry).value)
				return "capsule.carryOver";
			return {};
		}

		// One side's record, read to `envelope`. Without an `emulator` it may come from any emulator file.
		broken_part read_capture(const value& capture, std::uint32_t game, std::uint32_t boundary, std::optional<std::string_view> emulator,
			value& envelope)
		{
			if (!generation_number(*capture.find("generation")))
				return "generation";
			if (!hash_text(capture.find("envelopeIdentity")))
				return "envelopeIdentity";
			const auto& text = *capture.find("envelope");
			auto parsed = text.kind == json_kind::string ? parse_start(text.text) : std::nullopt;
			if (!parsed || !exact_fields(&*parsed, {"schema", "game", "sourceBoundary", "build", "capsule"}))
				return "envelope";
			envelope = std::move(*parsed);
			if (!is(envelope.find("schema"), "pbd-game-start-capsule-envelope-1"))
				return "envelope.schema";
			std::uint32_t ignored = 0;
			if (!number32(envelope.find("game"), game, game, ignored))
				return "envelope.game";
			if (!number32(envelope.find("sourceBoundary"), boundary, boundary, ignored))
				return "envelope.sourceBoundary";
			const auto& build = *envelope.find("build");
			if (!exact_fields(&build, {"capsuleSchema", "emulatorSha256", "gameExecutableSha256"}))
				return "envelope.build";
			const auto* file = build.find("emulatorSha256");
			if (!(emulator ? is(file, *emulator) : hash_text(file)))
				return "envelope.build.emulatorSha256";
			return check_carry(*envelope.find("capsule"));
		}

		void set_emulator(value& envelope, std::string_view emulator)
		{
			for (auto& [name, build] : envelope.fields)
				if (name == "build")
					for (auto& [field, hash] : build.fields)
						if (field == "emulatorSha256")
							hash = value::string(std::string(emulator));
		}

		// Each player's launcher sends the placement counts in its own time, so one game can start without the other's. They are
		// only drawn, and never in a spectator's game. False when they have another form.
		bool leave_out_placements(value& envelope)
		{
			for (auto& [name, capsule] : envelope.fields)
				if (name == "capsule")
				{
					if (const auto* counts = capsule.find("placements"); counts && !pbd::replay_notices::read(counts))
						return false;
					std::erase_if(capsule.fields, [](const auto& field)
						{
							return field.first == "placements";
						});
				}
			return true;
		}

		// The facts both games recorded of the first frame after the start, read to `bytes`.
		broken_part read_first_facts(const value& proof, std::uint32_t boundary, std::uint32_t segment, std::uint32_t first,
			std::array<std::uint8_t, pbd::lobby_set::sync_record_bytes>& bytes)
		{
			if (!exact_fields(&proof, {"encoding", "definition", "firstFrame", "factsHex"}))
				return "proof";
			if (!is(proof.find("encoding"), pbd::lobby_set::sync_encoding))
				return "proof.encoding";
			if (!is(proof.find("definition"), pbd::lobby_set::sync_definition))
				return "proof.definition";
			std::uint32_t ignored = 0;
			if (!number32(proof.find("firstFrame"), first, first, ignored))
				return "proof.firstFrame";
			const auto* text = proof.find("factsHex");
			if (text->kind != json_kind::string || !parse_lower_hex(text->text, bytes))
				return "proof.factsHex";
			const auto facts = pbd::lobby_set::read_sync_record(bytes);
			if (facts.boundary != boundary + 1 || facts.segment != segment || facts.mask != pbd::lobby_set::all_sync_regions ||
				!possible_outside(facts))
				return "proof.factsHex";
			return {};
		}
	} // namespace

	std::optional<value> parse_start(const std::string& text)
	{
		// The text is one string of the file that carries it.
		constexpr auto max_bytes = pbd::start_capsule::max_string_bytes;
		return text.size() <= max_bytes ? json_parser(text, pbd::start_capsule::max_nodes, max_bytes, max_bytes).parse().value : std::nullopt;
	}

	value start_generators(value captured)
	{
		for (auto& [name, item] : captured.fields)
			if (name == "flowLcg" && item.items.size() == 2)
				item.items[1] = value::number(0);
		return captured;
	}

	std::optional<std::string> difference(const value& left, const value& right, const std::string& path)
	{
		if (left.kind != right.kind)
			return path;
		if (const auto possible = possible_values(left, right, path))
			return *possible ? std::nullopt : std::optional(path);
		if (left.kind == json_kind::array)
		{
			if (left.items.size() != right.items.size())
				return path;
			for (std::size_t index = 0; index < left.items.size(); ++index)
				if (auto found = difference(left.items[index], right.items[index], path + '.' + std::to_string(index)))
					return found;
			return std::nullopt;
		}
		if (left.kind == json_kind::object)
		{
			if (left.fields.size() != right.fields.size())
				return path;
			for (const auto& [key, item] : left.fields)
			{
				if (key.find('.') != std::string::npos)
					return path;
				const auto field = path.empty() ? key : path + '.' + key;
				const auto* other = right.find(key);
				if (!other)
					return field;
				if (auto found = difference(item, *other, field))
					return found;
			}
			return std::nullopt;
		}
		return left.text == right.text && left.truth == right.truth ? std::nullopt : std::optional(path);
	}

	reading refused(std::string_view part)
	{
		return {{}, refused_field("spectator_paired_start_invalid", part)};
	}

	reading read(const value& pair, const value& selected,
		std::uint32_t game, std::uint32_t boundary, std::uint32_t segment, std::uint32_t first, std::string_view emulator)
	{
		if (!exact_fields(&pair, {"schema", "source", "captures", "proof"}))
			return refused("pairedStart");
		if (!is(pair.find("schema"), "pbd-paired-game-start-1"))
			return refused("schema");
		if (!is(pair.find("source"), "left"))
			return refused("source");
		const auto& captures = *pair.find("captures");
		if (!exact_fields(&captures, {"left", "right"}))
			return refused("captures");
		// A Windows and a Linux player run two emulator files of one build family, which their match required of both. The
		// start then names the family of each side. Without names, both sides are the same file.
		const std::array families{captures.find("left")->find("buildFamily"), captures.find("right")->find("buildFamily")};
		const bool named = families[0] || families[1];
		if (named)
		{
			if (!hash_text(families[0]) || !hash_text(families[1]))
				return refused("buildFamily");
			if (families[0]->text != families[1]->text)
				return {{}, "spectator_paired_start_build_family"};
		}
		std::array<value, 2> envelopes;
		for (const std::size_t side : {0u, 1u})
		{
			const std::string name = side ? "right" : "left";
			const auto& capture = *captures.find(name);
			if (named ? !exact_fields(&capture, {"generation", "envelope", "envelopeIdentity", "buildFamily"}) :
						!exact_fields(&capture, {"generation", "envelope", "envelopeIdentity"}))
				return refused(name);
			// The right side's own file is any other of the family; the recording is the left side's.
			const auto file = named && side ? std::nullopt : std::optional(emulator);
			if (const auto broken = read_capture(capture, game, boundary, file, envelopes[side]))
				return refused(name + '.' + *broken);
			if (!side)
				if (const auto found = difference(*envelopes[side].find("capsule"), selected, "selected"))
					return refused(*found);
			if (!leave_out_placements(envelopes[side]))
				return refused(name + ".envelope.capsule.placements");
		}
		// The builds agree by now: only their files may differ.
		set_emulator(envelopes[1], emulator);
		if (const auto found = difference(envelopes[0], envelopes[1]))
			return refused(*found);
		std::array<std::uint8_t, pbd::lobby_set::sync_record_bytes> facts{};
		if (const auto broken = read_first_facts(*pair.find("proof"), boundary, segment, first, facts))
			return refused(*broken);
		return {facts, {}};
	}
} // namespace pbd::paired_start
