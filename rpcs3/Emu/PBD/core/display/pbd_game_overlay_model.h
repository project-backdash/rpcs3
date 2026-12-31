#pragma once

// Host-owned in-game menus for Practice, replay and lobby flows. The owner thread validates the launcher's command file
// and publishes an immutable copy for the overlay; no guest state crosses this interface.

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string>

namespace pbd::game_overlay
{
	bool hold_live(std::uint64_t now_ns, std::uint64_t polled_ns) noexcept;

	// Native Practice pages carry up to fifteen rows; launcher files keep their own eight-row PBD-MENU-1 limit.
	inline constexpr std::size_t max_rows = 15;
	inline constexpr std::size_t max_file_rows = 8;
	inline constexpr std::size_t max_file_bytes = 16384;
	// score=: a set is first to 1..10 games; a player name is drawn up to this many bytes.
	inline constexpr std::uint32_t max_score_first_to = 10;
	inline constexpr std::size_t max_score_name_bytes = 48;

	enum class panel_kind : std::uint8_t
	{
		menu,
		drawer,
		prompt,
		text,
		challenger,
		post_set,
		choice_rejected,
		set_ended
	};
	enum class glyph_family : std::uint8_t
	{
		playstation,
		xbox,
		keyboard
	};

	struct row
	{
		bool enabled = true;
		std::string label;
		// Practice: the value column. A lobby panel: the note right-aligned in the row.
		std::string detail;
		// The focused row's help line (with {glyph} tokens). Native Practice only: whether the value is still the default, which
		// the renderer shows in a different colour.
		std::string help;
		bool is_default = false;
		// Native Practice only: a filled dummy slot's frequency weight (0..10; none when the row has none) and extra space
		// above the row in canvas units, so a group of related settings sits apart from the rows before it.
		std::optional<std::uint32_t> frequency;
		std::uint32_t gap = 0;
	};

	// The set's score under a between-games or set-over panel (PBD-MENU-1 score=, optional): one row per player, each with one dot
	// per decided game in order, filled where that player won it. A drawn game is replayed and never counts, so it has no dot.
	struct set_score
	{
		bool present = false;
		std::uint32_t first_to = 0;
		std::string games;       // one letter per decided game, in order: 'L' the left player won it, 'R' the right player
		std::string left, right; // the two players' names as shown
		std::uint32_t wins(bool right_side) const
		{
			return static_cast<std::uint32_t>(std::count(games.begin(), games.end(), right_side ? 'R' : 'L'));
		}
		bool operator==(const set_score&) const = default;
	};

	// Lobby panel keys' limits (PBD-MENU-1), in bytes of UTF-8 unless named otherwise.
	inline constexpr std::size_t max_help_bytes = 160, max_fighter_bytes = 32, max_status_bytes = 160;
	inline constexpr std::size_t max_timer_title_bytes = 40, max_timer_detail_bytes = 64;
	inline constexpr std::uint32_t max_timer_total_ms = 600000;
	inline constexpr std::size_t max_dialog_message_bytes = 80, max_dialog_detail_bytes = 200;
	inline constexpr std::size_t max_base_rows = 8, max_game_lines = 24, max_stage_bytes = 40, max_next_bytes = 48;

	// The band over a lobby panel (timer=): it drains toward an absolute deadline on this PC's wall clock (Unix ms, the clock the
	// launcher compares with the lobby's deadline), so the panel is not republished every second.
	struct countdown
	{
		bool present = false;
		std::uint64_t deadline_ms = 0;
		std::uint32_t total_ms = 0;
		std::string title{}, detail{};
		bool ready = false; // the other player has answered
		bool operator==(const countdown&) const = default;
	};

	struct countdown_view
	{
		std::uint32_t seconds = 0; // whole seconds left, rounded up, at most 99
		float share = 0.f;         // the part of the countdown left, 0..1
	};

	countdown_view countdown_at(const countdown& value, std::uint64_t now_ms) noexcept;

	// One game of the set in play order (game=), for Set complete's list: 'L' or 'R' won it, 'D' was a draw played again.
	struct game_line
	{
		std::uint32_t number = 0;
		char winner = 'D';
		std::uint32_t winner_rounds = 0, loser_rounds = 0;
		std::string stage;
		bool operator==(const game_line&) const = default;
	};

