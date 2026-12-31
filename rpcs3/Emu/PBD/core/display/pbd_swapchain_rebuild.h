#pragma once

#include <cstdint>
#include <utility>
#include <vector>

// When to rebuild a swapchain the driver reports suboptimal. Reports for an unchanged window are followed a bounded
// number of times, so a driver that calls every swapchain suboptimal does not force a rebuild per flip.
namespace pbd::swapchain_rebuild
{
	constexpr std::uint32_t same_window_limit = 2;
	// About a second of frames whose acquire and present both succeeded.
	constexpr std::uint32_t clean_frames_to_follow_again = 60;

	// The queue result and the source image are independent. Neither establishes physical scan-out.
	constexpr const char* present_disposition(bool queued, bool source) noexcept
	{
		if (queued)
			return source ? "present_queue_accepted" : "present_queue_accepted_no_source_image";
		return source ? "present_queue_rejected" : "present_queue_rejected_no_source_image";
	}

	class rule
	{
		std::uint32_t m_same_window = 0; // rebuilds asked for by a suboptimal report for an unchanged window, since the last reset
		std::uint32_t m_clean = 0;       // frames in a row whose acquire and present both succeeded
		bool m_frame_clean = true;       // no suboptimal report yet for the frame being shown
		bool m_held_reported = false;

		void reset() noexcept
		{
			m_same_window = 0;
			m_clean = 0;
			m_frame_clean = true;
			m_held_reported = false;
		}

	public:
		// A rebuild starts. `suboptimal_only`: the only reason is a suboptimal report (nothing out of date or unavailable);
		// `same_window`: the window still has the size and monitor the replaced swapchain was made for.
		void rebuilding(bool suboptimal_only, bool same_window) noexcept
		{
			if (suboptimal_only && same_window)
			{
				++m_same_window;
				m_frame_clean = true;
			}
			else
				reset();
		}

		// A suboptimal report from the acquire or the present of the frame being shown. Returns whether it rebuilds the
		// swapchain; a report for a changed window is always followed by the caller.
		bool suboptimal() noexcept
		{
			m_clean = 0;
			m_frame_clean = false;
			return m_same_window < same_window_limit;
		}

		// The frame being shown was presented; `success`: the present returned success. A frame counts as clean only when its
		// acquire made no suboptimal report either, and after a run of clean frames a later report is followed again.
		void presented(bool success) noexcept
		{
			if (!success || !m_frame_clean)
				m_clean = 0;
			else if (m_clean < clean_frames_to_follow_again && ++m_clean == clean_frames_to_follow_again)
			{
				m_same_window = 0;
				m_held_reported = false;
			}
			m_frame_clean = true;
		}

		// True the first time a report is not followed since the last reset, for the one warning that says so.
		bool report_held() noexcept
		{
			return !std::exchange(m_held_reported, true);
		}

		std::uint32_t same_window_rebuilds() const noexcept
		{
			return m_same_window;
		}
	};

	// Whether the `count`th of a repeated event is logged (a result other than success, a swapchain made): the first eight,
	// then every hundredth, so an event the driver repeats on every frame stays visible without filling the log.
	constexpr bool log_status(std::uint64_t count) noexcept
	{
		return count != 0 && (count <= 8 || count % 100 == 0);
	}

	// Cleanup treats an image index as proof of ownership. A driver can write any index on failure.
	template <typename Result, typename Acquire>
	Result acquire_image(std::uint32_t& image, Result success, Result suboptimal, Acquire&& acquire)
	{
		auto candidate = image;
		const auto status = acquire(&candidate);
		if (status == success || status == suboptimal)
			image = candidate;
		return status;
	}

	// A lost window goes back to surface creation. Other driver errors keep their normal handling.
	template <typename Result, typename Check>
	bool surface_lost(Result asked, Result lost, Result& last, Check&& check)
	{
		if (asked == lost)
		{
			last = asked;
			return true;
		}
		check(asked);
		return false;
	}

	// Do not expose an incomplete image list to the renderer.
	template <typename Image, typename Query>
	std::vector<Image> images(Query query)
	{
		std::uint32_t count = 0;
		if (!query(&count, nullptr) || !count)
			return {};
		std::vector<Image> result(count);
		if (!query(&count, result.data()) || count != result.size())
			return {};
		for (const auto image : result)
			if (!image)
				return {};
		return result;
	}

