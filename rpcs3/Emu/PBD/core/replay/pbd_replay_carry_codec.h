#pragma once

#include "Emu/PBD/core/replay/pbd_replay_carry_types.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace pbd::replay_carry
{
	using json = pbd::json::json_value;
	enum class decode_error
	{
		none,
		wrong_schema,
		wrong_shape,
		invalid_integer,
		invalid_reference
	};
	struct decode_result
	{
		std::optional<game_values> value;
		decode_error error = decode_error::none;
	};
	// What a game start carries from the game before it. Each field may be absent from older recordings, and a later
	// game without all of them cannot be played exactly.
	inline constexpr std::array<std::string_view, 18> carried_fields{"actorPlanarTerms", "descriptorDerivedFlag",
		"actorTransformSum", "actorDescriptorCode", "actorDescriptorDeltas", "actorReactionCursor", "actorMotionStep",
		"actorLastReactionCode", "actorReactionConditions", "actorBoneSegments", "actorReactionResult",
		"actorHitContacts", "actorSegmentDeltas", "actorPriorLife", "actorReactionScalar", "actorPreviousBlendWeight",
		"previousGameFlow", "actorRecords"};
	namespace codec
	{
		struct field_spec
		{
			const char* name;
			const char* schema;
		};
		inline const json& field(const json& node, std::string_view name)
		{
			const auto* found = node.find(name);
			if (!found)
				throw decode_error::wrong_shape;
			return *found;
		}
		inline std::uint32_t integer(const json& node, std::uint32_t maximum = UINT32_MAX)
		{
			std::uint32_t value = 0;
			if (!pbd::json::number32(&node, 0, maximum, value))
				throw decode_error::invalid_integer;
			return value;
		}
		inline const std::vector<json>& array(const json& node, std::size_t size)
		{
			if (node.kind != pbd::json::json_kind::array || node.items.size() != size)
				throw decode_error::wrong_shape;
			return node.items;
		}
		// A number, or an array of them of any depth: the form in the file is the form of T, and each number must fit its type.
		template <typename T>
		void read_numbers(const json& node, T& out)
		{
			if constexpr (std::is_integral_v<T>)
				out = static_cast<T>(integer(node, std::numeric_limits<T>::max()));
			else
			{
				const auto& items = array(node, out.size());
				for (std::size_t i = 0; i < out.size(); ++i)
					read_numbers(items[i], out[i]);
			}
		}
		template <typename T>
		T numbers(const json& node)
		{
			T out{};
			read_numbers(node, out);
			return out;
		}
		template <typename T>
		json write_numbers(const T& value)
		{
			if constexpr (std::is_integral_v<T>)
				return json::number(value);
			else
			{
				std::vector<json> items;
				for (const auto& item : value)
					items.push_back(write_numbers(item));
				return json::array(std::move(items));
			}
		}
		// N bytes in the form of the capsule's other byte fields (pbd_json.h parse_lower_hex): any other spelling of the
		// same bytes is refused, so a file has one reading.
		template <std::size_t N>
		std::array<std::uint8_t, N> hex_bytes(const json& node)
		{
			std::array<std::uint8_t, N> out{};
			if (node.kind != pbd::json::json_kind::string || !pbd::json::parse_lower_hex(node.text, out))
				throw decode_error::wrong_shape;
			return out;
		}
		inline std::array<std::uint8_t, 2> conditions(const json& node)
		{
			const auto& items = array(node, 2);
			return {static_cast<std::uint8_t>(integer(items[0], 1)), static_cast<std::uint8_t>(integer(items[1], 1))};
		}
		// {base, byteOffset, bankStyle} of a bankOffset port; the port has exactly these fields beside its kind or origin.
		inline replay_bank_offset::reference bank_offset(const json& port, std::uint32_t alignment)
		{
			const auto* name = port.find("base");
			const auto base = name && name->kind == pbd::json::json_kind::string ?
			                      replay_bank_offset::parse_base(name->text) :
			                      std::nullopt;
			if (!base || port.fields.size() != 4)
				throw decode_error::invalid_reference;
			const replay_bank_offset::reference ref{*base, integer(field(port, "byteOffset")),
				static_cast<std::uint16_t>(integer(field(port, "bankStyle"), 0xffff))};
			if (!replay_bank_offset::valid(ref, alignment))
				throw decode_error::invalid_reference;
			return ref;
		}
		inline json encode_bank_offset(const char* tag, const char* kind, replay_bank_offset::reference ref)
		{
			return json::object({{tag, json::string(kind)},
				{"base", json::string(std::string(replay_bank_offset::name(ref.base)))},
				{"byteOffset", json::number(ref.byte_offset)}, {"bankStyle", json::number(ref.bank_style)}});
		}
	} // namespace codec

	// Reads the fields a game start holds; one the file leaves out stays absent.
	decode_result decode_game_values(const json& root);
	json encode_game_values(const game_values& saved);
} // namespace pbd::replay_carry
