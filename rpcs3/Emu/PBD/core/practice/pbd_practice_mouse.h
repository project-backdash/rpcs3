#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>

namespace pbd::practice::mouse
{
	// The renderer supplies its actual hit rectangles. Pointer actions retain that menu's identity until the
	// input boundary handles them, so an old click cannot choose a row on a replacement page or recording.
	struct scope
	{
		std::uint64_t generation = 0;
		std::uint32_t context = 0;
		std::uint64_t emulation = 0;
		std::uint64_t revision = 0;
		// The high half names the focused frequency picker. Ordinary row and wheel actions belong to the whole page.
		static constexpr std::uint32_t page_mask = 0xffff;
		bool same_page(const scope& other) const noexcept
		{
			return generation == other.generation && emulation == other.emulation && revision == other.revision &&
				   (context & page_mask) == (other.context & page_mask);
		}
		bool operator==(const scope&) const = default;
	};
	// Mouse actions on the Practice menu, dropdowns and control bar prompts.
	enum class action : std::uint8_t
	{
		hover_row,
		choose_row,
		choose_page,
		scroll,
		hover_option,
		choose_option,
		dismiss,
		frequency,
		prompt,
		back
	};
	struct command
	{
		scope owner;
		action kind = action::hover_row;
		std::uint32_t value = 0;
	};
	struct rectangle
	{
		float x = 0, y = 0, width = 0, height = 0;
		std::uint32_t value = 0;
		bool contains(float px, float py) const noexcept
		{
			return width > 0 && height > 0 && px >= x && py >= y && px < x + width && py < y + height;
		}
	};
	// A clickable control-bar group. A pair can publish one target per key; both name the same group for hover.
	struct prompt_target
	{
		rectangle area;
		std::uint32_t group = 0;
	};
	struct layout
	{
		scope owner;
		bool active = false;
		std::uint32_t row_count = 0, page_count = 0, option_count = 0, stepper_count = 0, prompt_count = 0;
		// While a dropdown is open only its options and the control bar answer the pointer, as only they do the pad.
		bool modal = false;
		// One rectangle per row a native Practice page can show and per rail category.
		std::array<rectangle, 15> rows{};
		std::array<rectangle, 8> pages{};
		// One per option an open dropdown can show.
		std::array<rectangle, 15> options{};
		std::array<rectangle, 2> steppers{};
		// Up to eight control-bar groups, with room for split pairs.
		std::array<prompt_target, 12> prompts{};
	};
	// The Practice session publishes the layout from the owner thread; the window's input on the Qt main thread queues
	// clicks and marks the buttons a menu click owns, which the pad handlers read.
	struct shared_state
	{
		std::mutex mutex;
		layout current;
		std::deque<command> pending;
		int hovered_page = -1;
		int hovered_prompt = -1;
		// A click that resumes/closes the menu owns its release too. Neither release nor intervening motion
		// should enter a mouse-bound attack or gyro after the emulation boundary has already resumed the game.
		std::atomic<bool> captured_buttons{false};
	};
	shared_state& state();
	std::atomic<bool>& captured_buttons() noexcept;
	void publish(const layout& next);
	// The pointer moved or clicked at x, y of a window that shows the menu in the given area. Returns whether the menu took it.
	bool pointer(float x, float y, float width, float height, bool click, float left = 0, float top = 0);
	void wheel(bool previous);
	void back();
	int hovered_page(scope owner);
	int hovered_prompt(scope owner);
	std::optional<command> take(scope owner);
} // namespace pbd::practice::mouse
