#pragma once

#include <string>
#include <string_view>
#include <array>
#include <cstdint>
#include <optional>

namespace pbd::practice::frames
{
	// Startup counts to the first active frame; block and hit advantage come from move data at contact, the tracker's
	// endpoints as a cross-check.
	using tick = std::uint32_t;
	enum class contact
	{
		unavailable,
		block,
		hit
	};
	// A move is an attack exactly when its inclusive attack window exists within its length. The hit level is no test,
	// since jumps, dashes, sways, rolls and plain crouches carry one too.
	inline constexpr bool attack_window(std::uint32_t first, std::uint32_t last, std::uint32_t length) noexcept
	{
		return first && first <= last && last <= length;
	}
	// The hit level of the thrower's half of a connected throw (every throw, throw escape and parry has one), whose
	// reaction is the thrown fighter's half. It has no attack window, so the level is read whatever the window says.
	// A few moves a fighter makes alone carry it too: move_list::holds_opponent tells them apart.
	inline constexpr std::uint32_t throw_level = 0x0a00;
	inline constexpr bool throw_hold(std::uint32_t level) noexcept
	{
		return (level & 0xffff) == throw_level;
	}

	// How a fighter stands on its first free frame: on its feet, crouching, in a stance of its
	// own moves, on the floor (from where it can roll or get up) or at the end of a stun it could break earlier.
	enum class ready_state : std::uint8_t
	{
		stand,
		crouch,
		stance,
		down,
		stun
	};
	// An escape input: the move it commits, the frame offset it frees the fighter on, and the last offset it can still
	// be committed.
	struct escape_route
	{
		std::uint32_t target = 0, rest = 0, close = 0;
		bool operator==(const escape_route&) const = default;
	};
	// A move's readiness from move data, as cursor offsets of the move as committed: ready = origin + free, with origin the
	// commit frame minus the commit cursor.
	struct readiness_reading
	{
		std::uint32_t free = 0;
		ready_state state = ready_state::stand;
		// The fastest escape (origin + escape is its first free frame) and its move. The routes keep up to four fastest distinct targets.
		std::optional<std::uint32_t> escape;
		std::uint32_t escape_target = 0;
		std::array<escape_route, 4> routes{};
		std::uint32_t route_count = 0;
		// The moves the plain path enters after the committed one. They follow by themselves, so they are not cancels.
		std::array<std::uint32_t, 8> path{};
		std::uint32_t path_count = 0;
		// For a committed non-attack that is no reaction (a sway, a sidestep, a stance): the earlier offset of the frame on
		// which its own inputs free the fighter, in that stance.
		std::optional<std::uint32_t> own;
		// For a reaction that lets the fighter guard before it can do anything else: the offset of the first frame on which
		// a contact can be blocked.
		std::optional<std::uint32_t> guard;
		bool operator==(const readiness_reading&) const = default;
	};
	// Which way a fighter with a choice went: not known yet, the plain branch (no input) or its alternative (the escape).
	enum class branch : std::uint8_t
	{
		none,
		primary,
		alternative
	};

	// What a contact led to when the result is not a plain advantage, in the usual fighting-game terms, read from the
	// move data.
	enum class outcome_label : std::uint8_t
	{
		none,
		launch,
		knockdown,
		juggle,
		wall,
		throw_hit
	};
	inline constexpr std::string_view label_text(outcome_label label) noexcept
	{
		switch (label)
		{
		case outcome_label::launch: return "Launch";
		case outcome_label::knockdown: return "KND";
		case outcome_label::juggle: return "Juggle";
		case outcome_label::wall: return "Wall";
		case outcome_label::throw_hit: return "Throw";
		default: return {};
		}
	}
	// Move state flags: guarding_flag for moves that can guard, falling_flag for moves in which the fighter falls or lies,
	// airborne_flag in the air, lying_flag on the floor, wall_flag for wall reactions.
	inline constexpr std::uint32_t guarding_flag = 0x1000, falling_flag = 0x4000, airborne_flag = 0x8000, lying_flag = 0x4,
								   wall_flag = 0x01000000;
	// Whether the flags are those of a reaction that takes the fighter off its feet.
	inline constexpr bool knocked_down(std::uint32_t flags) noexcept
	{
		constexpr std::uint32_t both = 0x2000 | falling_flag;
		return (flags & both) == both;
	}
	// Whether the fighter lies on the floor, from where it can move or get up. A slump against a wall is not lying.
	inline constexpr bool lies_down(std::uint32_t flags) noexcept
	{
		return knocked_down(flags) && (flags & lying_flag);
	}
	// The low bits of a fighter's live flags are its pose: crouching, standing or lying. One that has slid down a wall keeps
	// the wall reaction's own flags and lies on the floor by its pose alone.
	inline constexpr std::uint32_t pose_flags = 0x7;
	inline constexpr bool on_floor(std::uint32_t move_flags, std::uint32_t live_flags) noexcept
	{
		return lies_down(move_flags) || (live_flags & pose_flags) == lying_flag;
	}
	// A contact is blocked when the hit level shares a bit with the defender's guard bits.
	inline constexpr std::uint32_t hit_level_guards = 0x18;
	// A standing or crouching guard can lose to the other height without the stagger property ever being set.
	inline constexpr bool guarding(std::uint32_t flags) noexcept
	{
		return (flags & guarding_flag) && (flags & hit_level_guards) && !(flags & (falling_flag | airborne_flag | lying_flag | wall_flag));
	}

