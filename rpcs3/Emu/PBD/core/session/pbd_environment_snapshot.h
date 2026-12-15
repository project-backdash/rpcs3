#pragma once

#include "Emu/PBD/core/replay/pbd_replay_switches.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "pbd_environment_names.h"

#include <atomic>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace pbd::session_mode
{
	// Offline play: local Versus from the setup's VS checkpoint without a session (PBD_OFFLINE_PLAY=1, never beside
	// PBD_SESSION=1), so PBD's input handling never arms and the game keeps its own speed.
	inline bool offline_play_requested(const char* offline, const char* session) noexcept
	{
		return offline && std::string_view(offline) == "1" && !(session && std::string_view(session) == "1");
	}

	// Customize uses the VS checkpoint, but owns one controller from boot and has no Versus seats or menus.
	inline bool customize_requested(const char* offline, const char* session, const char* looks, const char* request) noexcept
	{
		return offline_play_requested(offline, session) && looks && std::string_view(looks) == "1" && request && *request;
	}

	// How the launcher started this game, decoded once per environment snapshot.
	struct launch
	{
		bool session = false;                 // PBD_SESSION=1
		bool lobby_set = false;               // PBD_SET_CHANNEL
		bool spectator = false;               // PBD_SPECTATOR_CHANNEL
		bool match_standby = false;           // PBD_MATCH_STANDBY_CHANNEL
		bool peer_role = false;               // PBD_PEER_ROLE
		bool replay_game = false;             // PBD_REPLAY_V2_GAME
		bool session_replay = false;          // diagnostic builds only
		bool practice_rewind = false;         // PBD_PRACTICE_REWIND=1
		bool spectator_capsule_start = false; // PBD_SPECTATOR_NATIVE_2=1: a recorded game-start capsule
		bool spectator_paired_start = false;  // PBD_SPECTATOR_NATIVE_3=1: a start paired with the players' game
		bool offline_play = false;
		bool customize = false;
		bool measured = true;                    // PBD_MEASUREMENT is anything but 0
		bool rollback_input = false;             // PBD_UPDATE_TAPE or PBD_UPDATE_TRACE
		std::optional<std::string> game_host;    // PBD_GAME_HOST as given
		std::optional<std::string> quiet_window; // PBD_QUIET_WINDOW as given
		std::filesystem::path ordinary_output;   // PBD_ORDINARY_OUTPUT
	};
} // namespace pbd::session_mode

namespace pbd::configuration
{
	// One immutable reading of the switches. Absent and present-empty stay distinct; narrow and wide values keep their
	// platform representation.
	class environment
	{
		std::map<std::string, std::string, std::less<>> narrow;
#ifdef _WIN32
		std::map<std::string, std::wstring, std::less<>> wide;
#endif
		session_mode::launch decoded;
		// The snapshot this one replaced, so every snapshot stays reachable until exit.
		[[maybe_unused]] const environment* older = nullptr;

		template <typename Find>
		void read(std::span<const std::string_view> keys, Find find)
		{
			for (auto key : keys)
				if (const auto* value = find(key))
					narrow.emplace(key, value);
		}
#ifdef _WIN32
		template <typename Find>
		void read_wide(std::span<const std::string_view> keys, Find find)
		{
			for (auto key : keys)
				if (const auto* value = find(key))
					wide.emplace(key, value);
		}
#endif
		bool nonempty(std::string_view name) const noexcept
		{
			const char* value = find(name);
			return value && *value;
		}
		bool is_one(std::string_view name) const noexcept
		{
			const char* value = find(name);
			return value && std::string_view(value) == "1";
		}
		bool nonempty_native(std::string_view name) const noexcept
		{
			const auto* value = find_native(name);
			return value && *value;
		}
		std::optional<std::string> copy(std::string_view name) const
		{
			const char* value = find(name);
			return value ? std::optional<std::string>(value) : std::nullopt;
		}

		void decode()
		{
			auto& d = decoded;
			d.session = is_one("PBD_SESSION");
			d.lobby_set = nonempty("PBD_SET_CHANNEL");
			d.spectator = nonempty("PBD_SPECTATOR_CHANNEL");
			d.match_standby = nonempty("PBD_MATCH_STANDBY_CHANNEL");
			d.peer_role = nonempty("PBD_PEER_ROLE");
			d.replay_game = nonempty("PBD_REPLAY_V2_GAME");
#ifdef PBD_DIAGNOSTIC_BUILD
			d.session_replay = nonempty("PBD_SESSION_REPLAY");
#endif
			d.practice_rewind = is_one("PBD_PRACTICE_REWIND");
			d.spectator_capsule_start = is_one("PBD_SPECTATOR_NATIVE_2");
			d.spectator_paired_start = is_one("PBD_SPECTATOR_NATIVE_3");
			d.offline_play = session_mode::offline_play_requested(find("PBD_OFFLINE_PLAY"), find("PBD_SESSION"));
			d.customize = session_mode::customize_requested(find("PBD_OFFLINE_PLAY"), find("PBD_SESSION"), find("PBD_CUSTOM_LOOKS"),
				find("PBD_CUSTOMIZE_REQUEST"));
			const char* measurement = find("PBD_MEASUREMENT");
			d.measured = !(measurement && std::string_view(measurement) == "0");
			d.rollback_input = nonempty_native("PBD_UPDATE_TAPE") || nonempty_native("PBD_UPDATE_TRACE");
			d.game_host = copy("PBD_GAME_HOST");
			d.quiet_window = copy("PBD_QUIET_WINDOW");
			d.ordinary_output = path("PBD_ORDINARY_OUTPUT");
		}

