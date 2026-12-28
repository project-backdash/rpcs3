#include "Emu/PBD/core/practice/pbd_dummy_move_input.h"

#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/practice/pbd_move_catalog.h"

namespace pbd::practice::dummy_move
{
	namespace
	{
		// No move presses SELECT, START or a stick click.
		constexpr std::uint16_t non_move_buttons = pad_bits::select | pad_bits::l3 | pad_bits::r3 | pad_bits::start;
		// The game's data can put a recovery's end up to 32,767 frames away. One more than ten seconds away is not waited for, as
		// the reaction would come long after the attack it answers.
		constexpr u32 longest_recovery = 600;
		// The first attack goes down this many frames before the dummy can act and stays held until the game takes it, so the game
		// has it in its buffer when the recovery ends.
		constexpr u32 attack_lead = 5;
	} // namespace

	std::optional<std::vector<std::uint16_t>> command_words(const pbd::move_list::command& command)
	{
		std::vector<std::uint16_t> words;
		for (const auto& sample : command.samples)
		{
			const u32 duration = sample[1] >> 8, flags = sample[1] & 255;
			if (!duration || flags > 1 || sample[2] || (sample[0] & non_move_buttons) || words.size() + duration > max_take_words)
				return {};
			words.insert(words.end(), duration, sample[0]);
		}
		const auto first = std::find_if(words.begin(), words.end(), [](auto word)
			{
				return word != 0;
			});
		if (first == words.end())
			return {};
		words.erase(words.begin(), first);
		return words;
	}

	bool input_player::arm(std::vector<std::uint16_t> input_sequence, u32 target)
	{
		stop();
		if (target > 1 || input_sequence.empty() || input_sequence.size() > max_take_words ||
			std::any_of(input_sequence.begin(), input_sequence.end(), [](auto word)
				{
					return (word & non_move_buttons) != 0;
				}))
			return false;
		const auto attack = std::find_if(input_sequence.begin(), input_sequence.end(), [](auto word)
			{
				return (word & pad_bits::face) != 0;
			});
		has_attack = attack != input_sequence.end();
		accepted = !has_attack;
		first_attack = static_cast<u32>(attack - input_sequence.begin());
		port = target;
		words = std::move(input_sequence);
		return true;
	}

	void input_player::recovery(u32 counter, u32 cursor, u32 first)
	{
		if (!active() || started || cursor > first || first - cursor > longest_recovery)
			return;
		earliest = counter + first - cursor;
	}

	void input_player::boundary(u32 counter, bool advanced, bool allowed)
	{
		if (sent && advanced && active() && (position != first_attack || accepted))
			++position;
		sent = false;
		permitted = false;
		if (!active() || !allowed)
			return;
		if (!started)
		{
			if (!earliest)
				return;
			const auto lead = has_attack ? first_attack + attack_lead : 0;
			if (counter + 1 < *earliest && *earliest - (counter + 1) > lead)
				return;
			started = true;
		}
		permitted = true;
	}

	std::optional<std::uint16_t> input_player::input(u32 target)
	{
		if (!active() || !started || target != port)
			return {};
		if (!permitted)
			return std::uint16_t{0};
		sent = true;
		return words[position];
	}
} // namespace pbd::practice::dummy_move