	// A reaction can use either bank. A fresh motion can be a dash, step or jump as well as an attack.
	inline constexpr bool own_motion(bool reacting, std::uint32_t cursor, std::uint32_t direction, bool holding,
		bool own, std::uint32_t state, std::uint32_t flags) noexcept
	{
		return !reacting && cursor == 1 && direction == 1 && !holding && own && !state &&
		       !(flags & (falling_flag | lying_flag | wall_flag));
	}
	inline constexpr std::string_view hit_level_text(std::uint32_t level) noexcept
	{
		switch (level & 0xffff)
		{
		case 0x0512: return "High";
		case 0x0217: return "Mid";
		case 0x010f: return "Low";
		case 0x031f: return "Special Mid";
		case 0x041f: return "Special Low";
		case 0x0707: return "Unblockable";
		case throw_level: return "Throw";
		default: return (level & 0xffff) && !(level & hit_level_guards) ? "Unblockable" : std::string_view{};
		}
	}
	// What the move data shows at the moment of contact.
	struct contact_reading
	{
		// The attacker's current move's hit level and the defender's current move's state flags (before the reaction).
		std::uint32_t attacker_level = 0, defender_flags = 0;
		// The reaction the game queued for the defender: its state flags and landing pair, and whether it ends in a stance
		// the defender can act from. Empty when the reaction is not a move of either bank.
		std::optional<std::uint32_t> reaction_flags;
		std::uint32_t reaction_landing = 0, reaction_landed = 0;
		bool reaction_plain = false;
	};
	// The label a contact gets: a plain number for blocks and standing reactions, otherwise throw, juggle, knockdown,
	// launch or wall.
	outcome_label classify(contact kind, const contact_reading& at) noexcept;

	// Frame advantage of a fighter's latest attack, calculated the moment its contact starts the opponent's reaction.
	struct calculated
	{
		std::uint32_t move = 0, reaction = 0, revision = 0;
		// Whether the move has connected at all, and how its latest contact landed (unavailable: a juggle, a knockdown
		// state or an unread contact kind).
		bool contacted = false;
		contact outcome = contact::unavailable;
		// The frame the game applied that latest contact on.
		std::optional<std::int64_t> impact{};
		std::optional<std::int32_t> advantage{};
		// What the latest contact led to (classify); the panel shows it when there is no advantage. A wall reaction later in
		// the same reaction makes it Wall and clears the advantage.
		outcome_label label = outcome_label::none;
		// The latest contact hit a fighter still in a reaction that already let it guard: the hit was no part of a combo.
		bool blockable = false;
		// The previous reaction already offered a way out, even if the fighter never took it or has since changed moves.
		bool escapable = false;
		// The latest contact hit a fighter lying on the floor. It takes life but belongs to no combo.
		bool grounded = false;
		bool starts_combo() const noexcept
		{
			return blockable || escapable;
		}
		// The hit level of the latest contact as the contact check read it (hit_level_text), or throw_level once a throw caught.
		std::uint32_t level = 0;
		std::optional<std::int64_t> attacker_ready{}, defender_ready{};
		// The attack's first free frame as it stands now (a cancel moves it) and its last active frame; once the active
		// frames pass without a contact, whiff is the recovery from that last active frame to the first free one.
		std::optional<std::int64_t> ready{}, last_active{};
		std::optional<std::int32_t> whiff{};
		// The startup of the string's or multi-hit move's first hit.
		std::optional<std::uint32_t> startup{};
		// Both fighters' readiness: how each stands once free, and the first free frame through the escape its move data
		// offers (a tech roll, a stun break) beside the plain one. alt and state are the attack's own, as ready is.
		std::optional<std::int64_t> attacker_alt{}, defender_alt{}, alt{};
		ready_state attacker_state = ready_state::stand, defender_state = ready_state::stand, state = ready_state::stand;
		// The advantage through the alternative of the fighter with the choice: the defender's when it is stunned or down,
		// otherwise the attacker's when it is down. taken is the branch that fighter took; the primary advantage stays.
		std::optional<std::int32_t> alternative{}, whiff_alternative{};
		// The last frame on which the defender still cannot guard, when its reaction lets it guard before it is free, and the
		// advantage up to it: an attack whose startup is at most that number cannot be blocked.
		std::optional<std::int64_t> defender_guard{};
		std::optional<std::int32_t> guard_advantage{};
		bool defender_chooses = false;
		branch taken = branch::none;
	};

	// Allocation +44/+46 are the inclusive attack window, not animation length or recovery.
	std::optional<std::uint32_t> startup(std::uint32_t first, std::uint32_t last, std::uint32_t length, bool attack);

	// The Frame Advantage value, e.g. "+16 Crumple (-14)" or "+18 (block +12)", at most advantage_text_limit characters, with the taken
	// branch marked.
	struct advantage_display
	{
		std::string text, logged;
		std::size_t marked_at = 0, marked_size = 0;
	};
	inline constexpr std::size_t advantage_text_limit = 18;
	std::string signed_frames(std::int32_t value);
	advantage_display advantage_text(std::int32_t primary, std::string_view tag, std::optional<std::int32_t> alternative, branch taken,
		std::string_view alternative_word = {});
	// A contact's result. A `label` for what the contact led to (a launch, a knockdown, a juggle) replaces the word only;
	// both numbers stay.
	advantage_display advantage_text(const calculated& out, std::string_view label = {});
	// A whiff's recovery relative to the opponent, with the attack's own alternative (a tech after a landing) beside it.
	advantage_display whiff_text(const calculated& out);
} // namespace pbd::practice::frames
