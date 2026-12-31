#pragma once

#include "Emu/PBD/core/display/pbd_held_presentation.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace audio_output
{
	// Collection notifications can arrive while Open has no receiver. Check once on attachment too.
	class device_watch
	{
		std::atomic<bool> pending{true};

	public:
		void notify() noexcept { pending.store(true, std::memory_order_release); }

		bool changed(auto& backend)
		{
			return pending.exchange(false, std::memory_order_acq_rel) && backend.DefaultDeviceChanged();
		}
	};

	inline void detach(auto& backend)
	{
		backend.SetStateCallback(nullptr);
		backend.SetWriteCallback(nullptr);
		backend.Close();
	}

	// The voice callback owns this count under its buffer lock. Report it only after the voice stops.
	struct voice_submissions
	{
		std::uint64_t refused = 0;
		bool previous_failed = false;

		bool needs_reset(bool accepted) noexcept
		{
			if (!accepted)
				++refused;
			const bool repeated = !accepted && previous_failed;
			previous_failed = !accepted;
			return repeated;
		}
	};

	template <typename Lock, typename Close>
	bool started(int error, Lock& callback_lock, Close close)
	{
		if (!error)
			return true;

		// Closing waits for callbacks and takes the same lock.
		callback_lock.unlock();
		close(error);
		return false;
	}

	inline void acknowledge(pbd::held_presentation::lifecycle& presentation, bool accepted,
		const void* buffer, std::uint32_t bytes, bool integral) noexcept
	{
		if (!accepted || !bytes || !presentation.awaiting_audio())
			return;

		if (integral)
		{
			const auto* samples = static_cast<const std::int16_t*>(buffer);
			presentation.submitted(std::any_of(samples, samples + bytes / sizeof(*samples),
				[](std::int16_t sample) { return sample != 0; }));
		}
		else
		{
			const auto* samples = static_cast<const float*>(buffer);
			presentation.submitted(std::any_of(samples, samples + bytes / sizeof(*samples),
				[](float sample) { return std::isfinite(sample) && sample != 0.0f; }));
		}
	}
}