	// This player's rank change once the lobby has rated the set, with the rank index, the rating and its change.
	enum class rank_change : std::uint8_t
	{
		none,
		up,
		down,
		attained,
		same
	};
	inline constexpr std::uint32_t max_rating = 99999;
	inline constexpr std::int32_t max_rating_change = 9999;
	struct rank_result
	{
		rank_change kind = rank_change::none;
		std::uint32_t rank = 0, rating = 0;
		std::int32_t change = 0;
		bool operator==(const rank_result&) const = default;
	};

	// A row of the panel under a dialog (base=): drawn as it was, never focused.
	struct base_row
	{
		bool enabled = true;
		std::string label, note;
		bool operator==(const base_row&) const = default;
	};

	// A question stacked over the panel (dialog=): its rows are the answers.
	struct dialog
	{
		bool present = false;
		std::string message, detail;
		bool operator==(const dialog&) const = default;
	};

	// Set complete's placement count (placing=): the rated sets this player had before the set, after it and the character's
	// total. `after` exceeds `before` by one once the lobby has rated the set, which plays the counter's flip once.
	struct placing
	{
		bool present = false;
		std::uint32_t before = 0, after = 0, total = 0;
		bool operator==(const placing&) const = default;
	};

	// The set's connection under Set complete (link=): 0..4 signal bars and the words beside them ("Smooth · 38 ms").
	inline constexpr std::uint32_t max_bars = 4;
	inline constexpr std::size_t max_rival_bytes = 80, max_link_words_bytes = 48, max_card_character_bytes = 24, max_card_name_bytes = 48;
	inline constexpr std::uint32_t max_ping_ms = 9999;
	struct link_line
	{
		bool present = false;
		std::uint32_t bars = 0;
		std::string words;
		bool operator==(const link_line&) const = default;
	};

	// A plate beside a name: none, a rank plate (the game's rank index) or a placement plate (sets done of the total).
	struct plate
	{
		enum class kind : std::uint8_t
		{
			none,
			rank,
			placing
		};
		kind shown = kind::none;
		std::uint32_t rank = 0, done = 0, total = 0;
		bool operator==(const plate&) const = default;
	};

	// The opponent's settled standing on Set complete (opponent=), independent of this player's rank change.
	struct opponent_result
	{
		plate shown;
		std::uint32_t rating = 0;
		bool operator==(const opponent_result&) const = default;
	};

	// A challenger's card (card=): the fighter's name as the caption, the player's name and the plate.
	struct challenger_card
	{
		bool present = false;
		std::string character, name;
		plate shown;
		bool operator==(const challenger_card&) const = default;
	};

	// A challenger's connection (ping=): 1..4 bars and the round trip in milliseconds.
	struct ping_line
	{
		bool present = false;
		std::uint32_t bars = 0, ms = 0;
		bool operator==(const ping_line&) const = default;
	};

	struct snapshot
	{
		std::uint64_t generation = 0;
		// Lobby command whose visible result this snapshot applies; independent of presentation text.
		std::uint64_t command_serial = 0;
		bool visible = false;
		bool close_on_action = true;
		// Only the native selector may set this: its opaque card conceals stock selection without parking owner updates.
		// PBD-MENU-1 deliberately has no key that can grant this behavior to a launcher panel.
		bool selection_transition = false;
		panel_kind kind = panel_kind::menu;
		std::uint32_t selected = 0;
		std::uint32_t row_count = 0;
		std::string title;
		std::string subtitle;
		std::string confirm = "Choose";
		std::string back = "Back";
		std::array<row, max_rows> rows{};
		set_score score;
		// Lobby panel contents: each side's character and name, the countdown, the chosen row, a stacked dialog and the
		// set's games.
		std::array<std::string, 2> fighters{};
		char you = 0;
		countdown timer;
		std::optional<std::uint32_t> chosen;
		std::string status;
		dialog question;
		std::array<base_row, max_base_rows> base{};
		std::uint32_t base_count = 0;
		std::array<game_line, max_game_lines> games{};
		std::uint32_t game_count = 0;
		std::array<std::string, 2> next{};
		// The settled rank change.
		rank_result rank;
		opponent_result opponent;
		// Ranked notice contents: placement count, the other player's status, the connection and a challenger's card.
		placing placement;
		std::string rival;
		link_line link;
		std::optional<std::uint32_t> countdown_row;
		challenger_card card;
		ping_line ping;
		bool placement_pill = false;
		// Practice's own pause menu (published by the session, never parsed from a launcher file): drawn only in Practice's layout.
		bool practice = false;
	};