	// Makes a swapchain to replace `old`, retiring it either way. A refused full-screen exclusive request is retried
	// once without it, with the retired swapchain destroyed first. Returns whether a swapchain was made.
	template <typename Handle, typename Create, typename Destroy>
	bool create_replacing(Handle old, bool exclusive, Create&& create, Destroy&& destroy)
	{
		bool made = create(exclusive, old);
		if (!made && exclusive)
		{
			if (old)
				destroy(std::exchange(old, Handle{}));
			made = create(false, Handle{});
		}
		if (old)
			destroy(old);
		return made;
	}

	// How long a flip waits for an image. The renderer draws the next frame only after this wait, so while a window that is not
	// shown keeps every image, each flip only looks again briefly. The vblank paces the game, not this wait.
	constexpr std::uint64_t image_wait_us(bool last_flip_had_none) noexcept
	{
		return last_flip_had_none ? 2'000 : 100'000;
	}

	// A replacement can itself be out of date before the first image. Leave a second loss pending for the next flip.
	class flip
	{
		bool m_replaced = false, m_polled = false;
		const std::uint64_t m_started;

	public:
		explicit flip(std::uint64_t started) noexcept : m_started(started) {}

		// Blocking acquisition and polling spend the same interval, including after a replacement.
		std::uint64_t remaining(std::uint64_t now, std::uint64_t wait) const noexcept
		{
			const auto spent = now - m_started;
			return spent < wait ? wait - spent : 0;
		}

		// Release completed presents once even when the driver spent the entire interval.
		bool poll_again(std::uint64_t now, std::uint64_t wait) noexcept
		{
			return !std::exchange(m_polled, true) || remaining(now, wait);
		}

		bool replace_on_loss() noexcept
		{
			return !std::exchange(m_replaced, true);
		}
	};

	enum class acquisition
	{
		ready, // Includes a suboptimal image, which can still be presented.
		busy,
		lost,
		unavailable,
		expired,
		stopped
	};

	// Blocking and nonblocking requests share one budget, even across a replacement.
	// Reacquire through the host each time because replacing the swapchain can replace the frame too.
	template <typename Now, typename Acquire, typename Poll, typename Replace>
	acquisition acquire_for_flip(bool polling, bool last_flip_had_none, Now now, Acquire acquire, Poll poll, Replace replace)
	{
		const auto wait = image_wait_us(last_flip_had_none);
		flip recovery(now());
		for (;;)
		{
			const auto result = acquire(polling ? 0 : recovery.remaining(now(), wait));
			if (result == acquisition::busy)
			{
				if (!recovery.poll_again(now(), wait))
					return acquisition::expired;
				polling = true;
				poll();
				continue;
			}
			if (result != acquisition::lost)
				return result;
			if (!recovery.replace_on_loss())
				return acquisition::unavailable;
			const auto replacement = replace();
			if (replacement != acquisition::ready)
				return replacement;
		}
	}

	enum class outcome
	{
		ready, // A new swapchain, or a frame that can be queued without presenting.
		refused
	};

	// The client and the surface need not finish resizing together. The driver cannot create for this
	// extent yet. With a frame left the game can keep submitting work without presenting it.
	constexpr bool extent_pending(std::uint32_t width, std::uint32_t height, std::uint32_t max_width, std::uint32_t max_height,
		std::uint32_t current_width, std::uint32_t current_height) noexcept
	{
		return !width || !height || width > max_width || height > max_height || !current_width || !current_height;
	}

	// The window has no size a swapchain could be made for, so nothing can be shown now. The game goes on with a frame to
	// submit unshown, made again when a teardown took it: it never waits inside a flip for the window.
	template <typename MakeFrame>
	outcome without_picture(bool has_frame, MakeFrame&& make_frame)
	{
		if (!has_frame)
			make_frame();
		return outcome::ready;
	}

	template <typename Rebuild>
	outcome rebuild_for_extent(bool pending, bool has_frame, Rebuild&& rebuild)
	{
		return pending && has_frame ? outcome::ready : rebuild();
	}

	// A live device can submit an unshown frame. Leave a refused swapchain for the next flip.
	template <typename Attempt, typename Stopped, typename Restore>
	bool rebuild_for_flip(Attempt&& attempt, Stopped&& stopped, Restore&& restore)
	{
		if (stopped())
			return false;
		const auto result = attempt();
		if (stopped())
			return false;
		if (result == outcome::refused)
			restore();
		return true;
	}
} // namespace pbd::swapchain_rebuild
