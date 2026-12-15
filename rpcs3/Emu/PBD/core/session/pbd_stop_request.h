#pragma once

#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

#include <atomic>
#include <filesystem>
#include <system_error>

// The launcher's STOP for a command-line run. Exactly one reader answers it at a time and the flag file stays until the
// run ends, so nothing is missed at a hand-over.
namespace pbd::stop_request
{
	// STOP also belongs to boot: no guest boundary or render window needs to exist to read the launcher's request.
	inline bool requested()
	{
		const auto file = configuration::current().path("PBD_STOP_FILE");
		std::error_code error;
		return !file.empty() && std::filesystem::exists(file, error);
	}

	enum class owner : unsigned
	{
		none,    // no boot with PBD_STOP_FILE has started
		loading, // a boot is on the main thread's stack: its own checks answer STOP
		watch,   // the boot returned: the boot watch answers STOP
		session, // the session's reader answers STOP; the boot watch has retired
		ended,   // the boot watch took STOP and the run is ending
	};

	// A boot on the main thread, the boot watch on the Qt main thread and the session's reader hand STOP over through `holder`.
	struct hand_over_state
	{
		std::atomic<owner> holder{owner::none};
		// The command-line shell's start for its main-thread timer, which looks with watch_step until it retires. A start
		// from another thread must post to the timer's thread.
		std::atomic<void (*)()> watch_starter{nullptr};
	};
	namespace detail
	{
		inline hand_over_state shared;
	}

	inline std::atomic<owner>& holder() noexcept
	{
		return detail::shared.holder;
	}
	inline std::atomic<void (*)()>& watch_starter() noexcept
	{
		return detail::shared.watch_starter;
	}

	// A boot from a stopped emulator while PBD_STOP_FILE is set, for as long as it is on the main thread's stack. A stopped
	// emulator has no session left, so the boot watch answers STOP again until this boot's session takes it.
	class boot_scope
	{
	public:
		explicit boot_scope(bool fresh)
			: m_active(fresh && !configuration::current().path("PBD_STOP_FILE").empty())
		{
			if (!m_active)
				return;
			holder().store(owner::loading);
			if (const auto start = watch_starter().load())
				start();
		}
		~boot_scope()
		{
			// The boot's session may already hold STOP: its threads run before the boot returns.
			auto expected = owner::loading;
			if (m_active)
				holder().compare_exchange_strong(expected, owner::watch);
		}
		boot_scope(const boot_scope&) = delete;
		boot_scope& operator=(const boot_scope&) = delete;

	private:
		bool m_active;
	};

	// Where a session's reader starts. True when it answers STOP from here on. False only when the boot watch already took STOP
	// and is ending the run: the session must not read STOP then, and meets that teardown as it meets any emulation stop.
	inline bool hand_over() noexcept
	{
		auto state = holder().load();
		while (state == owner::loading || state == owner::watch)
			if (holder().compare_exchange_weak(state, owner::session))
				return true;
		return state != owner::ended;
	}

	// The STOP file a session's reader polls, taken over from the boot watch; empty when there is none for it to read.
	inline std::filesystem::path session_path()
	{
		return hand_over() ? configuration::current().path("PBD_STOP_FILE") : std::filesystem::path{};
	}

	enum class watch_action
	{
		wait,   // keep watching
		retire, // stop watching and do nothing: the session answers STOP, or the run already ends through the watch
		join,   // STOP taken: a teardown already in flight ends the run
		quit,   // STOP taken with nothing booted
		kill,   // STOP taken with a boot loaded or running: native teardown
	};

	// One look by the boot watch, given the emulator's state now.
	inline watch_action watch_step(bool stopped, bool stopping)
	{
		const auto state = holder().load();
		// Never tear down fixed objects from a callback reentered during their construction.
		if (state == owner::loading)
			return watch_action::wait;
		if (state != owner::watch)
			return watch_action::retire;
		if (!requested())
			return watch_action::wait;
		// Fails only when the session took STOP since the load above; its reader answers it then.
		auto expected = owner::watch;
		if (!holder().compare_exchange_strong(expected, owner::ended))
			return watch_action::retire;
		if (stopping)
			return watch_action::join;
		return stopped ? watch_action::quit : watch_action::kill;
	}
} // namespace pbd::stop_request
