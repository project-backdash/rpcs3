#include "Emu/PBD/core/replay/pbd_replay_carry_codec.h"

#include "Emu/PBD/core/replay/pbd_replay_projection.h"
#include "Emu/PBD/core/util/pbd_json.h"

namespace pbd::replay_carry
{
	namespace codec
	{
		namespace
		{
			using vector_bits = std::array<std::uint32_t, 3>;

			vs_match_history read_history(const json& node)
			{
				return {integer(field(node, "completedGames")), numbers<std::array<std::uint16_t, 2>>(field(node, "wins"))};
			}
			json write_history(const vs_match_history& saved)
			{
				return json::object({{"completedGames", json::number(saved.completed_games)}, {"wins", write_numbers(saved.wins)}});
			}

			previous_game_flow read_flow(const json& node)
			{
				previous_game_flow saved;
				const auto& words = array(field(node, "words"), saved.words.size());
				for (std::size_t i = 0; i < saved.words.size(); ++i)
					saved.words[i] = integer(words[i]);
				if (!saved.in_range())
					throw decode_error::invalid_integer;
				return saved;
			}
			json write_flow(const previous_game_flow& saved)
			{
				return json::object({{"words", write_numbers(saved.words)}});
			}

			// A block of the game's memory, kept as it was read.
			template <typename T>
			T read_block(const json& node)
			{
				if (node.fields.size() != 2)
					throw decode_error::wrong_shape;
				return {hex_bytes<std::tuple_size_v<decltype(T::bytes)>>(field(node, "bytesHex"))};
			}
			template <typename T>
			json write_block(const T& saved)
			{
				return json::object({{"bytesHex", json::string(pbd::json::lower_hex(saved.bytes))}});
			}

			stage_camera read_camera(const json& node)
			{
				if (node.fields.size() != 4)
					throw decode_error::wrong_shape;
				const stage_camera saved{hex_bytes<replay_memory::camera_block_bytes>(field(node, "bytesHex")),
					integer(field(node, "koCameraVariant")), integer(field(node, "fadeWord"))};
				if (!saved.in_range())
					throw decode_error::invalid_integer;
				return saved;
			}
			json write_camera(const stage_camera& saved)
			{
				return json::object({{"bytesHex", json::string(pbd::json::lower_hex(saved.bytes))},
					{"koCameraVariant", json::number(saved.ko_variant)}, {"fadeWord", json::number(saved.fade_word)}});
			}

			stage_projection read_projection(const json& node)
			{
				if (node.fields.size() != 2)
					throw decode_error::wrong_shape;
				const auto bits = integer(field(node, "distanceF32Bits"));
				if (!valid_projection_distance(bits))
					throw decode_error::invalid_integer;
				return {bits};
			}
			json write_projection(const stage_projection& saved)
			{
				return json::object({{"distanceF32Bits", json::number(saved.distance_bits)}});
			}

			background_characters read_background(const json& node)
			{
				if (node.fields.size() != 3)
					throw decode_error::wrong_shape;
				const auto count = integer(field(node, "count"), replay_memory::background_limit);
				background_characters saved;
				for (const auto& item : array(field(node, "characters"), count))
				{
					if (item.kind != pbd::json::json_kind::object || item.fields.size() != 3)
						throw decode_error::wrong_shape;
					background_character value;
					value.kind = integer(field(item, "kind"));
					value.quiet = integer(field(item, "quiet"));
					read_numbers(field(item, "words"), value.words);
					saved.characters.push_back(value);
				}
				return saved;
			}
			json write_background(const background_characters& saved)
			{
				std::vector<json> characters;
				for (const auto& value : saved.characters)
					characters.push_back(json::object({{"kind", json::number(value.kind)}, {"words", write_numbers(value.words)},
						{"quiet", json::number(value.quiet)}}));
				const auto count = json::number(characters.size());
				return json::object({{"count", count}, {"characters", json::array(std::move(characters))}});
			}

			std::uint8_t read_derived_flag(const json& node)
			{
				return numbers<std::uint8_t>(field(node, "value"));
			}
			json write_derived_flag(const std::uint8_t& saved)
			{
				return json::object({{"value", json::number(saved)}});
			}

