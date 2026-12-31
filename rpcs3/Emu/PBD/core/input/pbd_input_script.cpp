#include "Emu/PBD/core/input/pbd_input_script.h"

#include "Emu/PBD/core/util/pbd_env_parse.h"

#include <algorithm>
#include <sstream>
#include <string>

namespace pbd
{
	pad_input_script pad_input_script::parse(std::string_view text)
	{
		if (text.size() > max_bytes)
			throw input_script_error{"Input tape exceeds 64 KiB"};
		std::istringstream stream{std::string(text)};
		std::string line;
		if (!std::getline(stream, line))
			throw input_script_error{"Empty input tape"};
		if (!line.empty() && line.back() == '\r')
			line.pop_back();
		if (line != header)
			throw input_script_error{"Invalid input tape header"};
		pad_input_script input_sequence;
		std::size_t count = 0;
		std::size_t line_number = 1;
		while (std::getline(stream, line))
		{
			++line_number;
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			if (line_number == 2 && line == "anchor fight")
			{
				input_sequence.m_fight_anchor = true;
				continue;
			}
			line.resize(line.find('#') == std::string::npos ? line.size() : line.find('#'));
			std::istringstream fields(line);
			std::vector<std::uint64_t> values;
			std::string field;
			while (fields >> field)
			{
				std::uint64_t value = 0;
				if (!pbd::env::parse_unsigned(std::string_view(field), value, UINT64_MAX, 10))
					throw input_script_error{"Input tape requires unsigned decimal integers"};
				values.push_back(value);
				if (values.size() > 8)
					throw input_script_error{"Too many input tape fields"};
			}
			if (values.empty())
				continue;
			if (values.size() != 8)
				throw input_script_error{"Expected port poll digital1 digital2 RX RY LX LY"};
			if (++count > max_events)
				throw input_script_error{"Too many input tape events"};
			if (values[0] > 1 || values[1] > max_poll)
				throw input_script_error{"Input tape port or poll out of range"};
			for (std::size_t i = 2; i < values.size(); ++i)
				if (values[i] > 255)
					throw input_script_error{"Input tape button/stick value exceeds 255"};
			auto& events = input_sequence.m_events[static_cast<std::size_t>(values[0])];
			if ((events.empty() && values[1] != 0) || (!events.empty() && values[1] <= events.back().poll))
				throw input_script_error{"Each port must start at poll 0 and increase strictly"};
			input_script_sample sample;
			sample.digital1 = static_cast<std::uint8_t>(values[2]);
			sample.digital2 = static_cast<std::uint8_t>(values[3]);
			for (std::size_t i = 0; i < 4; ++i)
				sample.sticks[i] = static_cast<std::uint8_t>(values[4 + i]);
			const bool completes_input = !events.empty() && !events.back().sample.neutral() && sample.neutral();
			const std::size_t completed_action = completes_input ? ++input_sequence.m_completed_actions[values[0]] : 0;
			events.push_back({values[1], sample, completed_action});
		}
		if (!count)
			throw input_script_error{"Input tape contains no events"};
		for (const auto& events : input_sequence.m_events)
			if (!events.empty() && !events.back().sample.neutral())
				throw input_script_error{"Each input tape port must end with a neutral event"};
		if (input_sequence.m_fight_anchor && !input_sequence.m_events[0].empty() && !input_sequence.m_events[1].empty())
			throw input_script_error{"A fight-anchored tape must supply exactly one port"};
		return input_sequence;
	}

	bool pad_input_script::admit_checkpoint(bool practice)
	{
		// Practice saves and verifies the first track to finish. Only port zero owns the checkpoint.
		if (practice && !supplies_only_port(0))
		{
			*this = {};
			return false;
		}
		return true;
	}

	std::optional<input_script_output> pad_input_script::next(std::uint32_t port, bool verify_release)
	{
		if (m_fight_anchor || port >= m_events.size() || m_events[port].empty() || m_finished[port])
			return std::nullopt;
		const auto& events = m_events[port];
		const auto poll = m_polls[port]++;
		auto& index = m_indices[port];
		const auto previous_index = index;
		while (index + 1 < events.size() && events[index + 1].poll <= poll)
			++index;
		// A verified save needs a neutral poll before observing the result of the last release.
		const bool settle = verify_release && events.back().completed_action;
		const bool final = poll == events.back().poll + (settle ? 1 : 0);
		m_finished[port] = final;
		// Report the prior completed action once, after its neutral wait and immediately before the next input transition.
		const auto completed_action = index != previous_index ? events[previous_index].completed_action :
		                              settle && final ? events.back().completed_action : 0;
		return input_script_output{events[index].sample, poll, final, index, completed_action, m_completed_actions[port]};
	}

	std::optional<input_script_output> pad_input_script::at_frame(std::uint32_t port, std::uint64_t frame) const
	{
		if (!m_fight_anchor || port >= m_events.size() || m_events[port].empty())
			return std::nullopt;
		const auto& events = m_events[port];
		if (frame > events.back().poll)
			return std::nullopt;
		const auto after = std::upper_bound(events.begin(), events.end(), frame,
			[](std::uint64_t at, const event& value)
			{
				return at < value.poll;
			});
		const auto index = static_cast<std::size_t>(after - events.begin() - 1);
		return input_script_output{events[index].sample, frame, frame == events.back().poll, index, 0, m_completed_actions[port]};
	}
} // namespace pbd