	// The layout the overlay draws for the published panel. Practice's panel draws only while the Practice view it was
	// built for is current, and never falls back to the lobby layout.
	enum class menu_draw
	{
		hidden,
		lobby,
		practice
	};
	menu_draw choose_draw(const snapshot& panel, bool practice_menu, std::uint64_t practice_generation) noexcept;

	struct parse_result
	{
		std::optional<snapshot> value;
		std::string error;
	};

	// The loading cover over the game while the lobby's selection or direct load runs. It draws the set's own words (the game
	// and both players' cards, pbd::set_notices); a caller with words of its own (Practice's start) sets the title and line.
	// It replaces a between-games panel, so nothing else of that panel stays.
	snapshot selection_card(const snapshot& base);

	// Holds this PC's controller until every button is released, so the press that answered a panel never reaches the
	// game. With a second PC it applies once, to the accepted sample.
	struct claim_read
	{
		bool ignore_until_release = false; // the press that took the controller is still held
		bool claimed = false;              // the game does not see this PC's controller
		bool navigate = false;             // this read may move or answer the visible panel
	};

	// One read of this PC's controller word `pad` by the shared panel (at a fresh boundary, and on every poll while a panel holds
	// one). The read that finds every button up ends the hold but navigates nothing, so the next press is a fresh edge.
	claim_read read_claim(bool ignore_until_release, std::uint16_t pad, bool visible, bool selector_owns, bool settings_owns = false) noexcept;

	// Whether a newly read panel takes this PC's controller. With a second PC a hidden panel that replaces a shown one
	// does too, because the press that chose may still be down when it arrives.
	bool takes_controller(bool was_visible, bool visible, bool peer) noexcept;

	// The buttons the claim has seen down after one read; they leave only through this PC's accepted samples.
	std::uint16_t hold_buttons(std::uint16_t buttons, std::uint16_t pad, const claim_read& read) noexcept;

	struct input_result
	{
		std::uint16_t word = 0;    // the word frozen for this PC's own port
		std::uint16_t buttons = 0; // the claim's buttons no sample has shown released yet
	};

	// The input this PC sends for its own player when a second PC runs it too: nothing pressed while a menu has the controller
	// (`claimed`), the selector's word in a hidden selection, and held buttons kept out until a sample shows them released.
	input_result accept_local_sample(std::uint16_t sample, std::uint16_t physical, bool claimed, bool holding, bool selector_owns,
		std::uint16_t buttons) noexcept;

	// The same, with the in-game Settings menu also holding this controller.
	input_result accept_local_sample(std::uint16_t sample, std::uint16_t physical, bool claimed, bool holding, bool selector_owns,
		std::uint16_t buttons, bool menu) noexcept;

	// Republishing the same rows keeps the highlight and current button edges.
	// A different panel takes the controller until every button is released.
	bool continues(const snapshot& shown, const snapshot& next) noexcept;

	// The highlight of a newly read panel: the player's (shown.selected) for a continuing panel whose file repeats the previous
	// file's selected= (shown_file_selected), otherwise the file's own.
	std::uint32_t republished_highlight(const snapshot& shown, std::uint32_t shown_file_selected, const snapshot& next) noexcept;

	// Whether the claim blanks the ports where the session writes their words. Only where no other PC executes this PC's input (`local_only`, Practice);
	// with a peer the claim is already in the frozen sample, and the owned port executes that word unchanged.
	bool blanks_executed_port(bool claimed, bool peer, bool local_only) noexcept;
} // namespace pbd::game_overlay
