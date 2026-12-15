#pragma once

#include "Emu/PBD/core/display/pbd_settings_view.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

#include <atomic>

namespace pbd::settings_menu
{
	// The window's settings menu on the Qt main thread and the game's frames exchange requests and the menu's state here; the
	// overlay publishes its view from the render thread. Each request is a flag the other side takes once.
	struct menu_state
	{
		std::atomic<std::uint64_t> live_online_strip{0};
		std::atomic<bool> claim{false};
		std::atomic<bool> showing{false};
		std::atomic<bool> pointer_captured{false};
		std::atomic<bool> open_requested{false};
		std::atomic<bool> top_open_requested{false};
		std::atomic<bool> controls_open_requested{false};
		std::mutex controls_mutex;
		std::string controls_device;
		std::atomic<std::uint32_t> leave_requested{0};
		std::atomic<bool> practice_pause_requested{false};
		std::atomic<bool> practice_resume_requested{false};
		// Steady-clock milliseconds of the overlay's last composed frame. While the game presents nothing (a paused replay, a
		// held boundary) the window asks for UI-only flips so the menu still appears and moves.
		std::atomic<std::uint64_t> composed_ms{0};
		std::mutex view_mutex;
		view current;
	};
	namespace detail
	{
		inline menu_state shared;
	}

	// The window and the overlay set these directly.
	inline std::atomic<bool>& claim() noexcept
	{
		return detail::shared.claim;
	}
	inline std::atomic<bool>& showing() noexcept
	{
		return detail::shared.showing;
	}
	inline std::atomic<bool>& pointer_captured() noexcept
	{
		return detail::shared.pointer_captured;
	}
	inline std::atomic<std::uint64_t>& composed_ms() noexcept
	{
		return detail::shared.composed_ms;
	}

	// The existing game-control pipe publishes one choice and its revision together for the window thread.
	inline void set_launcher_strip(std::string_view choice, std::uint32_t revision)
	{
		const auto& options = online_strip_options();
		for (std::size_t i = 0; i < options.size(); ++i)
			if (options[i].id == choice && revision)
				detail::shared.live_online_strip.store((static_cast<std::uint64_t>(revision) << 32) | i, std::memory_order_release);
	}

	inline bool refresh_launcher_strip(model& m)
	{
		const auto value = detail::shared.live_online_strip.load(std::memory_order_acquire);
		const auto revision = static_cast<std::uint32_t>(value >> 32);
		if (!revision || revision == m.strip_revision)
			return false;
		m.start.online_strip = m.current.online_strip = m.applied.online_strip = online_strip_options()[value & 0xffffffff].id;
		m.strip_revision = revision;
		m.strip_edited = false;
		return true;
	}

	// A launcher choice is already saved. It becomes the new audio baseline so a later video edit cannot send an old volume back.
	inline void launcher_audio(model& m, int volume, bool muted, std::uint64_t revision = 0)
	{
		m.start.volume = m.current.volume = m.applied.volume = std::clamp(volume, 0, 100);
		m.audio_muted = muted;
		m.audio_revision = revision;
	}

	// Empty for the two rows that stay in the game.
	inline constexpr std::string_view navigate_schema = "pbd-navigate-1";

	inline std::string navigate_json(entry e)
	{
		const auto target = entry_targets[std::min(static_cast<std::uint32_t>(e), entry_count - 1)];
		if (target.empty())
			return {};
		return "{\"schema\":" + pbd::json::quoted(navigate_schema) + ",\"target\":" + pbd::json::quoted(target) + "}\n";
	}

	inline std::string saved_online_strip(std::string_view text)
	{
		const auto parsed = pbd::json::detail::json_parser(text).parse();
		const auto* game = parsed.value ? parsed.value->find("game") : nullptr;
		const auto* choice = game ? game->find("practiceOnlineStrip") : nullptr;
		return choice && choice->kind == pbd::json::json_kind::string && valid_online_strip(choice->text) ? choice->text : "fade-5";
	}