			actor_reaction_cursor read_cursor(const json& node)
			{
				using replay_resource::section_kind;
				actor_reaction_cursor out;
				const auto& ports = array(field(node, "ports"), 2);
				for (std::size_t side = 0; side < ports.size(); ++side)
				{
					const auto& port = ports[side];
					auto& ref = out.ports[side];
					// Every port has exactly the fields of its kind, so no extra word, such as an address, rides along.
					if (pbd::json::is(port.find("kind"), "none"))
					{
						if (port.fields.size() != 1)
							throw decode_error::invalid_reference;
						continue;
					}
					if (pbd::json::is(port.find("kind"), "bankOffset"))
					{
						const auto offset = bank_offset(port, replay_bank_offset::cursor_alignment);
						ref = {section_kind::bank_offset, 0, offset.byte_offset, offset.bank_style, offset.base};
						continue;
					}
					if (pbd::json::is(port.find("kind"), "records80"))
						ref.kind = section_kind::records80;
					else if (pbd::json::is(port.find("kind"), "samples16"))
						ref.kind = section_kind::samples16;
					else
						throw decode_error::invalid_reference;
					if (port.fields.size() != 4)
						throw decode_error::invalid_reference;
					ref.index = integer(field(port, "index"));
					ref.byte_offset = integer(field(port, "byteOffset"), ref.kind == section_kind::records80 ? 0x4f : 0);
					ref.bank_style = numbers<std::uint16_t>(field(port, "bankStyle"));
					if (ref.byte_offset & 1)
						throw decode_error::invalid_reference;
				}
				return out;
			}
			json write_cursor(const actor_reaction_cursor& saved)
			{
				std::vector<json> ports;
				for (const auto& ref : saved.ports)
				{
					if (ref.kind == replay_resource::section_kind::none)
						ports.push_back(json::object({{"kind", json::string("none")}}));
					else if (ref.kind == replay_resource::section_kind::bank_offset)
						ports.push_back(encode_bank_offset("kind", "bankOffset", {ref.base, ref.byte_offset, ref.bank_style}));
					else
						ports.push_back(json::object({{"kind", json::string(std::string(replay_resource::name(ref.kind)))},
							{"index", json::number(ref.index)}, {"byteOffset", json::number(ref.byte_offset)},
							{"bankStyle", json::number(ref.bank_style)}}));
				}
				return json::object({{"ports", json::array(std::move(ports))}});
			}

			actor_reaction_conditions read_conditions(const json& node)
			{
				return {conditions(field(node, "command11e")), conditions(field(node, "command22"))};
			}
			json write_conditions(const actor_reaction_conditions& saved)
			{
				return json::object({{"command11e", write_numbers(saved.command_11e)}, {"command22", write_numbers(saved.command_22)}});
			}

			actor_bone_segments read_bones(const json& node)
			{
				actor_bone_segments out;
				const auto& ports = array(field(node, "ports"), 2);
				for (std::size_t side = 0; side < ports.size(); ++side)
				{
					const auto& segments = array(ports[side], 4);
					for (std::size_t index = 0; index < segments.size(); ++index)
						out.ports[side][index] = {numbers<vector_bits>(field(segments[index], "startF32Bits")),
							numbers<vector_bits>(field(segments[index], "endF32Bits"))};
				}
				return out;
			}
			json write_bones(const actor_bone_segments& saved)
			{
				std::vector<json> ports;
				for (const auto& port : saved.ports)
				{
					std::vector<json> segments;
					for (const auto& segment : port)
						segments.push_back(json::object({{"startF32Bits", write_numbers(segment.start_bits)},
							{"endF32Bits", write_numbers(segment.end_bits)}}));
					ports.push_back(json::array(std::move(segments)));
				}
				return json::object({{"ports", json::array(std::move(ports))}});
			}

			actor_reaction_result read_reaction_result(const json& node)
			{
				actor_reaction_result out;
				const auto& ports = array(field(node, "ports"), 2);
				for (std::size_t side = 0; side < ports.size(); ++side)
				{
					const auto& port = ports[side];
					auto& ref = out.ports[side];
					if (pbd::json::is(port.find("origin"), "none"))
					{
						if (port.fields.size() != 1)
							throw decode_error::invalid_reference;
						continue;
					}
					if (pbd::json::is(port.find("origin"), "bankOffset"))
					{
						const auto offset = bank_offset(port, replay_bank_offset::result_alignment);
						ref = {result_kind::bank_offset, offset.byte_offset, offset.bank_style, offset.base};
						continue;
					}
					if (pbd::json::is(port.find("origin"), "commandGroup"))
						ref.kind = result_kind::command_group;
					else if (pbd::json::is(port.find("origin"), "recordEntry"))
						ref.kind = result_kind::record_entry;
					else if (pbd::json::is(port.find("origin"), "dataPrefix"))
						ref.kind = result_kind::data_prefix;
					else
						throw decode_error::invalid_reference;
					if (port.fields.size() != 3)
						throw decode_error::invalid_reference;
					const bool prefix = ref.kind == result_kind::data_prefix;
					ref.index = integer(field(port, prefix ? "byteOffset" : "index"));
					if (prefix && (ref.index & 3))
						throw decode_error::invalid_reference;
					ref.bank_style = numbers<std::uint16_t>(field(port, "bankStyle"));
				}
				return out;
			}
			json write_reaction_result(const actor_reaction_result& saved)
			{
				std::vector<json> ports;
				for (const auto& ref : saved.ports)
				{
					if (ref.kind == result_kind::none)
						ports.push_back(json::object({{"origin", json::string("none")}}));
					else if (ref.kind == result_kind::bank_offset)
						ports.push_back(encode_bank_offset("origin", "bankOffset", {ref.base, ref.index, ref.bank_style}));
					else
						ports.push_back(
							json::object({{"origin", json::string(std::string(name(ref.kind)))},
								{ref.kind == result_kind::data_prefix ? "byteOffset" : "index", json::number(ref.index)},
								{"bankStyle", json::number(ref.bank_style)}}));
				}
				return json::object({{"ports", json::array(std::move(ports))}});
			}

