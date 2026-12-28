#include "Emu/PBD/core/display/pbd_settings_signals.h"

#include <utility>

namespace pbd::settings_menu
{
	std::atomic<bool>& claim() noexcept
	{
		return detail::shared.claim;
	}

	std::atomic<bool>& showing() noexcept
	{
		return detail::shared.showing;
	}

	std::atomic<bool>& pointer_captured() noexcept
	{
		return detail::shared.pointer_captured;
	}

	std::atomic<std::uint64_t>& composed_ms() noexcept
	{
		return detail::shared.composed_ms;
	}

	bool claimed() noexcept
	{
		return detail::shared.claim.load(std::memory_order_acquire);
	}

	bool blanks_port(bool claimed, bool practice, std::uint32_t port, bool dummy_playing) noexcept
	{
		return claimed && practice && (port == 0 || !dummy_playing);
	}

	bool shown() noexcept
	{
		return detail::shared.showing.load(std::memory_order_acquire);
	}

	bool pointer_owned() noexcept
	{
		return shown() || detail::shared.pointer_captured.load(std::memory_order_acquire);
	}

	void request_open() noexcept
	{
		detail::shared.open_requested.store(true, std::memory_order_release);
	}

	bool take_open_request() noexcept
	{
		return detail::shared.open_requested.exchange(false, std::memory_order_acq_rel);
	}

	void request_top_open() noexcept
	{
		detail::shared.top_open_requested.store(true, std::memory_order_release);
	}

	bool take_top_open_request() noexcept
	{
		return detail::shared.top_open_requested.exchange(false, std::memory_order_acq_rel);
	}

	void customize_start(bool customize, pad_bits::word held, pad_bits::word& previous) noexcept
	{
		const bool pressed = (held & pad_bits::start) && !(previous & pad_bits::start);
		previous = held;
		if (customize && pressed && !claimed())
		{
			detail::shared.claim.store(true, std::memory_order_release);
			request_top_open();
		}
	}

	void request_controls_open(std::string device)
	{
		{
			std::lock_guard lock(detail::shared.controls_mutex);
			detail::shared.controls_device = std::move(device);
		}
		detail::shared.controls_open_requested.store(true, std::memory_order_release);
	}

	std::optional<std::string> take_controls_open_request()
	{
		if (!detail::shared.controls_open_requested.exchange(false, std::memory_order_acq_rel))
			return std::nullopt;
		std::lock_guard lock(detail::shared.controls_mutex);
		return detail::shared.controls_device;
	}

	void request_practice_pause() noexcept
	{
		detail::shared.practice_pause_requested.store(true, std::memory_order_release);
	}

	bool take_practice_pause() noexcept
	{
		return detail::shared.practice_pause_requested.exchange(false, std::memory_order_acq_rel);
	}

	void request_practice_resume() noexcept
	{
		detail::shared.practice_resume_requested.store(true, std::memory_order_release);
	}

	bool take_practice_resume() noexcept
	{
		return detail::shared.practice_resume_requested.exchange(false, std::memory_order_acq_rel);
	}
} // namespace pbd::settings_menu
