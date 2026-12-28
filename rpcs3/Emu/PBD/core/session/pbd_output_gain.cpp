#include "Emu/PBD/core/session/pbd_output_gain.h"

#include "Emu/PBD/core/session/pbd_session_mode.h"

namespace pbd::output_gain
{
	bool initially_visible(const char* host, const char* quiet) noexcept
	{
		return !(host && *host) && !(quiet && std::string_view(quiet) == "1");
	}

	void gate::visible(bool value) noexcept
	{
		if (!value)
			m_hides.fetch_add(1, std::memory_order_acq_rel);
		m_visible.store(value, std::memory_order_release);
	}

	void gate::open(std::uint32_t fade_ms) noexcept
	{
		std::uint32_t closed = 0;
		m_fade_ms.compare_exchange_strong(closed, std::max<std::uint32_t>(1, fade_ms), std::memory_order_acq_rel);
	}

	void gate::first_frame(bool input_hook) noexcept
	{
		if (!input_hook)
			open(fade_in_ms);
	}

	void gate::apply(float* samples, std::uint32_t channels, std::uint32_t frames, float target) noexcept
	{
		const std::uint32_t hides = m_hides.load(std::memory_order_acquire);
		const bool shut = !m_visible.load(std::memory_order_acquire) || (m_presentation && m_presentation->hold_audio());
		if (shut || hides != m_seen_hides)
		{
			m_gain = m_target = m_step = 0.0f;
			m_left = 0;
			m_risen = false;
			m_seen_hides = hides;
		}
		if (shut)
		{
			std::fill(samples, samples + channels * frames, 0.0f);
			return;
		}
		const std::uint32_t fade = m_fade_ms.load(std::memory_order_acquire);
		retarget(fade ? std::max(target, 0.0f) : 0.0f, fade);
		std::uint32_t frame = 0;
		for (; frame < frames && m_left; ++frame)
		{
			// Measured back from the target rather than summed, so rounding never builds up and the last frame lands
			// on the target exactly.
			m_gain = m_target - static_cast<float>(--m_left) * m_step;
			for (std::uint32_t channel = 0; channel < channels; ++channel)
				samples[frame * channels + channel] *= m_gain;
		}
		if (!m_left && m_gain > 0.0f)
			m_risen = true;
		if (m_presentation && frames && channels && fade && !m_left)
			m_presentation->audio(m_gain);
		if (frame == frames || m_gain == 1.0f)
			return;
		const std::uint32_t rest = (frames - frame) * channels;
		float* const from = samples + frame * channels;
		if (m_gain == 0.0f)
			std::fill(from, from + rest, 0.0f);
		else
			for (std::uint32_t i = 0; i < rest; ++i)
				from[i] *= m_gain;
	}

	void gate::retarget(float goal, std::uint32_t fade) noexcept
	{
		if (goal == m_target)
			return;
		m_target = goal;
		if (goal == m_gain)
		{
			m_left = 0;
			return;
		}
		m_left = frames_in(goal < m_gain ? fall_ms : m_risen ? rise_ms :
															   fade);
		m_step = (goal - m_gain) / static_cast<float>(m_left);
	}

	gate& output() noexcept
	{
		static gate value(&pbd::held_presentation::output(),
			initially_visible(pbd::session_mode::game_host_text(), pbd::session_mode::quiet_window_text()));
		return value;
	}
} // namespace pbd::output_gain
