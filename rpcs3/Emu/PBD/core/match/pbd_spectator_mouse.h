#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>

// The watcher's screen answers the mouse: a click on a drawn control presses that control's button, reaching the
// launcher as a pad event and never the game.
namespace pbd::spectator::mouse
{
	enum class kind : std::uint8_t
	{
		button,  // value: the control's pad bit
		tab,     // value: the chat tab's index; reached with L1/R1 presses
		picture, // the picture itself, while the view hides the controls: they come back
		view     // value: the HUD button's pad bit; the bar's HUD, which changes the view
	};

	struct target
	{
		float x = 0, y = 0, width = 0, height = 0;
		kind what = kind::button;
		std::uint32_t value = 0;
		bool contains(float px, float py) const noexcept
		{
			return width > 0 && height > 0 && px >= x && py >= y && px < x + width && py < y + height;
		}
	};

	struct layout
	{
		std::uint32_t count = 0;
		std::array<target, 24> targets{};
		// The view hides the controls: a click on no control is a click on the picture.
		bool picture = false;
		void add(const target& next) noexcept
		{
			if (count < targets.size())
				targets[count++] = next;
		}
	};

	struct click
	{
		kind what = kind::button;
		std::uint32_t value = 0;
	};

	struct shared_state
	{
		std::mutex mutex;
		layout current;
		std::deque<click> pending;
	};
	inline shared_state& state()
	{
		static shared_state value;
		return value;
	}

	// A screen without controls drops clicks not yet read, so none acts on whatever shows next.
	inline void publish(const layout& next)
	{
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		if (!next.count && !next.picture)
			shared.pending.clear();
		shared.current = next;
	}

	inline bool active()
	{
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		return shared.current.count != 0 || shared.current.picture;
	}

	// The pointer at (x, y) in the game viewport (left, top, width, height), all in window pixels. True while it is over a
	// control; `press` then queues that control's click. Elsewhere on a picture without controls a press brings them back.
	// The press that brought the game window forward (`focusing`, pbd::watch_view::focus_clicks) never changes the view: it
	// still works the other controls, but not the bar's HUD or the picture.
	inline bool pointer(float x, float y, float width, float height, bool press, float left = 0, float top = 0, bool focusing = false)
	{
		if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(width) || !std::isfinite(height) || !std::isfinite(left) ||
			!std::isfinite(top) || width <= 0 || height <= 0)
			return false;
		const float px = (x - left) * 1280.f / width, py = (y - top) * 720.f / height;
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		for (std::uint32_t i = 0; i < shared.current.count; ++i)
		{
			const auto& control = shared.current.targets[i];
			if (!control.contains(px, py))
				continue;
			if (press && !(focusing && control.what == kind::view) && shared.pending.size() < 8)
				shared.pending.push_back({control.what, control.value});
			return true;
		}
		if (press && !focusing && shared.current.picture && px >= 0.f && py >= 0.f && px < 1280.f && py < 720.f && shared.pending.size() < 8)
			shared.pending.push_back({kind::picture, 0});
		return false;
	}

	inline std::optional<click> take()
	{
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		if (shared.pending.empty())
			return std::nullopt;
		const click next = shared.pending.front();
		shared.pending.pop_front();
		return next;
	}
} // namespace pbd::spectator::mouse
