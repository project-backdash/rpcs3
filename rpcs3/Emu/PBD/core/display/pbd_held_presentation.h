#pragma once

#include "Emu/PBD/core/rollback/pbd_frame_tags.h"

#include <atomic>
#include <chrono>
#include <cstdint>

// Host presentation only. A held game never changes guest sound, timing or the player's volume.
namespace pbd::held_presentation
{
	enum class purpose
	{
		none,
		replay,
		match,
		local,
		conflict
	};

	purpose requested(const char* replay, const char* match, const char* set = nullptr, const char* preselect = nullptr) noexcept;

	class lifecycle
	{
		enum class phase : unsigned
		{
			disabled,
			holding,
			loading,
			playing,
			ended
		};
		const purpose m_purpose;
		std::atomic<phase> m_phase;
		std::atomic<std::uint64_t> m_picture{0}, m_audio{0}, m_boundary{0};
		std::atomic<float> m_gain{0}, m_mixed_gain{0};
		std::atomic<bool> m_mixed{false};
		std::atomic<std::uint64_t> m_swaps{0};
		std::atomic<bool> m_parked{false};
		std::atomic<bool> m_wait_vs{true}, m_watching{false};
		std::atomic<bool> m_given{false};
		const std::chrono::steady_clock::time_point m_origin = std::chrono::steady_clock::now();

		std::uint64_t elapsed() const noexcept;
		// The picture of a match with fixed picks stays hidden until its versus screen.
		bool waits_for_vs() const noexcept
		{
			return m_purpose == purpose::match && m_wait_vs.load(std::memory_order_acquire);
		}
		bool open(std::uint64_t boundary) noexcept;

	public:
		explicit lifecycle(purpose held) noexcept : m_purpose(held), m_phase(held == purpose::none ? phase::disabled : phase::holding) {}
		bool active() const noexcept
		{
			return m_phase.load(std::memory_order_acquire) != phase::disabled;
		}
		void park(bool value) noexcept
		{
			m_parked.store(value, std::memory_order_release);
		}
		// Called after all guest and rendering threads have joined, before a fresh checkpoint load.
		void rearm() noexcept;
		bool parked() const noexcept
		{
			return m_parked.load(std::memory_order_acquire);
		}
		bool can_show() const noexcept;
		// Whether the game has been given what it was held for. A standby watcher's output is never held, so its bind says so.
		bool given() const noexcept
		{
			return m_given.load(std::memory_order_acquire);
		}
		void give() noexcept
		{
			m_given.store(true, std::memory_order_release);
		}
		// The held game was given its replay or match; false when it is held for something else.
		bool bound(purpose use = purpose::replay, bool wait_for_vs = true) noexcept;
		// Fixed picks conceal the checkpoint select; a lobby with in-game picks must show it.
		bool bound_match(bool fixed_picks) noexcept
		{
			return bound(purpose::match, fixed_picks);
		}
		bool bound_watch() noexcept
		{
			if (!bound(purpose::match, false))
				return false;
			m_watching.store(true, std::memory_order_release);
			return true;
		}
		bool watching() const noexcept
		{
			return m_watching.load(std::memory_order_acquire);
		}
		void play(std::uint64_t boundary) noexcept;
		// A presented picture; `image`: it came from the game and not from an overlay alone.
		bool play_image(const pbd::frame_presentation::frame_tag_queue::record& token, std::uint64_t epoch, bool image) noexcept;
		// Called only after a real image's successful present to a visible window, never an overlay-only flip.
		void picture(bool visible) noexcept;
		bool hold_audio() const noexcept;
		// The mixer and output-device callback acknowledge separately: queued or rejected sound is not ready.
		void audio(float gain) noexcept;
		bool awaiting_audio() const noexcept
		{
			return active() && !hold_audio() && m_mixed.load(std::memory_order_acquire) && !m_audio.load(std::memory_order_acquire);
		}
		void submitted(bool signal) noexcept;
		bool ready() const noexcept;
		void swapped() noexcept;
		std::uint64_t swaps() const noexcept
		{
			return m_swaps.load(std::memory_order_acquire);
		}
		std::uint64_t picture_us() const noexcept
		{
			return m_picture.load(std::memory_order_acquire);
		}
		std::uint64_t audio_us() const noexcept
		{
			return m_audio.load(std::memory_order_acquire);
		}
		std::uint64_t boundary() const noexcept
		{
			return m_boundary.load(std::memory_order_acquire);
		}
		float gain() const noexcept
		{
			return m_gain.load(std::memory_order_acquire);
		}
		void end() noexcept;
	};

	lifecycle& output() noexcept;

	// The launcher runs this game out of sight and has given it nothing yet: nobody is there to answer a window.
	bool standing_by(const lifecycle& held) noexcept;
} // namespace pbd::held_presentation
