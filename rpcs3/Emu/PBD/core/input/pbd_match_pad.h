#pragma once

#include <array>
#include <chrono>
#include <mutex>
#include <optional>

namespace pbd::match_pad
{
	enum class connection_result
	{
		ready,
		cancelled,
		expired
	};
	inline constexpr auto reconnect_limit = std::chrono::seconds(60);
	// How long a match start waits for a pad that went to sleep. The match then starts all the same, and the pad joins it when
	// it wakes: the other player's launcher may count its own start deadline meanwhile.
	inline constexpr auto wake_limit = std::chrono::seconds(10);
	template <typename Probe, typename Cancel, typename Wait, typename Notify, typename Now = decltype(&std::chrono::steady_clock::now)>
	connection_result await_connection(Probe connected, Cancel cancelled, Wait wait, Notify notify,
		std::chrono::milliseconds limit = reconnect_limit, Now now = std::chrono::steady_clock::now)
	{
		// Clear the notice even if a later probe throws during shutdown.
		struct notice
		{
			Notify& report;
			bool shown = false;
			~notice()
			{
				if (shown)
					report(false);
			}
		} waiting{notify};
		const auto deadline = now() + limit;
		for (;;)
		{
			if (cancelled())
				return connection_result::cancelled;
			if (connected())
				return connection_result::ready;
			if (now() >= deadline)
				return connection_result::expired;
			if (!waiting.shown)
			{
				waiting.shown = true;
				notify(true);
			}
			wait();
		}
	}
	// A match needs its port; a pad asleep behind a connected port is only given `wake_limit` to wake.
	template <typename Probe, typename Asleep, typename Cancel, typename Wait, typename Notify, typename Now = decltype(&std::chrono::steady_clock::now)>
	connection_result await_player(Probe connected, Asleep asleep, Cancel cancelled, Wait wait, Notify notify, Now now = std::chrono::steady_clock::now)
	{
		if (const auto port = await_connection(connected, cancelled, wait, notify, reconnect_limit, now); port != connection_result::ready)
			return port;
		const auto pad = await_connection([&]
			{
				return !asleep();
			},
			cancelled, wait, notify, wake_limit, now);
		return pad == connection_result::cancelled ? pad : connection_result::ready;
	}
	// A controller scan owns its port references for the whole pass, even if the guest
	// binds the right side meanwhile. Never hold the pad lock during a menu or device call.
	template <typename Ports, typename Mutex>
	Ports snapshot(const Ports& ports, Mutex& mutex)
	{
		std::lock_guard lock(mutex);
		return ports;
	}

	struct port
	{
		bool real = false, neutral = false;
	};

	// The configured device keeps its own handler and button mapping when assigned another game port.
	inline std::optional<unsigned> source(const std::array<port, 2>& ports) noexcept
	{
		for (unsigned index = 0; index < 2; ++index)
			if (ports[index].real && !ports[index].neutral && !ports[1 - index].real && ports[1 - index].neutral)
				return index;
		return {};
	}

	class assignment
	{
		std::optional<bool> m_swap;

	public:
		bool available(const std::array<port, 2>& ports) const noexcept
		{
			return !m_swap && source(ports).has_value();
		}
		bool bind(const std::array<port, 2>& ports, unsigned role) noexcept
		{
			const auto configured = source(ports);
			if (m_swap || !configured || role > 1)
				return false;
			m_swap = *configured != role;
			return true;
		}
		bool swapped() const noexcept
		{
			return m_swap.value_or(false);
		}
	};
} // namespace pbd::match_pad
