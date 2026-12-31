#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

#include "Emu/PBD/core/replay/pbd_replay_switches.h"
#include "Emu/PBD/core/session/pbd_environment_names.h"

#include <mutex>
#include <set>

namespace
{
	template <typename Char>
	bool filled(const Char* value) noexcept
	{
		return value && *value;
	}

	bool is_one(const char* value) noexcept
	{
		return value && std::string_view(value) == "1";
	}

	std::optional<std::string> copy(const char* value)
	{
		return value ? std::optional<std::string>(value) : std::nullopt;
	}
} // namespace

namespace pbd::session_mode
{
	bool offline_play_requested(const char* offline, const char* session) noexcept
	{
		return is_one(offline) && !is_one(session);
	}

	bool customize_requested(const char* offline, const char* session, const char* looks, const char* request) noexcept
	{
		return offline_play_requested(offline, session) && is_one(looks) && filled(request);
	}
} // namespace pbd::session_mode

namespace pbd::configuration
{
	void environment::decode()
	{
		auto& d = decoded;
		d.session = is_one(find("PBD_SESSION"));
		d.lobby_set = filled(find("PBD_SET_CHANNEL"));
		d.spectator = filled(find("PBD_SPECTATOR_CHANNEL"));
		d.match_standby = filled(find("PBD_MATCH_STANDBY_CHANNEL"));
		d.peer_role = filled(find("PBD_PEER_ROLE"));
		d.replay_game = filled(find("PBD_REPLAY_V2_GAME"));
#ifdef PBD_DIAGNOSTIC_BUILD
		d.session_replay = filled(find("PBD_SESSION_REPLAY"));
#endif
		d.practice_rewind = is_one(find("PBD_PRACTICE_REWIND"));
		d.spectator_capsule_start = is_one(find("PBD_SPECTATOR_NATIVE_2"));
		d.spectator_paired_start = is_one(find("PBD_SPECTATOR_NATIVE_3"));
		d.offline_play = session_mode::offline_play_requested(find("PBD_OFFLINE_PLAY"), find("PBD_SESSION"));
		d.customize = session_mode::customize_requested(find("PBD_OFFLINE_PLAY"), find("PBD_SESSION"), find("PBD_CUSTOM_LOOKS"),
			find("PBD_CUSTOMIZE_REQUEST"));
		const char* clock = find("PBD_BATTLE_CLOCK");
		d.battle_clock = filled(clock) && std::string_view(clock) != "0";
		const char* measurement = find("PBD_MEASUREMENT");
		d.measured = !(measurement && std::string_view(measurement) == "0");
		d.rollback_input = filled(find_native("PBD_UPDATE_TAPE")) || filled(find_native("PBD_UPDATE_TRACE"));
		d.fight_timing = d.session && is_one(find("PBD_PEER_LIVE")) && (d.lobby_set || d.match_standby);
		const auto* tags = find_native("PBD_PRESENT_IDENTITY_QUEUE_TAG");
		// A fixed match releases its picture only on a verified VS or battle flip. Standby can bind either kind of set.
		d.queue_tags = d.fight_timing || d.match_standby || (d.lobby_set && is_one(find("PBD_LOBBY_PRESELECT"))) ||
		               (tags && env::is(tags, "1"));
		d.game_host = copy(find("PBD_GAME_HOST"));
		d.quiet_window = copy(find("PBD_QUIET_WINDOW"));
		d.ordinary_output = path("PBD_ORDINARY_OUTPUT");
	}

	environment::environment()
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

	std::optional<std::string> environment::read_utf8(std::string_view name) const
	{
		const auto* value = find_native(name);
		return value ? std::optional(env::to_utf8(std::filesystem::path(value))) : std::nullopt;
	}

	std::filesystem::path environment::path(std::string_view name) const
	{
		const auto* value = find_native(name);
		return value ? std::filesystem::path(value) : std::filesystem::path{};
	}

	std::filesystem::path environment::local_path(std::string_view name) const
	{
		auto value = path(name);
		const auto& native = value.native();
		const bool share = native.size() >= 2 && native[0] == native[1] && (native[0] == '\\' || native[0] == '/');
		return value.is_absolute() && !share ? value : std::filesystem::path{};
	}

	std::string environment::utf8_path(std::string_view name) const
	{
		return env::to_utf8(path(name));
	}

	namespace
	{
		const environment& publish(bool for_boot)
		{
			// Serialized, so the last snapshot published also reads the last change made to the environment.
			static std::mutex capturing;
			std::lock_guard lock(capturing);
			auto& published = detail::published;
			// Readers may keep a pointer even through another boot or static teardown. Keep one stable node per
			// distinct environment; an equal candidate was never published and can be discarded immediately.
			static auto& retained = *new std::set<environment>;
			const auto* snapshot = &*retained.emplace().first;
			if (published.current.load(std::memory_order_relaxed) != snapshot)
				published.current.store(snapshot, std::memory_order_release);
			if (for_boot)
				published.boot.store(snapshot, std::memory_order_release);
			return *snapshot;
		}
	} // namespace

	const environment& capture()
	{
		return publish(false);
	}

	const environment& capture_boot()
	{
		return publish(true);
	}
} // namespace pbd::configuration
