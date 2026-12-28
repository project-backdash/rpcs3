#pragma once

// A bounded reader for the JSON files the launcher and emulator exchange: byte, node, depth and string budgets,
// validated UTF-8, no duplicate keys, numbers kept as text.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pbd::json
{
	inline constexpr std::size_t max_file_bytes = 262144;
	inline constexpr std::size_t max_json_nodes = 8192;
	inline constexpr std::size_t max_json_depth = 16;
	// Each key is compared with the ones before it, so an object of any size would let a small file hold the reader for hours.
	inline constexpr std::size_t max_object_fields = 1024;
	inline constexpr std::uint64_t max_safe_integer = 9007199254740991ull;

	template <typename T>
	struct result
	{
		std::optional<T> value;
		std::string error;
	};

	// The error of a reader whose file has many fields: its refusal, then the first field that broke a rule.
	std::string refused_field(std::string_view refusal, std::string_view field);

	enum class json_kind
	{
		null,
		boolean,
		number,
		string,
		array,
		object
	};

	struct json_value
	{
		json_kind kind = json_kind::null;
		bool truth = false;
		std::string text;
		std::vector<json_value> items;
		std::vector<std::pair<std::string, json_value>> fields;

		static json_value string(std::string value);
		static json_value number(std::uint64_t value);
		static json_value boolean(bool value);
		static json_value object(std::vector<std::pair<std::string, json_value>> value = {});
		static json_value array(std::vector<json_value> value = {});
		const json_value* find(std::string_view key) const;
	};

	bool valid_utf8(std::string_view text);
	void append_utf8(std::string& text, std::uint32_t cp);

	class json_parser
	{
		std::string_view source;
		std::size_t pos = 0;
		std::size_t nodes = 0;
		std::size_t node_budget = max_json_nodes;
		std::size_t byte_budget = max_file_bytes;
		std::size_t string_budget = 4096;
		std::string failure;

		bool bad(std::string code);
		void white();
		bool take(char c);
		bool hex4(std::uint32_t& cp);
		bool string(std::string& out, std::size_t limit);
		bool number(json_value& out);
		bool node(json_value& out, std::size_t depth);

	public:
		explicit json_parser(std::string_view value, std::size_t limit = max_json_nodes, std::size_t bytes = max_file_bytes,
			std::size_t strings = 4096)
			: source(value), node_budget(limit), byte_budget(std::min(bytes, max_file_bytes * 64)),
			  string_budget(std::min(strings, byte_budget)) {}
		result<json_value> parse();
	};

	bool plain_text(const json_value* value, std::size_t min, std::size_t max);
	bool identifier(const json_value* value);
	// Every required name once, each optional name at most once, and nothing else: a repeated or unknown key changes the count.
	bool exact_fields(const json_value* value, std::initializer_list<std::string_view> names, std::initializer_list<std::string_view> optional = {});
	bool is(const json_value* value, std::string_view expected);
	bool number(const json_value* value, std::uint64_t min, std::uint64_t max, std::uint64_t& out);
	bool number32(const json_value* value, std::uint32_t min, std::uint32_t max, std::uint32_t& out);
	bool boolean(const json_value* value, bool& out);
	std::string serialize(const json_value& value);
	// Whether json_parser with these budgets takes the text serialize() makes of `value`, without making and reading it.
	// Every number came from json_value::number or from the reader, so its text is one.
	bool reads_back(const json_value& value, std::size_t& nodes, std::size_t strings = 4096, std::size_t depth = 0);
	result<std::string> read_text(const std::filesystem::path& file, std::size_t limit = max_file_bytes);
} // namespace pbd::json
