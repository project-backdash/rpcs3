#include "Emu/PBD/core/display/pbd_settings_launcher.h"
#include "Emu/PBD/core/display/pbd_settings_run.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_env_parse.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

#include <algorithm>
#include <atomic>
#include <utility>
#include <vector>

namespace pbd::settings_menu
{
	namespace
	{
		constexpr std::string_view changes_schema = "pbd-game-settings-changes-1";
		constexpr std::string_view changes_file_name = "game-settings-changes.json";
		constexpr std::string_view navigate_schema = "pbd-navigate-1";

		// Set on another thread for the window to take: the launcher's last choice of the challenge list, its revision in the high
		// half and the choice's index in the low one, and an entry + 1 to leave by.
		std::atomic<std::uint64_t> launcher_strip{0};
		std::atomic<std::uint32_t> leave_requested{0};

		// The members of one JSON object, each written as "name":value.
		using json_members = std::vector<std::string>;

		std::string json_object(const json_members& members)
		{
			std::string text;
			for (const auto& member : members)
				text += (text.empty() ? "" : ",") + member;
			return "{" + text + "}";
		}

		bool changed(const model& m, row r)
		{
			return !same_choice(m.start, m.current, r);
		}

		bool to_save(const model& m, row r)
		{
			return changed(m, r) || m.sent.rows.test(static_cast<std::size_t>(r));
		}

		json_members video_changes(const model& m)
		{
			const auto& b = m.current;
			json_members out;
			const bool listed = std::find(resolution_scales.begin(), resolution_scales.end(), b.resolution) != resolution_scales.end();
			if (to_save(m, row::resolution) && listed)
				out.push_back("\"resolutionScale\":" + std::to_string(b.resolution));
			if (to_save(m, row::window))
				out.push_back(
					"\"windowMode\":" + pbd::json::quoted(b.fullscreen ? (m.borderless ? "borderless" : "fullscreen") : "windowed"));
			if (to_save(m, row::vsync))
				out.push_back(std::string("\"vsync\":") + (b.vsync ? "true" : "false"));
			if (!b.display.empty() && to_save(m, row::display))
				out.push_back("\"gameDisplay\":" + pbd::json::quoted(b.display));
			return out;
		}

		json_members audio_changes(const model& m)
		{
			const auto& b = m.current;
			json_members out;
			if (to_save(m, row::volume))
				out.push_back("\"masterVolume\":" + std::to_string(std::clamp(b.volume, 0, 100)));
			if (!b.audio_output.empty() && to_save(m, row::audio_output))
				out.push_back("\"outputDevice\":" + pbd::json::quoted(b.audio_output));
			return out;
		}

		json_members game_changes(const model& m)
		{
			json_members out;
			if ((m.strip_edited || m.current.online_strip != m.start.online_strip) && pbd::online_strip::known(m.current.online_strip))
				out.push_back("\"practiceOnlineStrip\":" + pbd::json::quoted(m.current.online_strip));
			const auto& indicators = m.current.indicators;
			if (to_save(m, row::combo_counter))
				out.push_back(std::string("\"comboCounter\":") + (indicators.combo ? "true" : "false"));
			if (to_save(m, row::punish))
				out.push_back(std::string("\"punish\":") + (indicators.punish ? "true" : "false"));
			if (to_save(m, row::counter_hit))
				out.push_back(std::string("\"counterHit\":") + (indicators.counter ? "true" : "false"));
			if (!m.watch_view.empty())
				out.push_back("\"watchView\":" + pbd::json::quoted(m.watch_view));
			return out;
		}

		json_members button_changes(const model& m)
		{
			const auto& a = m.start.input.mapping;
			const auto& b = m.current.input.mapping;
			json_members out;
			for (unsigned i = 0; i < b.size(); ++i)
				if (b[i] != a[i] || m.sent.buttons.test(i))
					out.push_back(pbd::json::quoted(pbd::controllers::settings::button_slots[i]) + ":" + pbd::json::quoted(b[i]));
			return out;
		}
	} // namespace

	std::string_view run_text(run_kind run) noexcept
	{
		switch (run)
		{
		case run_kind::online_set: return "Online set";
		case run_kind::offline: return "Offline";
		case run_kind::practice: return "Practice";
		case run_kind::spectating: return "Spectating";
		case run_kind::replay: break;
		}
		return "Replay";
	}

	run_kind this_run()
	{
		if (pbd::session_mode::match_standby() && held_presentation::output().watching())
			return run_kind::spectating;
		if (pbd::session_mode::has_peer_role() || pbd::session_mode::lobby_set() || pbd::session_mode::match_standby())
			return run_kind::online_set;
		if (pbd::session_mode::offline_play())
			return run_kind::offline;
		if (pbd::session_mode::practice_rewind())
			return run_kind::practice;
		if (pbd::session_mode::spectator())
			return run_kind::spectating;
		return run_kind::replay;
	}

