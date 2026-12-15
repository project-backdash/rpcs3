#pragma once
#include "Emu/PBD/core/util/pbd_file_host.h"

#include "Emu/PBD/core/match/pbd_spectator_local_channel.h"

namespace pbd::spectator
{
	inline void local_channel::draw_ui()
	{
		// Start preview expiry when the watcher UI can be drawn and no turn takes the preview's place, preserving the full interval
		// for messages received under a cover, before the first fight or under a turn.
		const bool turn = turn_drawn();
		if (m_ui && m_ui->new_line && !m_preview_since && ui_shown() && !turn)
			m_preview_since = std::max<u64>(1, spectator_ui::steady_ms());
		// The notice's time runs from when the game is first on screen with it, in any view.
		if (m_ui && m_ui->notice && !m_notice_since && !covered() && !m_presentation.broadcast && healthy() && !turn)
			m_notice_since = std::max<u64>(1, spectator_ui::steady_ms());
		spectator_ui::view shown;
		if (m_ui)
		{
			shown.present = true;
			shown.shown = ui_shown();
			shown.strip = spectator_ui::strip_shown(&*m_ui, covered(), healthy());
			shown.bar = m_ui->bar;
			shown.game = m_game;
			shown.first_to = m_ui->first_to;
			shown.left_score = m_presentation.left_score;
			shown.right_score = m_presentation.right_score;
			shown.left_name = m_presentation.left_name;
			shown.right_name = m_presentation.right_name;
			shown.unread = m_ui->unread;
			// The turn takes the place of the preview, which waits under it, and of the profiles, whose frames would cover its band.
			if (turn)
				shown.turn = m_ui->turn;
			else
			{
				shown.new_line = m_ui->new_line;
				shown.new_line_since_ms = m_ui->new_line ? m_preview_since : 0;
				shown.notice = m_ui->notice;
				shown.notice_since_ms = m_ui->notice ? m_notice_since : 0;
				shown.profiles = m_ui->profiles;
			}
			shown.chat = m_ui->chat;
		}
		spectator_ui::publish(m_native_generation, std::move(shown));
	}

	inline bool local_channel::write_new(const std::filesystem::path& destination, const std::filesystem::path& temporary, const std::string& text)
	{
		return pbd::file_host::publish_new(destination, temporary, text);
	}

	inline bool local_channel::publish_pad(const spectator_ui::press& press)
	{
		if (m_pad_serial >= 65536)
			return false;
		value event = value::object({{"schema", value::string("pbd-spectator-pad-1")},
			{"bindingDigest", value::string(hex(m_identity.binding))}, {"generation", value::string(std::to_string(m_identity.generation))},
			{"serial", value::number(m_pad_serial + 1)}, {"button", value::string(std::string(spectator_ui::button_name(press.which)))},
			{"chatOpen", value::boolean(press.chat_open)}, {"shown", value::boolean(ui_shown())}, {"uiRevision", value::number(m_ui ? m_ui->revision : 0)}});
		// The turn on screen when the button went down, so the launcher knows which turn the press answers.
		if (turn_drawn())
			event.fields.emplace_back("turn", value::string(m_ui->turn->id));
		const auto text = pbd::set_channel::detail::serialize(event) + '\n';
		if (!write_new(m_directory / ("spectator-pad-" + std::to_string(m_pad_serial + 1) + ".json"),
				m_directory / (".spectator-pad-" + std::to_string(m_pad_serial + 1) + ".tmp"), text))
			return false;
		++m_pad_serial;
		return true;
	}

	inline bool local_channel::publish(std::string_view type, value payload)
	{
		using namespace pbd::set_channel;
		if (m_failed || m_report_serial >= 131072)
			return false;
		value event = value::object({{"schema", value::string("pbd-spectator-consumer-2")},
			{"bindingDigest", value::string(hex(m_identity.binding))}, {"generation", value::string(std::to_string(m_identity.generation))},
			{"nativeGeneration", value::string(std::to_string(m_native_generation))},
			{"gameNumber", value::number(m_game ? m_game : m_identity.capsule_game ? m_identity.capsule_game :
																					 1)},
			{"serial", value::number(m_report_serial + 1)}, {"type", value::string(std::string(type))}});
		for (auto& field : payload.fields)
			event.fields.push_back(std::move(field));
		const auto text = pbd::set_channel::detail::serialize(event) + '\n';
		if (text.size() > 4096)
			return false;
		const auto destination = m_directory / ("spectator-native-" + std::to_string(m_report_serial + 1) + ".json");
		const auto temporary = m_directory / (".spectator-native-" + std::to_string(m_report_serial + 1) + ".tmp");
		if (!write_new(destination, temporary, text))
			return false;
		++m_report_serial;
		return true;
	}

