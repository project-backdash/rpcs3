#include "Emu/PBD/core/practice/pbd_practice_presentation.h"

#include "Emu/PBD/core/session/pbd_session_mode.h"

namespace pbd::practice
{
	namespace
	{
		std::string panel_number(const std::optional<std::uint32_t>& field)
		{
			return field ? std::to_string(*field) : std::string(unknown_value);
		}

		constexpr float panel_height(std::size_t lines, float pitch = panel_pitch) noexcept
		{
			return pitch * static_cast<float>(lines) + 2.f * panel_inset;
		}
	} // namespace

	fight_displays shown_displays(const snapshot& view) noexcept
	{
		const auto& chosen = view.displays;
		if (!chosen.training_overlay)
			return {};
		return {{chosen.p1_history, chosen.p2_history}, chosen.attack_info, chosen.frame_data, chosen.control_hints, chosen.movement_streaks};
	}

	shared_state& state()
	{
		static shared_state value;
		return value;
	}

	void publish(const snapshot& value)
	{
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		shared.current = value;
		punish::replacing.store(value.active && value.hud_visible && value.fight_live && !value.native_menu &&
									value.dummy != dummy_state::recording && value.dummy != dummy_state::ready && shown_displays(value).frame_data &&
									punish::font_ready.load(std::memory_order_acquire),
			std::memory_order_release);
	}

	snapshot load()
	{
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		return shared.current;
	}

	menu_state open_menu()
	{
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		return {shared.current.active && shared.current.native_menu, shared.current.menu_generation};
	}

	bool requested() noexcept
	{
		return pbd::session_mode::practice_rewind();
	}

	void history_tracker::reset() noexcept
	{
		m_inputs = {};
		m_boundary.reset();
	}

	bool history_tracker::sample(std::uint64_t boundary, const std::array<std::uint16_t, 2>& masks, bool advancing) noexcept
	{
		if (!advancing || (m_boundary && boundary <= *m_boundary))
			return false;
		m_boundary = boundary;
		for (std::size_t port = 0; port < m_inputs.size(); port++)
		{
			auto& list = m_inputs[port];
			const command next{static_cast<std::uint16_t>(masks[port] & gameplay_mask), 1};
			if (list.count && list.rows[0].mask == next.mask)
			{
				if (list.rows[0].frames != 0xffffffffu)
					list.rows[0].frames++;
				continue;
			}
			const auto count = (std::min)(list.count, static_cast<std::uint32_t>(history_size - 1));
			for (std::uint32_t row = count; row > 0; row--)
				list.rows[row] = list.rows[row - 1];
			list.rows[0] = next;
			list.count = (std::min)(list.count + 1, static_cast<std::uint32_t>(history_size));
		}
		return true;
	}

	std::array<panel_line, attack_info_lines> attack_info_text(const feedback& value)
	{
		const std::string outcome = value.outcome == contact::hit ? "Hit" : value.outcome == contact::block ? "Block" :
		                                                                                                      std::string(unknown_value);
		return {{
			{"Session Damage", panel_number(value.total_damage)},
			{"Combo Damage", panel_number(value.combo_damage)},
			{"Hit Properties", value.hit_level.empty() ? std::string(unknown_value) : std::string(value.hit_level), 0, 0, "Hit Level"},
			{"Damage", panel_number(value.damage)},
			{"Hits", panel_number(value.hits)},
			{"Hit / Block", outcome},
		}};
	}

	panel_layout place_panels(std::size_t side, bool history_shown, bool attack_info, bool frame_data, float bottom,
		display_shape::shape picture) noexcept
	{
		panel_layout out;
		if (picture == display_shape::shape::standard)
		{
			const auto stand = [&](std::size_t lines)
			{
				const float h = panel_height(lines, stacked_pitch);
				const panel_rect left{stacked_x, bottom - h, panel_width, h};
				bottom -= h + stacked_gap;
				return side ? mirrored(left) : left;
			};
			if (frame_data)
				out.frame_data = stand(frame_data_lines);
			if (attack_info)
				out.attack_info = stand(attack_info_lines);
			return out;
		}
		float x = history_shown ? history_column.x + history_column.w + 22.f : 56.f;
		const auto place = [&](std::size_t lines)
		{
			const float h = panel_height(lines);
			const panel_rect left{x, bottom - h, panel_width, h};
			x += panel_width + panel_gap;
			return side ? mirrored(left) : left;
		};
		if (attack_info)
			out.attack_info = place(attack_info_lines);
		if (frame_data)
			out.frame_data = place(frame_data_lines);
		return out;
	}

	panel_rect panel_line_rect(const panel_rect& panel, std::size_t line, std::size_t lines) noexcept
	{
		const float pitch = (panel.h - 2.f * panel_inset) / static_cast<float>(lines);
		return {panel.x, panel.y + panel_inset + pitch * static_cast<float>(line), panel.w, pitch};
	}

	std::array<panel_line, frame_data_lines> frame_data_text(const feedback& value)
	{
		const auto advantage = value.on_block ? value.on_block : value.on_hit ? value.on_hit :
		                                                                        value.on_whiff;
		std::string shown = !value.advantage_text.empty() ? value.advantage_text :
		                    advantage                     ? (*advantage > 0 ? "+" : "") + std::to_string(*advantage) :
		                    !value.result_label.empty()   ? std::string(value.result_label) :
		                                                    std::string(unknown_value);
		return {{
			{"Startup", value.startup ? std::to_string(*value.startup) : std::string(unknown_value)},
			{"Frame Advantage", std::move(shown), value.advantage_marked_at, value.advantage_marked_size, "Advantage", true},
		}};
	}
} // namespace pbd::practice
