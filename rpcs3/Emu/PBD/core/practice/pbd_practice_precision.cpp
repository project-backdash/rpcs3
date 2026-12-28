#include "Emu/PBD/core/practice/pbd_practice_precision.h"

namespace pbd::practice::precision
{
	namespace
	{
		// The two rows of the one character whose 2 out of a crouch dash also comes out of f, n, d/f, without the d.
		constexpr bool takes_shortcut(u32 row) noexcept
		{
			return row == 0x24 || row == 0x25;
		}
	} // namespace

	std::string text(const result& value)
	{
		std::string out = value.move.name + " (i" + std::to_string(value.move.startup) + ")\t";
		for (u32 index = 0; index < value.motion.count; ++index)
		{
			const auto& part = value.motion.inputs[index];
			const u16 direction = part.word & directions;
			if (index)
				out += ", ";
			out += direction == movement::forward ? "f" : direction == movement::down                   ? "d" :
			                                          direction == (movement::down | movement::forward) ? "d/f" :
			                                                                                              "n";
			if (part.word & attacks)
				out += "+" + movement::button_text(part.word & attacks);
			out += " " + std::to_string(part.frames) + "f";
		}
		out += " | " + std::to_string(value.total) + "f / " + std::to_string(value.optimal) + "f optimal";
		return out;
	}

	std::optional<attempt> tracker::read_attempt(u16 button) const
	{
		attempt out;
		out.button = button;
		out.pressed = clock;
		const auto word = [&](u32 ago)
		{
			return history[(clock - ago) % capacity];
		};
		u32 ago = 0;
		// Direction runs locate the motion; full input runs below retain an early or late attack button.
		std::array<u16, 4> reversed{};
		u32 count = 0;
		while (ago < size && count < reversed.size())
		{
			const u16 direction = word(ago) & directions;
			u32 length = 0;
			while (ago < size && (word(ago) & directions) == direction)
			{
				++ago;
				if (++length > step_limit)
					return {};
			}
			reversed[count] = direction;
			++count;
			if (direction == movement::forward)
				break;
		}
		const bool early = count == 3 && reversed[0] == movement::down;
		if (count < 3 || (!early && reversed[0] != (movement::down | movement::forward)) || reversed[count - 1] != movement::forward ||
			reversed[count - 2] != 0 || (count == 4 && reversed[1] != movement::down))
			return {};
		out.shortcut = count == 3 && !early;
		out.first = clock + 1 - ago;
		for (u32 offset = ago; offset > 0; --offset)
		{
			const u16 value = word(offset - 1);
			if (out.count && out.inputs[out.count - 1].word == value)
				++out.inputs[out.count - 1].frames;
			else
			{
				if (out.count == out.inputs.size())
					return {};
				out.inputs[out.count++] = {value, 1};
			}
		}
		return out;
	}

	std::optional<result> tracker::frame(u16 relative, u32 character_row, const performed& move)
	{
		if (row != character_row)
		{
			reset();
			row = character_row;
		}
		const u16 word = relative & (directions | attacks);
		const u16 before = size ? history[(clock - 1) % capacity] : 0;
		history[clock % capacity] = word;
		size = (std::min)(size + 1, capacity);
		const u16 pressed = word & ~before & attacks;
		if (pressed == two || pressed == four)
			pending = read_attempt(pressed);
		if (pending && clock - pending->pressed > commit_limit)
			pending.reset();
		const bool committed = move.allocation && (move.allocation != previous.allocation || move.cursor < previous.cursor);
		std::optional<result> out;
		if (committed && pending)
		{
			const bool known_motion = movement::wavedash_character(character_row) &&
			                          (!pending->shortcut || (takes_shortcut(character_row) && pending->button == two));
			const bool just_started = move.cursor && move.cursor <= commit_limit + 1 && clock + 1 >= pending->first + move.cursor;
			const bool known_attack = move.startup && move.startup <= 120 && !move.name.empty();
			if (known_motion && just_started && known_attack)
			{
				const u32 optimal = pending->button == two ? (pending->shortcut ? 13u : 14u) : move.startup + 3;
				out = result{*pending, move, clock + 1 - pending->first - move.cursor + move.startup, optimal};
			}
			pending.reset();
		}
		previous = move;
		++clock;
		return out;
	}
} // namespace pbd::practice::precision