	public:
		template <typename Find>
		environment(std::span<const std::string_view> keys, Find find)
		{
			read(keys, find);
			decode();
		}
#ifdef _WIN32
		template <typename Find, typename Wide>
		environment(std::span<const std::string_view> keys, Find find, Wide find_wide)
		{
			read(keys, find);
			read_wide(keys, find_wide);
			decode();
		}
#endif
		// The process environment: every catalogued switch, and the replay refusal list with its opt-in.
		explicit environment(const environment* replaced = nullptr)
			: older(replaced)
		{
			const std::span opt_in(&replay_switches::opt_in, 1);
			const auto narrow_value = [](std::string_view key)
			{
				return env::find(key);
			};
			read(names, narrow_value);
			read(replay_switches::refused, narrow_value);
			read(opt_in, narrow_value);
#ifdef _WIN32
			const auto wide_value = [](std::string_view key)
			{
				return env::find_wide(key);
			};
			read_wide(names, wide_value);
			read_wide(replay_switches::refused, wide_value);
			read_wide(opt_in, wide_value);
#endif
			decode();
		}
		environment(const environment&) = delete;
		environment& operator=(const environment&) = delete;

		const session_mode::launch& launch() const noexcept
		{
			return decoded;
		}
		const char* find(std::string_view name) const noexcept
		{
			const auto it = narrow.find(name);
			return it == narrow.end() ? nullptr : it->second.c_str();
		}
#ifdef _WIN32
		const wchar_t* find_wide(std::string_view name) const noexcept
		{
			const auto it = wide.find(name);
			return it == wide.end() ? nullptr : it->second.c_str();
		}
#endif
		const env::native_char* find_native(std::string_view name) const noexcept
		{
#ifdef _WIN32
			return find_wide(name);
#else
			return find(name);
#endif
		}
		// Text and paths crossing a host boundary use UTF-8, as pbd::env::read_utf8 reads them.
		std::optional<std::string> read_utf8(std::string_view name) const
		{
#ifdef _WIN32
			const auto* value = find_wide(name);
			return value ? std::optional(env::to_utf8(std::filesystem::path(value))) : std::nullopt;
#else
			const auto* value = find(name);
			return value ? std::optional(std::string(value)) : std::nullopt;
#endif
		}
		// A path keeps every native code unit, as pbd::env::path reads it.
		std::filesystem::path path(std::string_view name) const
		{
#ifdef _WIN32
			const auto* value = find_wide(name);
			return value ? std::filesystem::path(value) : std::filesystem::path{};
#else
			const auto* value = find(name);
			return value ? env::from_utf8(value) : std::filesystem::path{};
#endif
		}
		// A path naming a place on this PC: absolute and not a network share (\\server or //server); empty otherwise.
		std::filesystem::path local_path(std::string_view name) const
		{
			auto value = path(name);
			const auto& native = value.native();
			const bool share = native.size() >= 2 && native[0] == native[1] && (native[0] == '\\' || native[0] == '/');
			return value.is_absolute() && !share ? value : std::filesystem::path{};
		}
		std::string utf8_path(std::string_view name) const
		{
			return env::to_utf8(path(name));
		}
	};

	namespace detail
	{
		// A capture runs on the thread that boots or changes the environment; every emulator thread reads. Snapshots are
		// never freed, so a reference from current() or boot() stays valid until exit.
		struct published_environment
		{
			std::mutex capture;
			std::atomic<const environment*> current{nullptr};
			std::atomic<const environment*> boot{nullptr};
		};
		inline published_environment published;

		inline const environment& publish(bool for_boot)
		{
			// Serialized, so the last snapshot published also reads the last change made to the environment.
			std::lock_guard lock(published.capture);
			const auto* snapshot = new environment(published.current.load(std::memory_order_relaxed));
			published.current.store(snapshot, std::memory_order_release);
			if (for_boot)
				published.boot.store(snapshot, std::memory_order_release);
			return *snapshot;
		}
	} // namespace detail

	// Reads the process environment into a new snapshot and makes it current(). pbd::env::set_utf8 and set_wide call it
	// after every change, so current() answers as a read of the live environment would.
	inline const environment& capture()
	{
		return detail::publish(false);
	}

	// capture() at process start and at the start of every boot; the snapshot also answers boot() until the next boot.
	inline const environment& capture_boot()
	{
		return detail::publish(true);
	}

	inline const environment& current() noexcept
	{
		if (const auto* snapshot = detail::published.current.load(std::memory_order_acquire))
			return *snapshot;
		return capture();
	}

	// The switches as this boot began, unchanged by the process's own writes during the run.
	inline const environment& boot() noexcept
	{
		if (const auto* snapshot = detail::published.boot.load(std::memory_order_acquire))
			return *snapshot;
		return capture_boot();
	}
} // namespace pbd::configuration
