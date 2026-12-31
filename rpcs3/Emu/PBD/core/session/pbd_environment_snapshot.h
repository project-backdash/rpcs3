#pragma once

#include "Emu/PBD/core/util/pbd_env.h"

#include <atomic>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace pbd::session_mode
{
	// Offline play: local Versus from the setup's VS checkpoint without a session (PBD_OFFLINE_PLAY=1, never beside
	// PBD_SESSION=1), so PBD's input handling never arms and the game keeps its own speed.
	bool offline_play_requested(const char* offline, const char* session) noexcept;

	// Customize uses the VS checkpoint, but owns one controller from boot and has no Versus seats or menus.
	bool customize_requested(const char* offline, const char* session, const char* looks, const char* request) noexcept;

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
		bool battle_clock = false;   // PBD_BATTLE_CLOCK is set and not 0
		bool measured = true;        // PBD_MEASUREMENT is anything but 0
		bool rollback_input = false; // PBD_UPDATE_TAPE or PBD_UPDATE_TRACE
		bool fight_timing = false;
		bool queue_tags = false;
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
		void decode();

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
		environment();
		// Native paths and their narrow spellings both belong to the snapshot, including present-empty values.
		bool operator<(const environment& other) const
		{
#ifdef _WIN32
			if (narrow == other.narrow)
				return wide < other.wide;
#endif
			return narrow < other.narrow;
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
		bool dump_match() const noexcept
		{
#ifdef PBD_DIAGNOSTIC_BUILD
			const auto* value = find_native("PBD_SESSION_DUMP_MATCH");
			return value && env::is(value, "1");
#else
			return false;
#endif
		}
		// Text and paths crossing a host boundary use UTF-8, as pbd::env::read_utf8 reads them.
		std::optional<std::string> read_utf8(std::string_view name) const;
		// A path keeps every native code unit, as pbd::env::path reads it.
		std::filesystem::path path(std::string_view name) const;
		// A path naming a place on this PC: absolute and not a network share (\\server or //server); empty otherwise.
		std::filesystem::path local_path(std::string_view name) const;
		// A path as UTF-8 text, for code that keeps paths as UTF-8 strings; empty when it is not set.
		std::string utf8_path(std::string_view name) const;
	};

	namespace detail
	{
		// Every emulator thread reads these. Snapshots are never freed, so a reference from current() or boot() stays valid
		// until exit.
		struct published_environment
		{
			std::atomic<const environment*> current{nullptr};
			std::atomic<const environment*> boot{nullptr};
		};
		inline published_environment published;
	} // namespace detail

	// Reads the process environment and makes the snapshot with those exact values current(). pbd::env::set_utf8 and set_wide call it
	// after every change, so current() answers as a read of the live environment would.
	const environment& capture();

	// capture() at process start and at the start of every boot; the snapshot also answers boot() until the next boot.
	const environment& capture_boot();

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

	// What a reader makes of the switches, worked out once for each snapshot: a static of this type where a plain static
	// would keep the first set's answer when a held game takes new switches for its next one. Any thread may ask. Like the
	// snapshots, the values are never freed, so a reference stays valid until exit; each keeps the one it replaced.
	template <typename T>
	class decoded_switch
	{
		struct answer
		{
			const environment* from;
			T value;
			const answer* older;
		};
		std::atomic<const answer*> m_history{nullptr};
		std::atomic<const answer*> m_last{nullptr};

	public:
		template <typename Decode>
		const T& get(Decode decode)
		{
			const auto& switches = current();
			const auto* last = m_last.load(std::memory_order_acquire);
			if (last && last->from == &switches)
				return last->value;
			auto* head = m_history.load(std::memory_order_acquire);
			const answer* checked = nullptr;
			std::unique_ptr<answer> fresh;
			for (;;)
			{
				// A returning held game can reuse any earlier answer, not just the last one read.
				for (auto* item = head; item != checked; item = item->older)
					if (item->from == &switches)
					{
						m_last.store(item, std::memory_order_release);
						return item->value;
					}
				checked = head;
				if (!fresh)
					fresh.reset(new answer{&switches, decode(switches), head});
				fresh->older = head;
				if (m_history.compare_exchange_strong(head, fresh.get(), std::memory_order_acq_rel, std::memory_order_acquire))
				{
					const auto* item = fresh.release();
					m_last.store(item, std::memory_order_release);
					return item->value;
				}
			}
		}
	};
} // namespace pbd::configuration
