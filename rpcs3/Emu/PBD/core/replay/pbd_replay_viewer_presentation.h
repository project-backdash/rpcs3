#pragma once

#include "Emu/PBD/core/replay/pbd_replay_viewer_model.h"
#include "Emu/PBD/core/display/pbd_watch_view.h"

namespace pbd::replay_viewer
{
	// Compact bounded histories of the actual injected recorded/control words, updated once per boundary.
	struct input_run
	{
		word input = 0;
		std::uint32_t held = 0;
	};
	inline constexpr std::size_t history_rows = 16; // Matches the Practice history so both use one renderer.
	struct command_history
	{
		std::array<input_run, history_rows> rows{};
		std::uint32_t boundary = ~0u;
		void update(std::uint32_t index, word input) noexcept;
	};
	struct snapshot
	{
		std::uint32_t enabled = 0, menu = 0, choice = 0, paused = 0, speed = 2, round = 0, match = 0, frame = 0, count = 0;
		pbd::replay_takeover::phase takeover = pbd::replay_takeover::phase::watching;
		std::uint32_t take_choice = 0, port = 0, frames_left = 0, fast = 0;
		bookmark_state bookmarked = bookmark_state::none;
		bool fighting = false;
		// What the Display page turned on: frame data, and each side's command history.
		bool frame_panel = false;
		std::array<bool, 2> history_shown{};
		std::array<std::uint32_t, 255> rounds{};
		std::array<std::array<input_run, history_rows>, 2> history{};
		std::array<pbd::practice::feedback, 2> fighters{};
		// The recorded names, and the set score going into this game when the launcher kept it beside the replay.
		pbd::watch_view::strip strip;
	};
	// The owner thread stores the view at each boundary; the overlay copies it as it draws.
	class shared_presentation
	{
		mutable std::mutex m_guard;
		snapshot m_view;

	public:
		// The two values the renderer's handshake and the windows read alone, without the lock. Clearing `enabled` hides the
		// viewer until the next store.
		std::atomic<std::uint32_t> enabled{0}, paused{0};

		void store(const snapshot& s) noexcept;
		snapshot load() const noexcept;
		bool blocks_mouse_binding(bool viewer_click) const noexcept;
	};
	inline shared_presentation presentation;

	struct pointer_rectangle
	{
		std::int32_t x = 0, y = 0, width = 0, height = 0;
		std::uint32_t row = pointer_none;
	};
	struct pointer_position
	{
		float x = -1, y = -1;
	};
	pointer_position pointer_coordinates(float x, float y, const pointer_rectangle& viewport) noexcept;
	// Only drawn host UI rectangles cross RSX -> Qt. Only one pending click crosses Qt -> the simulation owner.
	struct pointer_surface
	{
		std::mutex guard;
		std::array<pointer_rectangle, 12> rectangles{};
		std::uint32_t count = 0;
		std::uint64_t identity = 0;
		// The view hides the controls: a click on nothing is a click on the picture, which brings them back.
		bool picture = false;
		std::atomic<std::uint64_t> pending{0};
		void publish(const snapshot& view, const std::array<pointer_rectangle, 12>& areas, std::uint32_t size, bool hidden_controls = false);
		std::uint32_t hit(float x, float y);
		// `focusing`: this press brought the game window forward (pbd::watch_view::focus_clicks). It still works a control,
		// but it never changes the view: on the bar's HUD or on the picture it only focuses the window.
		bool press(float x, float y, bool focusing = false);
		bool back();
		std::uint32_t take(page menu, pbd::replay_takeover::phase takeover, std::uint32_t match) noexcept;
		void clear();

	private:
		std::uint32_t find(float x, float y) const;
	};
	inline pointer_surface pointer_ui;
	const char* speed_text(std::uint32_t speed);
} // namespace pbd::replay_viewer
