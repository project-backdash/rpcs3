#pragma once

#include <algorithm>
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
	struct event
	{
		tick counter = 0;
		std::uint32_t pc = 0, side = 0, move = 0, cursor = 0, queued = 0, state = 0, flags = 0;
		std::uint32_t window_start = 0, window_end = 0, target = 0;
	};
	// A move is an attack exactly when its inclusive attack window exists within its length. The hit level is no test,
	// since jumps, dashes, sways, rolls and plain crouches carry one too.
	inline constexpr bool attack_window(std::uint32_t first, std::uint32_t last, std::uint32_t length) noexcept
	{
		return first && first <= last && last <= length;
	}
	// The thrower's half of a connected throw has hit level 0x0A00 in its low half and no attack window, so the level is
	// read directly whatever the window says.
	inline constexpr bool throw_hold(std::uint32_t level) noexcept
	{
		return (level & 0xffff) == 0x0a00;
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
		// The fastest escape (origin + escape is its first free frame) and the move it starts with; routes has every escape.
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
		bool operator==(const readiness_reading&) const = default;
	};
	// Which way a fighter with a choice went: not known yet, the plain branch (no input) or its alternative (the escape).
	enum class branch : std::uint8_t
	{
		none,
		primary,
		alternative
	};

	struct result
	{
		std::uint32_t move = 0, revision = 0;
		std::optional<std::uint32_t> startup{};
		std::optional<std::int32_t> on_block{}, on_hit{}, on_whiff{};
		contact outcome = contact::unavailable;
		std::optional<tick> impact{}, attacker_ready{}, defender_ready{};
		std::optional<tick> whiff_last_active{}, whiff_ready{};
		std::uint32_t contact_flags = 0, pending_reaction = 0, defender_state = 0;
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
	// Move state flags: down_flags for reactions off the feet, lying_flag on the floor, wall_flag for wall reactions.
	inline constexpr std::uint32_t down_flags = 0x6000, lying_flag = 0x4, wall_flag = 0x01000000;
	// The hit level of the thrower's half of a connected throw (every throw, throw escape and parry has one), whose
	// reaction is the thrown fighter's half.
	inline constexpr std::uint32_t throw_level = 0x0a00;
	// A contact is blocked when the hit level shares a bit with the defender's guard bits.
	inline constexpr std::uint32_t hit_level_guards = 0x18;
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
	// Landing cursors split launches from knockdowns; a reaction that does not fall is a knockdown.
	inline constexpr std::uint32_t launch_landing = 45;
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
	inline outcome_label classify(contact kind, const contact_reading& at) noexcept
	{
		if (kind == contact::block)
			return outcome_label::none;
		if ((at.attacker_level & 0xffff) == throw_level)
			return outcome_label::throw_hit;
		if ((at.defender_flags & down_flags) == down_flags)
			return at.defender_flags & lying_flag ? outcome_label::knockdown : outcome_label::juggle;
		if (!at.reaction_flags)
			return outcome_label::none;
		if (*at.reaction_flags & wall_flag)
			return outcome_label::wall;
		if (at.reaction_plain || (*at.reaction_flags & down_flags) != down_flags)
			return outcome_label::none;
		if (*at.reaction_flags & lying_flag)
			return outcome_label::knockdown;
		const bool falls = at.reaction_landed + 1 == at.reaction_landing;
		return falls && at.reaction_landing >= launch_landing ? outcome_label::launch : outcome_label::knockdown;
	}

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
		bool defender_chooses = false;
		branch taken = branch::none;
	};

	// Allocation +44/+46 are the inclusive attack window, not animation length or recovery.
	inline std::optional<std::uint32_t> startup(std::uint32_t first, std::uint32_t last, std::uint32_t length, bool attack)
	{
		if (!attack || !first || first > last || last > length || length > 32767)
			return {};
		return first;
	}

	// The Frame Advantage value, e.g. "+16 Crumple (-14)", at most advantage_text_limit characters, with the taken
	// branch marked.
	struct advantage_display
	{
		std::string text, logged;
		std::size_t marked_at = 0, marked_size = 0;
	};
	inline constexpr std::size_t advantage_text_limit = 18;
	inline std::string signed_frames(std::int32_t value)
	{
		return (value >= 0 ? "+" : "") + std::to_string(value);
	}
	inline advantage_display advantage_text(std::int32_t primary, std::string_view tag, std::optional<std::int32_t> alternative, branch taken)
	{
		const auto compose = [&](bool with_tag, bool with_alternative)
		{
			advantage_display out;
			out.text = signed_frames(primary);
			if (taken == branch::primary)
				out.marked_size = out.text.size();
			if (with_tag && !tag.empty())
			{
				out.text += ' ';
				out.text += tag;
			}
			if (with_alternative && alternative)
			{
				out.text += " (";
				const std::size_t at = out.text.size();
				out.text += signed_frames(*alternative);
				if (taken == branch::alternative)
				{
					out.marked_at = at;
					out.marked_size = out.text.size() - at;
				}
				out.text += ')';
			}
			out.logged = out.text;
			if (out.marked_size)
				out.logged.insert(out.marked_at + out.marked_size, "*");
			return out;
		};
		auto out = compose(true, true);
		if (out.text.size() > advantage_text_limit)
			out = compose(false, true);
		if (out.text.size() > advantage_text_limit)
			out = compose(false, false);
		return out;
	}
	// The word for a state: the defender's when it has the choice, the attacker's otherwise.
	inline std::string_view readiness_tag(ready_state state, bool defender) noexcept
	{
		switch (state)
		{
		case ready_state::crouch: return defender ? std::string_view{} : std::string_view{"FC"};
		case ready_state::stance: return defender ? std::string_view{} : std::string_view{"Stance"};
		case ready_state::down: return defender ? "KND" : "Down";
		case ready_state::stun: return defender ? "Crumple" : "Down";
		default: return {};
		}
	}
	// A contact's result. A `label` for what the contact led to (a launch, a knockdown, a juggle) replaces the word only;
	// both numbers stay.
	inline advantage_display advantage_text(const calculated& out, std::string_view label = {})
	{
		if (!out.advantage)
			return {};
		const std::string_view tag = !label.empty()       ? label :
		                             out.defender_chooses ? readiness_tag(out.defender_state, true) :
		                                                    readiness_tag(out.attacker_state, false);
		return advantage_text(*out.advantage, tag, out.alternative, out.taken);
	}
	// A whiff's recovery relative to the opponent, with the attack's own alternative (a tech after a landing) beside it.
	inline advantage_display whiff_text(const calculated& out)
	{
		if (!out.whiff)
			return {};
		return advantage_text(*out.whiff, readiness_tag(out.state, false), out.whiff_alternative, out.taken);
	}

} // namespace pbd::practice::frames