			actor_hit_contacts read_contacts(const json& node)
			{
				actor_hit_contacts out;
				const auto& ports = array(field(node, "ports"), 2);
				for (std::size_t side = 0; side < ports.size(); ++side)
				{
					const auto& entries = array(ports[side], 2);
					for (std::size_t index = 0; index < entries.size(); ++index)
					{
						const auto& entry = entries[index];
						if (entry.kind != pbd::json::json_kind::object || entry.fields.size() != 3)
							throw decode_error::wrong_shape;
						out.ports[side][index] = {numbers<vector_bits>(field(entry, "endF32Bits")),
							numbers<vector_bits>(field(entry, "deltaF32Bits")),
							static_cast<std::uint16_t>(integer(field(entry, "sphereIndex"), 13))};
					}
				}
				return out;
			}
			json write_contacts(const actor_hit_contacts& saved)
			{
				std::vector<json> ports;
				for (const auto& port : saved.ports)
				{
					std::vector<json> entries;
					for (const auto& contact : port)
						entries.push_back(json::object({{"endF32Bits", write_numbers(contact.end_bits)},
							{"deltaF32Bits", write_numbers(contact.delta_bits)}, {"sphereIndex", json::number(contact.sphere_index)}}));
					ports.push_back(json::array(std::move(entries)));
				}
				return json::object({{"ports", json::array(std::move(ports))}});
			}

			actor_segment_deltas read_deltas(const json& node)
			{
				actor_segment_deltas out;
				const auto& ports = array(field(node, "ports"), 2);
				for (std::size_t side = 0; side < ports.size(); ++side)
				{
					const auto& port = ports[side];
					if (port.kind != pbd::json::json_kind::object || port.fields.size() != 2)
						throw decode_error::wrong_shape;
					out.ports[side] = {numbers<vector_bits>(field(port, "ownF32Bits")), numbers<vector_bits>(field(port, "copiedF32Bits"))};
				}
				return out;
			}
			json write_deltas(const actor_segment_deltas& saved)
			{
				std::vector<json> ports;
				for (const auto& port : saved.ports)
					ports.push_back(json::object({{"ownF32Bits", write_numbers(port.own_bits)}, {"copiedF32Bits", write_numbers(port.copied_bits)}}));
				return json::object({{"ports", json::array(std::move(ports))}});
			}