	// The HUD view the player chose in this run, for the changes file. True when the model changed.
	inline bool note_watch_view(model& m, std::string_view view)
	{
		if (m.watch_view == view)
			return false;
		m.watch_view = std::string(view);
		return true;
	}

	inline std::string menu_state_json(bool open, bool front)
	{
		return std::string("{\"schema\":\"pbd-game-menu-state-1\",\"open\":") + (open ? "true" : "false") +
		       ",\"front\":" + (front ? "true" : "false") + "}\n";
	}

	inline std::string changes_json(const model& m)
	{
		const auto& a = m.start;
		const auto& b = m.current;
		std::vector<std::string> video, audio;
		const bool offered = std::find(resolution_scales.begin(), resolution_scales.end(), b.resolution) != resolution_scales.end();
		if (b.resolution != a.resolution && offered)
			video.push_back("\"resolutionScale\":" + std::to_string(b.resolution));
		if (b.fullscreen != a.fullscreen)
			video.push_back(
				"\"windowMode\":" + pbd::json::quoted(b.fullscreen ? (m.borderless ? "borderless" : "fullscreen") : "windowed"));
		if (b.vsync != a.vsync)
			video.push_back(std::string("\"vsync\":") + (b.vsync ? "true" : "false"));
		if (!b.display.empty() && b.display != a.display)
			video.push_back("\"gameDisplay\":" + pbd::json::quoted(b.display));
		if (b.volume != a.volume)
			audio.push_back("\"masterVolume\":" + std::to_string(std::clamp(b.volume, 0, 100)));
		if (!b.audio_output.empty() && !detail::same_device(b.audio_output, a.audio_output))
			audio.push_back("\"outputDevice\":" + pbd::json::quoted(b.audio_output));
		const auto join = [](const std::vector<std::string>& fields)
		{
			std::string text;
			for (const auto& field : fields)
				text += (text.empty() ? "" : ",") + field;
			return "{" + text + "}";
		};
		std::vector<std::string> game;
		if ((m.strip_edited || b.online_strip != a.online_strip) && valid_online_strip(b.online_strip))
			game.push_back("\"practiceOnlineStrip\":" + pbd::json::quoted(b.online_strip));
		if (!m.watch_view.empty())
			game.push_back("\"watchView\":" + pbd::json::quoted(m.watch_view));
		std::string patch;
		if (!video.empty())
			patch += "\"video\":" + join(video);
		if (!audio.empty())
			patch += std::string(patch.empty() ? "" : ",") + "\"audio\":" + join(audio);
		if (!game.empty())
			patch += std::string(patch.empty() ? "" : ",") + "\"game\":" + join(game);
		std::vector<std::string> mapping;
		for (unsigned i = 0; i < b.input.mapping.size(); ++i)
			if (b.input.mapping[i] != a.input.mapping[i])
				mapping.push_back(pbd::json::quoted(pbd::controllers::settings::button_slots[i]) + ":" + pbd::json::quoted(b.input.mapping[i]));
		if (!mapping.empty())
			patch += std::string(patch.empty() ? "" : ",") + "\"controls\":{\"buttonMapping\":" + join(mapping) + "}";
		const std::string controller = b.input.device != a.input.device ? ",\"controllerLastUsed\":" + pbd::json::quoted(b.input.device) : "";
		return "{\"schema\":" + pbd::json::quoted(changes_schema) + ",\"patch\":{" + patch + "}" + controller +
		       ",\"audioRevision\":" + std::to_string(m.audio_revision) +
		       ",\"stripRevision\":" + std::to_string(m.strip_revision) + "}\n";
	}

	namespace detail
	{
		// Paths are read wide on Windows: the narrow environment is in the system code page, not UTF-8.
		inline std::optional<std::filesystem::path> env_path(const char* name)
		{
#ifdef _WIN32
			const wchar_t* value = pbd::configuration::current().find_wide(name);
#else
			const char* value = pbd::configuration::current().find(name);
#endif
			if (!value || !*value)
				return std::nullopt;
			return std::filesystem::path(value);
		}
	} // namespace detail

