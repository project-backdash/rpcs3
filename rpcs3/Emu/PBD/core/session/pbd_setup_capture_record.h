#pragma once

#include "Emu/PBD/core/session/pbd_setup_capture.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

namespace pbd::setup_capture
{
	inline pbd::json::json_value save_record(const retry_budget& attempts, std::string_view open_hle, std::string_view status)
	{
		using pbd::json::json_value;
		return json_value::object({
			{"schema", json_value::string("pbd-setup-capture-1")},
			{"status", json_value::string(std::string(status))},
			{"boundaries_tried", json_value::number(attempts.boundaries)},
			{"refusals", json_value::number(attempts.refusals)},
			{"refusals_absorbed", json_value::number(status == "admitted" ? attempts.refusals : 0)},
			{"refusal_reason", attempts.refusals ? json_value::string(std::string(reason(attempts.last_refusal))) : json_value{}},
			{"open_hle_calls", open_hle.empty() ? json_value{} : json_value::string(std::string(open_hle))},
			{"max_boundaries", json_value::number(attempts.max_boundaries)},
			{"max_ms", json_value::number(attempts.max_ms)},
		});
	}

	// The final acceptance or failure augments the existing verification object, which setup failure reports already retain.
	// Invalid input is left alone; the independent setup capture record still carries the failure.
	inline pbd::json::result<std::string> verification_with_save_record(std::string_view text, pbd::json::json_value record)
	{
		auto parsed = pbd::json::detail::json_parser(text, pbd::json::max_json_nodes, pbd::json::max_file_bytes, pbd::json::max_file_bytes).parse();
		if (!parsed.value || parsed.value->kind != pbd::json::json_kind::object)
			return {{}, "invalid_verification"};
		std::erase_if(parsed.value->fields, [](const auto& field)
			{
				return field.first == "checkpoint_save";
			});
		parsed.value->fields.emplace_back("checkpoint_save", std::move(record));
		return {pbd::json::detail::serialize(*parsed.value) + '\n', {}};
	}
} // namespace pbd::setup_capture
