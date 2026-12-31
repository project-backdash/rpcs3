#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

// The HUD button of replays and spectating: which of PBD's own layers draw over the watched game.
//
// Two groups change with it. Overlay is who plays and the set score: the score strip, VS cards over the visible game, the Ranked
// placement pill over a replay's intro and the older launchers' status band. Controls is the viewer's tools: the bottom
// scrim with the control bar and its readout, the chat preview, the input histories and frame data, and the paused mark.
// Whatever is open or in progress always draws: menus, dialogs, the take-control prompts, the fast-forward band, the
// leave countdown, a watch's cover and its VS cards, a turn, an open chat, the launcher's notices, in-game Settings, the clip toast and
// the placement plate (it stands in for the game's own plate). The game's own HUD is never touched.
//
// The view changes drawing only. Nothing the game runs, no input it is given, no replay tick and nothing reported for the
// watched match reads it.
namespace pbd::watch_view
{
	enum class view : std::uint8_t
	{
		full,     // both groups
		overlay,  // names and score only: a clean look for recordings
		controls, // the viewer's tools only
		clean     // neither: the game's own HUD alone
	};
	inline constexpr std::uint32_t view_count = 4;

	// One press: Full, Overlay, Controls, Clean, then Full again.
	constexpr view next(view v) noexcept
	{
		return static_cast<view>((static_cast<std::uint32_t>(v) + 1) % view_count);
	}

	// The names saved in the launcher's settings.
	constexpr std::string_view name(view v) noexcept
	{
		switch (v)
		{
		case view::overlay: return "overlay";
		case view::controls: return "controls";
		case view::clean: return "clean";
		case view::full: break;
		}
		return "full";
	}

	// A saved name back; anything else is Full.
	constexpr view parse(std::string_view text) noexcept
	{
		for (std::uint32_t i = 0; i < view_count; ++i)
			if (name(static_cast<view>(i)) == text)
				return static_cast<view>(i);
		return view::full;
	}

	constexpr bool overlay_on(view v) noexcept
	{
		return v == view::full || v == view::overlay;
	}
	constexpr bool controls_on(view v) noexcept
	{
		return v == view::full || v == view::controls;
	}
	constexpr bool cards_on(view v, bool over_cover) noexcept
	{
		return over_cover || overlay_on(v);
	}

	// Only a replay's viewer and a Watch or Analyze watch use the view. A broadcast draws as its launcher setting says (its
	// score strip is the broadcast's scoreboard), and Practice and the player's own sets draw as they always do.
	constexpr bool applies(bool viewer, bool watching, bool broadcast) noexcept
	{
		return !broadcast && (viewer || watching);
	}
	constexpr view effective(view v, bool applied) noexcept
	{
		return applied ? v : view::full;
	}

	// game.watchView in the launcher's saved settings (PBD_GAME_SETTINGS_JSON); Full when it is absent or unknown.
	view saved(std::string_view settings);

	// A game held ready before the player's last press was saved still starts from what was saved when it booted, so the
	// launcher hands it the saved view as it binds the held game to a replay or a set: watch-view.json in the held game's
	// channel folder, written before the bind, {"schema":"pbd-watch-view-1","view":"clean"}. Exactly those two fields and one
	// of the four names; anything else is ignored and the view stays as the game started.
	inline constexpr std::string_view file_name = "watch-view.json";
	std::optional<view> handed(std::string_view text);

	// The view of this run. Only the start-up read, the handed view and the player write it; each overlay reads it once per
	// compose, so all of its layers agree, and rebuilds when the revision moves.
	struct state
	{
		std::atomic<std::uint8_t> value{0};
		std::atomic<std::uint64_t> revision{0};
		std::atomic<bool> started{false}, changed{false};
	};
	namespace detail
	{
		inline state shared;

		void store(state& s, view v) noexcept;
	} // namespace detail

	view current(const state& s = detail::shared) noexcept;
	std::uint64_t revision(const state& s = detail::shared) noexcept;
	// Changed by the player in this run. The settings carry it from then on, even when it is back at the start value.
	bool changed(const state& s = detail::shared) noexcept;

	// The value this run starts with, set once when a replay's viewer or a watch is configured, before its first frame is
	// drawn, so a saved Clean never shows the controls first. A later call, or one after the player's press, changes nothing.
	void start(view saved_view, state& s = detail::shared) noexcept;
	void start_from_environment(state& s = detail::shared);
	void bind_view(const std::filesystem::path& root, state& s = detail::shared) noexcept;

	// After the old guest ends, keep the view as a fallback but let the next bind replace it.
	void next_game(state& s = detail::shared) noexcept;

	// The view handed to a held game at bind. It is the launcher's saved value, not a change of this run's.
	void hand(view v, state& s = detail::shared) noexcept;

	// The HUD button: the next view.
	void cycle(state& s = detail::shared) noexcept;

	// A click on the picture while the view hides the controls: everything comes back.
	void show_all(state& s = detail::shared) noexcept;

	// An absent set leaves only the name tabs and crest. A zero length keeps the score blocks, even at 0-0, but leaves
	// the FIRST TO caption off the crest.
	struct strip
	{
		std::string left_name, right_name;
		std::optional<std::uint32_t> first_to{};
		std::uint32_t left_score = 0, right_score = 0;
		bool scored() const noexcept
		{
			return first_to.has_value();
		}
		bool drawn() const noexcept
		{
			return scored() || !left_name.empty() || !right_name.empty();
		}
		bool operator==(const strip&) const = default;
	};

	// A click that only brings the game window forward is not a click on the picture. Each pointer event notes whether the
	// window had the focus; a press counts only when the window already had it at the pointer event before. The pointer
	// passing over a window in the background reads unfocused, so the press that brings it forward does not count, whichever
	// arrives first, the focus or the press. A lost focus reads as unfocused until the pointer moves over the window again,
	// so the first press after coming back by the keyboard counts only once the pointer has moved.
	class focus_clicks
	{
		bool m_focused = false;

	public:
		// Any pointer event; true when it is a press on a window that already had the focus.
		bool pointer(bool press, bool focused) noexcept;
		void lost() noexcept
		{
			m_focused = false;
		}
	};
} // namespace pbd::watch_view