	// Where the changes go: PBD_GAME_SETTINGS_CHANGES when the launcher names the file; otherwise game-settings-changes.json in
	// the run's output folder (PBD_TICK_PROBE_OUTPUT, set for Practice and replays) or next to its stop file (spectating).
	inline std::optional<std::filesystem::path> changes_path()
	{
		if (auto file = detail::env_path("PBD_GAME_SETTINGS_CHANGES"))
			return file;
		if (auto folder = detail::env_path("PBD_TICK_PROBE_OUTPUT"))
			return *folder / changes_file_name;
		if (auto stop = detail::env_path("PBD_STOP_FILE"); stop && stop->has_parent_path())
			return stop->parent_path() / changes_file_name;
		return std::nullopt;
	}

	// Where a navigate request goes: only where the launcher names the file. Without one the menu has no top level, and Esc opens
	// Settings directly.
	inline std::optional<std::filesystem::path> navigate_path()
	{
		return detail::env_path("PBD_NAVIGATE_REQUEST");
	}

	// The launcher's process ID as PBD_LAUNCHER_PID gives it (decimal digits only). Nothing for zero, for anything that is not a
	// process ID, and for 0xFFFFFFFF: that value is ASFW_ANY, which would let every process take the foreground, not the launcher.
	inline std::optional<std::uint32_t> parse_launcher_process_id(std::string_view text)
	{
		if (text.empty() || text.size() > 10)
			return std::nullopt;
		std::uint64_t value = 0;
		for (const char c : text)
		{
			if (c < '0' || c > '9')
				return std::nullopt;
			value = value * 10 + static_cast<std::uint64_t>(c - '0');
		}
		if (value == 0 || value >= 0xFFFFFFFFull)
			return std::nullopt;
		return static_cast<std::uint32_t>(value);
	}

	// The launcher's process id, which the game window lets take the foreground; nothing without the launcher.
	inline std::optional<std::uint32_t> launcher_process_id()
	{
		static const std::optional<std::uint32_t> value = []() -> std::optional<std::uint32_t>
		{
			const char* text = pbd::configuration::current().find("PBD_LAUNCHER_PID");
			if (!text)
				return std::nullopt;
			return parse_launcher_process_id(text);
		}();
		return value;
	}

	// An online set, Practice, a replay (recorded inputs, or a replay game file), spectating or offline play.
	inline bool available()
	{
		static const bool value = []
		{
			namespace mode = pbd::session_mode;
			if (mode::has_peer_role() || mode::lobby_set())
				return true;
			return mode::practice_rewind() || mode::session_replay() || mode::replay_game() || mode::spectator() ||
			       mode::offline_play();
		}();
		return value;
	}

	inline std::string_view context()
	{
		if (pbd::session_mode::has_peer_role() || pbd::session_mode::lobby_set())
			return "Online set";
		if (pbd::session_mode::offline_play())
			return "Offline";
		if (pbd::session_mode::practice_rewind())
			return "Practice";
		if (pbd::session_mode::spectator())
			return "Spectating";
		return "Replay";
	}

	// Raised while the menu is open and kept until every button that was down when it closed is released, so the press that
	// closed it never reaches the game or the menu under it.
	inline bool claimed() noexcept
	{
		return detail::shared.claim.load(std::memory_order_acquire);
	}

	// Whether the claim blanks a port the session writes: only in Practice, whose ports carry this PC's controller.
	// Elsewhere ports carry recorded input, and blanking would desync a replay or fault a watch.
	inline bool blanks_port(bool claimed, bool practice, std::uint32_t port, bool dummy_playing) noexcept
	{
		return claimed && practice && (port == 0 || !dummy_playing);
	}

	// The menu is on screen.
	inline bool shown() noexcept
	{
		return detail::shared.showing.load(std::memory_order_acquire);
	}

