#include "Emu/PBD/core/display/pbd_clip_buffer.h"

namespace pbd::clips
{
	void buffer::clear()
	{
		m_packets.clear();
		m_bytes = 0;
	}

	void buffer::push(packet_ptr value)
	{
		m_bytes += value->bytes.size();
		m_packets.push_back(std::move(value));
		const auto oldest = m_packets.back()->time_us - m_span_us - 1'000'000;
		while (!m_packets.empty() && (m_packets.front()->time_us < oldest || m_bytes > byte_limit))
		{
			m_bytes -= m_packets.front()->bytes.size();
			m_packets.pop_front();
		}
	}

	std::vector<packet_ptr> buffer::snapshot() const
	{
		if (m_packets.empty())
			return {};
		const auto cut = m_packets.back()->time_us - m_span_us;
		std::int64_t start = -1;
		for (const auto& value : m_packets)
			if (!value->audio && value->keyframe)
			{
				if (start < 0 || value->time_us <= cut)
					start = value->time_us;
				if (value->time_us > cut)
					break;
			}
		if (start < 0)
			return {};
		std::vector<packet_ptr> result;
		for (const auto& value : m_packets)
			if (value->time_us >= start)
				result.push_back(value);
		std::stable_sort(result.begin(), result.end(), [](const auto& a, const auto& b)
			{
				if (a->time_us != b->time_us)
					return a->time_us < b->time_us;
				return a->audio < b->audio;
			});
		return result;
	}

	std::string file_label(std::string_view text)
	{
		constexpr std::size_t limit = 80;
		std::string out;
		for (const char c : text)
		{
			const bool kept = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.';
			if (kept && (c != '.' || !out.empty()))
				out += c;
			else if (!out.empty() && out.back() != ' ')
				out += ' ';
			if (out.size() >= limit)
				break;
		}
		while (!out.empty() && (out.back() == ' ' || out.back() == '.'))
			out.pop_back();
		return out;
	}
} // namespace pbd::clips
