#pragma once

#include "Emu/PBD/core/input/pbd_input_command_model.h"

namespace pbd
{
	class input_command_parser : public input_command_model
	{
		// A stored format header: external command writers send these exact bytes.
		static constexpr std::string_view header = "DR2026-LIVE-CMD 1";

		const std::string& m_run_id;
		u32 m_seq;
		command& output;
		command cmd;
		std::string& error;
		bool have_run = false, have_seq = false;

		static std::vector<std::string> command_lines(const std::string& text);
		static bool number(const std::vector<std::string>& w, usz k, u64 max, u64& out);
		bool acknowledgement(const std::vector<std::string>& w);
		bool field(const std::vector<std::string>& w, usz i);

	public:
		input_command_parser(const std::string& run_id, u32 seq, command& destination, std::string& reason)
			: m_run_id(run_id), m_seq(seq), output(destination), error(reason)
		{
		}

		bool parse(const std::string& text);
	};
} // namespace pbd
