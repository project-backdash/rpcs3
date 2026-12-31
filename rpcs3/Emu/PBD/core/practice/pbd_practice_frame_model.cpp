#include "Emu/PBD/core/practice/pbd_practice_frame_model.h"

namespace pbd::practice::frames
{
	namespace
	{
		// Landing cursors split launches from knockdowns; a reaction that does not fall is a knockdown.
		constexpr std::uint32_t launch_landing = 45;

		// The word for a state: the defender's when it has the choice, the attacker's otherwise.
		std::string_view readiness_tag(ready_state state, bool defender) noexcept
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
	} // namespace

	outcome_label classify(contact kind, const contact_reading& at) noexcept
	{
		if (kind == contact::block)
			return outcome_label::none;
		if (throw_hold(at.attacker_level))
			return outcome_label::throw_hit;
		if (knocked_down(at.defender_flags))
			return lies_down(at.defender_flags) ? outcome_label::knockdown : outcome_label::juggle;
		if (!at.reaction_flags)
			return outcome_label::none;
		if (*at.reaction_flags & wall_flag)
			return outcome_label::wall;
		if (at.reaction_plain || !knocked_down(*at.reaction_flags))
			return outcome_label::none;
		if (*at.reaction_flags & lying_flag)
			return outcome_label::knockdown;
		const bool falls = at.reaction_landed + 1 == at.reaction_landing;
		return falls && at.reaction_landing >= launch_landing ? outcome_label::launch : outcome_label::knockdown;
	}

	std::optional<std::uint32_t> startup(std::uint32_t first, std::uint32_t last, std::uint32_t length, bool attack)
	{
		if (!attack || !first || first > last || last > length || length > 32767)
			return {};
		return first;
	}

	std::string signed_frames(std::int32_t value)
	{
		return (value >= 0 ? "+" : "") + std::to_string(value);
	}

	advantage_display advantage_text(std::int32_t primary, std::string_view tag, std::optional<std::int32_t> alternative, branch taken,
		std::string_view alternative_word)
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
				if (!alternative_word.empty())
				{
					out.text += alternative_word;
					out.text += ' ';
				}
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

	advantage_display advantage_text(const calculated& out, std::string_view label)
	{
		if (!out.advantage)
			return {};
		const std::string_view tag = !label.empty()       ? label :
		                             out.defender_chooses ? readiness_tag(out.defender_state, true) :
		                                                    readiness_tag(out.attacker_state, false);
		if (!out.alternative && out.guard_advantage)
			return advantage_text(*out.advantage, tag, out.guard_advantage, branch::none, "block");
		return advantage_text(*out.advantage, tag, out.alternative, out.taken);
	}

	advantage_display whiff_text(const calculated& out)
	{
		if (!out.whiff)
			return {};
		return advantage_text(*out.whiff, readiness_tag(out.state, false), out.whiff_alternative, out.taken);
	}
} // namespace pbd::practice::frames
