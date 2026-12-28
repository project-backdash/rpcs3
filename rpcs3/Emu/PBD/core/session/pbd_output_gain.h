#pragma once

#include "Emu/PBD/core/display/pbd_held_presentation.h"

#include <algorithm>
#include <atomic>
#include <cstdint>

// The output volume, applied after cellAudio's mix by a gate that opens at play and ramps on every change; only the
// host buffer is scaled, so nothing the game reads changes.
namespace pbd::output_gain
{
	bool initially_visible(const char* host, const char* quiet) noexcept;
	// cellAudio always mixes at 48 kHz.
	inline constexpr std::uint32_t mix_rate = 48000;
	// A mute falls quickly, a restore or a louder step rises gently, and the first rise after the gate opens is a fade-in.
	inline constexpr std::uint32_t fall_ms = 20;
	inline constexpr std::uint32_t rise_ms = 250;
	inline constexpr std::uint32_t fade_in_ms = 1500;

	inline constexpr std::uint32_t frames_in(std::uint32_t ms)
	{
		return std::max<std::uint32_t>(1, mix_rate / 1000 * ms);
	}

	// The player's volume is clamped to 0..200: gain is squared up to 100 and linear above it.
	inline constexpr float level(int volume)
	{
		const float fraction = static_cast<float>(std::clamp(volume, 0, 200)) / 100.0f;
		return fraction <= 1.0f ? fraction * fraction : fraction;
	}

	class gate
	{
	public:
		explicit gate(pbd::held_presentation::lifecycle* presentation = nullptr, bool visible = true) noexcept
			: m_presentation(presentation), m_visible(visible) {}
		// A hide takes effect even if no audio block runs before the next show: the next block starts from silence.
		void visible(bool value) noexcept;
		bool visible() const noexcept
		{
			return m_visible.load(std::memory_order_acquire);
		}
		// Lets the output rise; its first rise takes fade_ms. Only the first call counts: the gate never closes again.
		void open(std::uint32_t fade_ms) noexcept;

		bool opened() const noexcept
		{
			return m_fade_ms.load(std::memory_order_acquire) != 0;
		}

		// The first frame shown. A run where PBD supplies input opens the gate at its first live boundary, so a waiting
		// game or loading replay stays silent.
		void first_frame(bool input_hook) noexcept;

		// Scales `frames` frames of `channels` interleaved samples toward `target`, one gain step per frame. Called by the
		// audio thread only. At a settled gain of 1 the samples are left exactly as mixed.
		void apply(float* samples, std::uint32_t channels, std::uint32_t frames, float target) noexcept;

	private:
		pbd::held_presentation::lifecycle* const m_presentation;
		std::atomic<bool> m_visible;
		// Hides so far (any thread) and the count the audio thread has applied.
		std::atomic<std::uint32_t> m_hides{0};
		std::uint32_t m_seen_hides = 0;
		// 0 while shut; otherwise the length of the first rise.
		std::atomic<std::uint32_t> m_fade_ms{0};
		// Audio thread only: the gain of the last frame, where it is heading, its step per frame and the frames left.
		float m_gain = 0.0f, m_target = 0.0f, m_step = 0.0f;
		std::uint32_t m_left = 0;
		// The first rise after opening has reached a gain above 0.
		bool m_risen = false;

		// A new target starts a straight ramp from the current gain that ends on it exactly, after fall_ms going down and
		// rise_ms going up (the fade-in for the first rise).
		void retarget(float goal, std::uint32_t fade) noexcept;
	};

	// The emulator's one output. It lives as long as the process, so a game that boots again keeps it open.
	gate& output() noexcept;
} // namespace pbd::output_gain