	inline bool local_channel::set_native_anchor(u32 boundary)
	{
		if (m_identity.start_capsule.empty() || boundary > maximum_boundary)
			return false;
		if (m_pbd_native_anchor && *m_pbd_native_anchor != boundary)
			return refuse("capsule_native_anchor_changed");
		if (m_pbd_native_anchor)
			return true;
		m_pbd_native_anchor = boundary;
		return publish("capsule_initialized", value::object({{"proof", value::string("native-capsule-owner-v1")},
												  {"capsuleGameNumber", value::number(m_identity.capsule_game)},
												  {"sourceBoundary", value::number(m_identity.source_origin)},
												  {"sourceSegment", value::number(m_identity.source_segment)},
												  {"nativeBoundary", value::number(boundary)}})) ||
		       refuse("report_publish_failed");
	}

	inline bool local_channel::refuse(std::string_view reason)
	{
		if (!m_failed)
			publish("refused", value::object({{"reason", value::string(std::string(reason))}, {"through", value::number(m_consumed)}}));
		m_reason = reason;
		m_failed = true;
		m_presentation.hidden = true;
		publish_presentation(m_native_generation, m_presentation);
		draw_ui();
		return false;
	}

	inline bool local_channel::close(std::string_view reason)
	{
		if (!healthy())
			return false;
		publish("stopped", value::object({{"reason", value::string(std::string(reason))}, {"through", value::number(m_consumed)}}));
		m_reason = reason;
		m_stopped = true;
		m_presentation.hidden = true;
		publish_presentation(m_native_generation, m_presentation);
		draw_ui();
		return false;
	}

	inline void local_channel::read_pad(std::uint16_t word, bool menu, bool hud)
	{
		if (!m_prepared || !healthy())
			return;
		if (menu != m_menu)
		{
			m_menu = menu;
			draw_ui();
		}
		const std::uint16_t clicked = click_word(menu);
		word |= clicked;
		// A click on the bar's HUD is that button.
		hud = hud || (clicked & spectator_ui::pad::up);
		for (const auto& press : m_pad.read(word, m_ui ? &*m_ui : nullptr, ui_shown(), menu, hud, !covered() && !m_presentation.broadcast))
		{
			// The view is this screen's own: applied here, never sent to the launcher or the watched game.
			if (press.which == spectator_ui::button::view)
				pbd::watch_view::cycle();
			else
				publish_pad(press);
		}
	}

	inline std::uint16_t local_channel::click_word(bool menu)
	{
		while (const auto click = mouse::take())
		{
			if (click->what == mouse::kind::button || click->what == mouse::kind::view)
				m_clicks.push_back(static_cast<std::uint16_t>(click->value));
			// The picture, while the view hides the controls: they come back, unless the in-game menu holds the screen.
			else if (click->what == mouse::kind::picture)
			{
				if (!menu)
					pbd::watch_view::show_all();
			}
			else if (m_ui && m_ui->chat)
			{
				// A tab is reached with as many L1 or R1 presses as it lies away from the current one.
				const u32 current = m_ui->chat->tab;
				for (u32 step = current; step < click->value; ++step)
					m_clicks.push_back(spectator_ui::pad::r1);
				for (u32 step = click->value; step < current; ++step)
					m_clicks.push_back(spectator_ui::pad::l1);
			}
		}
		// The in-game menu holds the controller and draws over the screen the clicks were meant for.
		if (menu)
			m_clicks.clear();
		if (m_click_held || m_clicks.empty())
		{
			m_click_held = false;
			return 0;
		}
		const std::uint16_t next = m_clicks.front();
		m_clicks.pop_front();
		m_click_held = true;
		return next;
	}

	inline bool local_channel::prepare(u64 native_generation, u32 owner, u32 boundary, u32 counter, std::string_view checkpoint, std::string_view emulator)
	{
		if (!healthy() || m_prepared || !native_generation || owner != pbd::supported_game::main_ppu_id || boundary != 0 ||
			(m_identity.start_capsule.empty() && counter != (0x80000000u | (m_identity.seed & 0x00ffffffu))) ||
			checkpoint != m_identity.checkpoint || emulator != m_identity.emulator)
			return refuse("clean_start_unverified");
		m_native_generation = native_generation;
		m_prepared = true;
		publish_presentation(native_generation, m_presentation);
		if (!publish("prepared", value::object({{"proof", value::string(m_identity.start_capsule.empty() ? "clean-cs-owner-v1" : "capsule-clean-owner-v1")}, {"owner", value::number(owner)},
									 {"cia", value::number(pbd::supported_game::boundary_pc)}, {"origin", value::number(boundary)}, {"through", value::number(0)},
									 {"checkpointSha256", value::string(std::string(checkpoint))}, {"emulatorSha256", value::string(std::string(emulator))},
									 {"recipeSha256", value::string(m_identity.recipe)}, {"seed", value::number(m_identity.seed)}, {"counter", value::number(counter)},
									 {"titleId", value::string(m_identity.title)}, {"scene", value::number(3)}, {"subscene", value::number(44)}})))
			return refuse("report_publish_failed");
		return true;
	}

} // namespace pbd::spectator