	std::string changes_json(const model& m)
	{
		json_members patch;
		const auto add = [&](std::string_view name, const json_members& changes)
		{
			if (!changes.empty())
				patch.push_back(pbd::json::quoted(name) + ":" + json_object(changes));
		};
		add("video", video_changes(m));
		add("audio", audio_changes(m));
		add("game", game_changes(m));
		if (const auto buttons = button_changes(m); !buttons.empty())
			patch.push_back("\"controls\":{\"buttonMapping\":" + json_object(buttons) + "}");
		const auto& device = m.current.input.device;
		const bool other_controller = device != m.start.input.device || m.sent.controller;
		// The launcher refuses a file that names no controller.
		const std::string controller = other_controller && !device.empty() ? ",\"controllerLastUsed\":" + pbd::json::quoted(device) : "";
		return "{\"schema\":" + pbd::json::quoted(changes_schema) + ",\"patch\":" + json_object(patch) + controller +
		       ",\"audioRevision\":" + std::to_string(m.audio_revision) +
		       ",\"stripRevision\":" + std::to_string(m.strip_revision) + "}\n";
	}

	void note_changes_sent(model& m)
	{
		for (std::uint32_t i = 0; i < row_count; ++i)
			if (changed(m, static_cast<row>(i)))
				m.sent.rows.set(i);
		for (std::size_t i = 0; i < m.sent.buttons.size(); ++i)
			if (m.current.input.mapping[i] != m.start.input.mapping[i])
				m.sent.buttons.set(i);
		if (m.current.input.device != m.start.input.device)
			m.sent.controller = true;
	}

	std::optional<std::filesystem::path> changes_path()
	{
		const auto& switches = pbd::configuration::current();
		if (auto file = switches.path("PBD_GAME_SETTINGS_CHANGES"); !file.empty())
			return file;
		if (const auto stop = switches.path("PBD_STOP_FILE"); stop.has_parent_path())
			return stop.parent_path() / changes_file_name;
		return std::nullopt;
	}

	std::string menu_state_json(bool open, bool front)
	{
		return std::string("{\"schema\":\"pbd-game-menu-state-1\",\"open\":") + (open ? "true" : "false") +
		       ",\"front\":" + (front ? "true" : "false") + "}\n";
	}

	std::string navigate_json(entry e)
	{
		const auto target = entry_targets[std::min(static_cast<std::uint32_t>(e), entry_count - 1)];
		if (target.empty())
			return {};
		return "{\"schema\":" + pbd::json::quoted(navigate_schema) + ",\"target\":" + pbd::json::quoted(target) + "}\n";
	}

	std::optional<std::filesystem::path> navigate_path()
	{
		auto file = pbd::configuration::current().path("PBD_NAVIGATE_REQUEST");
		return file.empty() ? std::nullopt : std::optional(std::move(file));
	}

	bool request_leave(entry e)
	{
		if ((e != entry::launcher && e != entry::quit) || !offered() || !navigate_path())
			return false;
		leave_requested.store(static_cast<std::uint32_t>(e) + 1, std::memory_order_release);
		return true;
	}

	std::optional<entry> take_leave_request() noexcept
	{
		const auto value = leave_requested.exchange(0, std::memory_order_acq_rel);
		return value ? std::optional<entry>(static_cast<entry>(value - 1)) : std::nullopt;
	}

	std::optional<std::uint32_t> parse_launcher_process_id(std::string_view text)
	{
		std::uint32_t value = 0;
		if (!pbd::env::parse_u32_decimal(text, value) || value == 0 || value == 0xFFFFFFFFu)
			return std::nullopt;
		return value;
	}

	std::optional<std::uint32_t> launcher_process_id()
	{
		const char* text = pbd::configuration::current().find("PBD_LAUNCHER_PID");
		return text ? parse_launcher_process_id(text) : std::nullopt;
	}

	match_indicators::choices saved_indicators(std::string_view text)
	{
		const auto parsed = pbd::json::json_parser(text).parse();
		const auto* game = parsed.value ? parsed.value->find("game") : nullptr;
		const auto on = [&](std::string_view key)
		{
			const auto* value = game ? game->find(key) : nullptr;
			return !value || value->kind != pbd::json::json_kind::boolean || value->truth;
		};
		return {on("comboCounter"), on("punish"), on("counterHit")};
	}

	std::string saved_online_strip(std::string_view text)
	{
		const auto parsed = pbd::json::json_parser(text).parse();
		const auto* game = parsed.value ? parsed.value->find("game") : nullptr;
		const auto* choice = game ? game->find("practiceOnlineStrip") : nullptr;
		const bool saved = choice && choice->kind == pbd::json::json_kind::string && pbd::online_strip::known(choice->text);
		return saved ? choice->text : std::string(pbd::online_strip::default_choice);
	}

	void set_launcher_strip(std::string_view choice, std::uint32_t revision)
	{
		const auto& options = online_strip_options();
		for (std::size_t i = 0; i < options.size(); ++i)
			if (options[i].id == choice && revision)
				launcher_strip.store((static_cast<std::uint64_t>(revision) << 32) | i, std::memory_order_release);
	}

	bool refresh_launcher_strip(model& m)
	{
		const auto value = launcher_strip.load(std::memory_order_acquire);
		const auto revision = static_cast<std::uint32_t>(value >> 32);
		if (!revision || revision == m.strip_revision)
			return false;
		m.start.online_strip = m.current.online_strip = m.applied.online_strip = online_strip_options()[value & 0xffffffff].id;
		m.strip_revision = revision;
		m.strip_edited = false;
		return true;
	}

	void launcher_audio(model& m, int volume, bool muted, std::uint64_t revision)
	{
		m.start.volume = m.current.volume = m.applied.volume = std::clamp(volume, 0, 100);
		m.sent.rows.reset(static_cast<std::size_t>(row::volume));
		m.audio_muted = muted;
		m.audio_revision = revision;
	}
} // namespace pbd::settings_menu
