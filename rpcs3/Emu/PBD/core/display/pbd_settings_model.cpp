#include "Emu/PBD/core/display/pbd_settings_model.h"

#include <algorithm>

namespace pbd::settings_menu
{
	namespace
	{
		// What each of resolution_scales draws the game at.
		constexpr std::array<std::string_view, 5> resolution_labels{"960 x 540", "1280 x 720", "1920 x 1080", "2560 x 1440", "3840 x 2160"};

		bool same_device(std::string_view a, std::string_view b) noexcept
		{
			// Endpoint IDs are GUIDs; Windows and the launcher's saved copy may differ in letter case.
			return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y)
											   {
												   const auto lower = [](char c)
												   {
													   return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
												   };
												   return lower(x) == lower(y);
											   });
		}

		std::vector<option> capped(const std::vector<option>& list)
		{
			return {list.begin(), list.begin() + static_cast<std::ptrdiff_t>(std::min(list.size(), max_options))};
		}
	} // namespace

	const std::vector<option>& online_strip_options()
	{
		static const std::vector<option> list = []
		{
			std::vector<option> out;
			for (const auto& choice : pbd::online_strip::choices)
				out.push_back({std::string(choice.name), std::string(choice.label)});
			return out;
		}();
		return list;
	}

	bool set_delay_board(model& m, const pbd::set_delay::board_view& board, bool asking) noexcept
	{
		const auto before = m.delay;
		m.delay.shown = board.available;
		m.delay.locked = board.locked;
		m.delay.floor = board.floor;
		m.delay.side = board.side;
		if (!asking)
			m.delay.value = board.target;
		return !(before == m.delay);
	}

	bool step_delay(model& m, bool forward) noexcept
	{
		if (!m.delay.shown || m.delay.locked)
			return false;
		const std::uint32_t next = forward                       ? std::min(m.delay.value + 1, pbd::set_delay::max_delay) :
		                           m.delay.value > m.delay.floor ? m.delay.value - 1 :
		                                                           m.delay.value;
		if (next == m.delay.value)
			return false;
		m.delay.value = next;
		return true;
	}

	bool note_watch_view(model& m, std::string_view view)
	{
		if (m.watch_view == view)
			return false;
		m.watch_view = std::string(view);
		return true;
	}

	bool set_clips(model& m, bool available, bool recording) noexcept
	{
		recording = available && recording;
		if (m.clips == available && m.recording == recording)
			return false;
		m.clips = available;
		m.recording = recording;
		return true;
	}

	std::vector<entry> shown_entries(const model& m)
	{
		std::vector<entry> out;
		for (std::uint32_t i = 0; i < entry_count; ++i)
			if (shows(m, static_cast<entry>(i)))
				out.push_back(static_cast<entry>(i));
		return out;
	}

	std::vector<option> options(const model& m, row r)
	{
		switch (r)
		{
		case row::online_strip: return online_strip_options();
		case row::resolution:
		{
			std::vector<option> out;
			for (std::size_t i = 0; i < resolution_scales.size(); ++i)
				out.push_back({std::to_string(resolution_scales[i]), std::string(resolution_labels[i])});
			return out;
		}
		case row::window: return {{"fullscreen", m.borderless ? "Borderless" : "Fullscreen"}, {"windowed", "Windowed"}};
		case row::combo_counter:
		case row::punish:
		case row::counter_hit:
		case row::vsync: return {{"on", "On"}, {"off", "Off"}};
		case row::audio_output: return capped(m.audio_outputs);
		case row::display: return capped(m.displays);
		case row::volume:
		case row::controls:
		case row::close: break;
		}
		return {};
	}

	std::string chosen_id(const values& v, row r)
	{
		switch (r)
		{
		case row::online_strip: return v.online_strip;
		case row::volume: return std::to_string(v.volume);
		case row::resolution: return std::to_string(v.resolution);
		case row::window: return v.fullscreen ? "fullscreen" : "windowed";
		case row::combo_counter: return v.indicators.combo ? "on" : "off";
		case row::punish: return v.indicators.punish ? "on" : "off";
		case row::counter_hit: return v.indicators.counter ? "on" : "off";
		case row::vsync: return v.vsync ? "on" : "off";
		case row::audio_output: return v.audio_output;
		case row::display: return v.display;
		case row::controls: return {};
		case row::close: break;
		}
		return {};
	}

	bool same_choice(const values& a, const values& b, row r)
	{
		return r == row::audio_output ? same_device(a.audio_output, b.audio_output) : chosen_id(a, r) == chosen_id(b, r);
	}

	std::uint32_t chosen_index(const model& m, const values& v, row r)
	{
		const auto list = options(m, r);
		const auto id = chosen_id(v, r);
		for (std::uint32_t i = 0; i < list.size(); ++i)
			if (r == row::audio_output ? same_device(list[i].id, id) : list[i].id == id)
				return i;
		return static_cast<std::uint32_t>(list.size());
	}

	void choose(model& m, row r, const option& o)
	{
		auto& v = m.current;
		switch (r)
		{
		case row::resolution:
			for (const auto scale : resolution_scales)
				if (o.id == std::to_string(scale))
					v.resolution = scale;
			break;
		case row::online_strip:
			if (pbd::online_strip::known(o.id) && v.online_strip != o.id)
			{
				v.online_strip = o.id;
				m.strip_edited = true;
			}
			break;
		case row::window: v.fullscreen = o.id == "fullscreen"; break;
		case row::combo_counter: v.indicators.combo = o.id == "on"; break;
		case row::punish: v.indicators.punish = o.id == "on"; break;
		case row::counter_hit: v.indicators.counter = o.id == "on"; break;
		case row::vsync: v.vsync = o.id == "on"; break;
		case row::audio_output: v.audio_output = o.id; break;
		case row::display: v.display = o.id; break;
		case row::volume:
		case row::controls:
		case row::close: break;
		}
	}

	bool pending(const model& m, row r)
	{
		switch (when(r))
		{
		case timing::on_close: return !same_choice(m.current, m.applied, r);
		case timing::next_session: return !same_choice(m.current, m.start, r);
		case timing::now:
		case timing::none: break;
		}
		return false;
	}
} // namespace pbd::settings_menu
