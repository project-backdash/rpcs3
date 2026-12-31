#include "Emu/PBD/core/session/pbd_stop_request.h"

#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

#include <mutex>
#include <system_error>
#include <utility>

namespace pbd::stop_request
{
	namespace
	{
		enum class owner : unsigned
		{
			none,    // no boot with PBD_STOP_FILE has started
			loading, // a boot is on the main thread's stack: its own checks answer STOP
			watch,   // the boot returned: the boot watch answers STOP
			session, // the session answers STOP, even if the shell timer reads the file
			ended,   // the boot watch took STOP and the run is ending
		};

		// A boot on the main thread, the boot watch on the Qt main thread and the session's reader hand STOP over through `holder`.
		struct hand_over_state
		{
			std::atomic<owner> holder{owner::none};
			// The command-line shell's start for its main-thread timer, which looks with watch_step until it retires. A start
			// from another thread must post to the timer's thread.
			std::atomic<void (*)()> watch_starter{nullptr};
			std::mutex poll_mutex;
			session_file* poll = nullptr;
		};

		hand_over_state shared;

		std::atomic<owner>& holder() noexcept
		{
			return shared.holder;
		}
	} // namespace

	bool requested()
	{
		const auto file = configuration::current().path("PBD_STOP_FILE");
		std::error_code error;
		return !file.empty() && std::filesystem::is_regular_file(file, error);
	}

	std::atomic<void (*)()>& watch_starter() noexcept
	{
		return shared.watch_starter;
	}

	boot_scope::boot_scope(bool fresh)
		: m_active(fresh && !configuration::current().path("PBD_STOP_FILE").empty())
	{
		if (!m_active)
			return;
		holder().store(owner::loading);
		if (const auto start = watch_starter().load())
			start();
	}

	boot_scope::~boot_scope()
	{
		// The boot's session may already hold STOP: its threads run before the boot returns.
		auto expected = owner::loading;
		if (m_active)
			holder().compare_exchange_strong(expected, owner::watch);
	}

	bool hand_over() noexcept
	{
		auto state = holder().load();
		while (state == owner::loading || state == owner::watch)
			if (holder().compare_exchange_weak(state, owner::session))
				return true;
		return state != owner::ended;
	}

	std::filesystem::path session_path()
	{
		return hand_over() ? configuration::current().path("PBD_STOP_FILE") : std::filesystem::path{};
	}

	void session_file::name(std::filesystem::path path)
	{
		m_path = std::move(path);
		m_named.store(!m_path.empty(), std::memory_order_release);
	}

	void session_file::look() noexcept
	{
		std::error_code error;
		if (named() && !written() && std::filesystem::is_regular_file(m_path, error))
			m_written.store(true, std::memory_order_release);
	}

	session_poll::session_poll(session_file& file)
		: m_file(file)
	{
		{
			std::lock_guard lock(shared.poll_mutex);
			shared.poll = &file;
		}
		if (const auto start = watch_starter().load())
		{
			try
			{
				start();
			}
			catch (...)
			{
				// The record writer also polls between writes.
			}
		}
	}

	session_poll::~session_poll()
	{
		std::lock_guard lock(shared.poll_mutex);
		if (shared.poll == &m_file)
			shared.poll = nullptr;
	}

	watch_action watch_step(bool stopped, bool stopping)
	{
		const auto state = holder().load();
		// Never tear down fixed objects from a callback reentered during their construction.
		if (state == owner::loading)
			return watch_action::wait;
		if (state == owner::session || state == owner::none)
		{
			// The writer may start before the first boundary names the file.
			std::lock_guard lock(shared.poll_mutex);
			if (!shared.poll)
				return watch_action::retire;
			shared.poll->look();
			return watch_action::wait;
		}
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