	// A pointer press made in the menu owns its release too, so the release never becomes a mouse-bound game input.
	inline bool pointer_owned() noexcept
	{
		return shown() || detail::shared.pointer_captured.load(std::memory_order_acquire);
	}

	// Practice's Settings row asks the window to open the menu; the window polls for it.
	inline void request_open() noexcept
	{
		detail::shared.open_requested.store(true, std::memory_order_release);
	}
	inline bool take_open_request() noexcept
	{
		return detail::shared.open_requested.exchange(false, std::memory_order_acq_rel);
	}

	// A pad's PS / Home / Guide button opens the top level as Esc does, the way the consoles
	// open their own menu, so a pad player reaches Start recording and Return to Launcher without the keyboard.
	inline void request_top_open() noexcept
	{
		detail::shared.top_open_requested.store(true, std::memory_order_release);
	}
	inline bool take_top_open_request() noexcept
	{
		return detail::shared.top_open_requested.exchange(false, std::memory_order_acq_rel);
	}

	// Customize has no stock pause menu. Claim its fresh Start press before the guest reads it, then keep that press for
	// the menu's normal release gate. A Start that closes the menu cannot queue another open while the claim is held.
	inline void customize_start(bool customize, word held, word& previous) noexcept
	{
		const bool pressed = (held & start) && !(previous & start);
		previous = held;
		if (customize && pressed && !claimed())
		{
			detail::shared.claim.store(true, std::memory_order_release);
			request_top_open();
		}
	}

	// Offline play's Button setup: the Controls page alone, on that controller's own layout.
	inline void request_controls_open(std::string device)
	{
		{
			std::lock_guard lock(detail::shared.controls_mutex);
			detail::shared.controls_device = std::move(device);
		}
		detail::shared.controls_open_requested.store(true, std::memory_order_release);
	}
	inline std::optional<std::string> take_controls_open_request()
	{
		if (!detail::shared.controls_open_requested.exchange(false, std::memory_order_acq_rel))
			return std::nullopt;
		std::lock_guard lock(detail::shared.controls_mutex);
		return detail::shared.controls_device;
	}

	// A leave chosen in the replay's own Options menu, answered as this menu's leave rows; false without a request
	// file.
	inline bool request_leave(entry e)
	{
		if ((e != entry::launcher && e != entry::quit) || !available() || !navigate_path())
			return false;
		detail::shared.leave_requested.store(static_cast<std::uint32_t>(e) + 1, std::memory_order_release);
		return true;
	}
	inline std::optional<entry> take_leave_request() noexcept
	{
		const auto value = detail::shared.leave_requested.exchange(0, std::memory_order_acq_rel);
		return value ? std::optional<entry>(static_cast<entry>(value - 1)) : std::nullopt;
	}

	// Esc over Practice's fight: Practice pauses as START does and opens its own menu on the Settings category under this one,
	// so closing Settings leaves the game paused where the player came from.
	inline void request_practice_pause() noexcept
	{
		detail::shared.practice_pause_requested.store(true, std::memory_order_release);
	}
	inline bool take_practice_pause() noexcept
	{
		return detail::shared.practice_pause_requested.exchange(false, std::memory_order_acq_rel);
	}

	// Closing a menu that Esc opened on its top level (Return to Game): the Practice pause menu Esc opened under it resumes the
	// fight, as START there would.
	inline void request_practice_resume() noexcept
	{
		detail::shared.practice_resume_requested.store(true, std::memory_order_release);
	}
	inline bool take_practice_resume() noexcept
	{
		return detail::shared.practice_resume_requested.exchange(false, std::memory_order_acq_rel);
	}

	inline void publish(view value)
	{
		std::lock_guard lock(detail::shared.view_mutex);
		detail::shared.current = std::move(value);
	}

	inline view load()
	{
		std::lock_guard lock(detail::shared.view_mutex);
		return detail::shared.current;
	}
} // namespace pbd::settings_menu
