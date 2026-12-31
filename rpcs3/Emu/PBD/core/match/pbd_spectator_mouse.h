#pragma once

#include <array>
#include <cstdint>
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
		bool chat = false; // drawn with the chat open
		void add(const target& next) noexcept;
	};

	struct click
	{
		kind what = kind::button;
		std::uint32_t value = 0;
		bool chat = false; // the chat was open on the screen it pressed
	};

	// A screen without controls drops clicks not yet read, so none acts on whatever shows next.
	void publish(const layout& next);
	bool active();

	// The pointer at (x, y) over the picture (left, top, width, height), all in window pixels. True while it is over a
	// control; `press` then queues that control's click. Elsewhere on a picture without controls a press brings them back.
	// The press that brought the game window forward (`focusing`, pbd::watch_view::focus_clicks) never changes the view: it
	// still works the other controls, but not the bar's HUD or the picture.
	bool pointer(float x, float y, float width, float height, bool press, float left = 0, float top = 0, bool focusing = false);
	std::optional<click> take();
} // namespace pbd::spectator::mouse