			// Every field a game start may hold, in the order a file has them: its name and schema, its place in game_values, and
			// how its contents are written and read. A recording keeps these names, schemas and forms for good; a changed form is a
			// new schema beside the old one.
			template <typename Each>
			void for_each_field(Each&& each)
			{
				// For a value that is one array of numbers, kept under `key`.
				const auto array_of = [&each]<typename T, typename Numbers>(
										  field_spec spec, std::optional<T> game_values::* place, Numbers T::* bits, const char* key)
				{
					const auto write = [=](const T& saved)
					{
						return json::object({{key, write_numbers(saved.*bits)}});
					};
					const auto read = [=](const json& node)
					{
						T out;
						read_numbers(field(node, key), out.*bits);
						return out;
					};
					each(spec, place, write, read);
				};
				each({"vsMatchHistory", "dr-vs-match-history-draft-1"}, &game_values::history, write_history, read_history);
				each({"previousGameFlow", "pbd-previous-game-flow-1"}, &game_values::flow, write_flow, read_flow);
				each({"actorRecords", "pbd-actor-records-1"}, &game_values::records, write_block<actor_records>, read_block<actor_records>);
				// These four are optional at every game, unlike carried_fields: a file without them plays as it did before they existed.
				each({"stageCamera", "pbd-stage-camera-1"}, &game_values::camera, write_camera, read_camera);
				each({"stageProjection", "pbd-stage-projection-1"}, &game_values::projection, write_projection, read_projection);
				each({"effectController", "pbd-effect-controller-1"}, &game_values::effects, write_block<effect_controller>, read_block<effect_controller>);
				each({"backgroundCharacters", "pbd-background-characters-1"}, &game_values::background, write_background, read_background);
				array_of({"actorPlanarTerms", "dr-actor-planar-terms-draft-1"}, &game_values::planar, &actor_planar_terms::bits, "s32Bits");
				each({"descriptorDerivedFlag", "dr-descriptor-derived-flag-draft-1"}, &game_values::descriptor_derived_flag, write_derived_flag,
					read_derived_flag);
				array_of({"actorTransformSum", "dr-actor-transform-sum-draft-1"}, &game_values::transform_sum, &actor_transform_sum::bits, "f32Bits");
				array_of({"actorDescriptorCode", "dr-actor-descriptor-code-draft-1"}, &game_values::descriptor_code, &actor_descriptor_code::codes, "codes");
				array_of({"actorDescriptorDeltas", "dr-actor-descriptor-deltas-draft-1"}, &game_values::descriptor_deltas, &actor_descriptor_deltas::bits,
					"s16Bits");
				each({"actorReactionCursor", "dr-actor-reaction-cursor-draft-1"}, &game_values::reaction_cursor, write_cursor, read_cursor);
				array_of({"actorMotionStep", "dr-actor-motion-step-draft-1"}, &game_values::motion_step, &actor_motion_step::bits, "f32Bits");
				array_of(
					{"actorLastReactionCode", "pbd-actor-last-reaction-code-1"}, &game_values::last_reaction_code, &actor_last_reaction_code::codes, "codes");
				each({"actorReactionConditions", "pbd-actor-reaction-conditions-1"}, &game_values::reaction_conditions, write_conditions, read_conditions);
				each({"actorBoneSegments", "pbd-actor-bone-segments-1"}, &game_values::bone_segments, write_bones, read_bones);
				each({"actorReactionResult", "pbd-actor-reaction-result-1"}, &game_values::reaction_result, write_reaction_result, read_reaction_result);
				each({"actorHitContacts", "pbd-actor-hit-contacts-1"}, &game_values::hit_contacts, write_contacts, read_contacts);
				each({"actorSegmentDeltas", "pbd-actor-segment-deltas-1"}, &game_values::segment_deltas, write_deltas, read_deltas);
				array_of({"actorPriorLife", "pbd-actor-prior-life-1"}, &game_values::prior_life, &actor_scalar_bits::bits, "fixed16Bits");
				array_of({"actorReactionScalar", "pbd-actor-reaction-scalar-1"}, &game_values::reaction_scalar, &actor_scalar_bits::bits, "f32Bits");
				array_of({"actorPreviousBlendWeight", "pbd-actor-previous-blend-weight-1"}, &game_values::previous_blend_weight, &actor_scalar_bits::bits,
					"f32Bits");
			}
		} // namespace
	} // namespace codec

	decode_result decode_game_values(const json& root)
	{
		try
		{
			if (root.kind != pbd::json::json_kind::object)
				throw decode_error::wrong_shape;
			game_values out;
			codec::for_each_field([&](codec::field_spec spec, auto place, const auto&, const auto& read)
				{
					const auto* saved = root.find(spec.name);
					if (!saved)
						return;
					if (saved->kind != pbd::json::json_kind::object || !pbd::json::is(saved->find("schema"), spec.schema))
						throw decode_error::wrong_schema;
					out.*place = read(*saved);
				});
			return {std::move(out), decode_error::none};
		}
		catch (decode_error error)
		{
			return {{}, error};
		}
	}

	json encode_game_values(const game_values& saved)
	{
		json out = json::object();
		codec::for_each_field([&](codec::field_spec spec, auto place, const auto& write, const auto&)
			{
				const auto& value = saved.*place;
				if (!value)
					return;
				// A first game plays without these; a value the reader refuses would cost the whole recording.
				if constexpr (requires { value->in_range(); })
					if (!value->in_range())
						return;
				json contents = write(*value);
				contents.fields.emplace_back("schema", json::string(spec.schema));
				out.fields.emplace_back(spec.name, std::move(contents));
			});
		return out;
	}
} // namespace pbd::replay_carry
