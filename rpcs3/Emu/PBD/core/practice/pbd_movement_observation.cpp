#include "Emu/PBD/core/practice/pbd_movement_observation.h"

#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/practice/pbd_movement_sequence.h"
#include "Emu/PBD/core/util/pbd_json.h"

#include <algorithm>
#include <cstdio>
#include <optional>
#include <span>
#include <string>

namespace pbd::practice::movement
{
	std::optional<std::uint32_t> move_index(std::uint32_t table, std::uint32_t count, std::uint32_t entry) noexcept
	{
		if (!table || !count || count > max_move_entries || entry < table)
			return std::nullopt;
		const std::uint32_t offset = entry - table;
		if (offset % move_field::bytes || offset / move_field::bytes >= count)
			return std::nullopt;
		return offset / move_field::bytes;
	}

	void rest_learner::reset(std::uint64_t id) noexcept
	{
		*this = {};
		identity = id;
	}

	std::optional<std::uint32_t> rest_learner::main_stance() const noexcept
	{
		if (!count)
			return std::nullopt;
		return std::max_element(entries.begin(), entries.begin() + count, [](const entry& a, const entry& b)
			{
				return a.frames < b.frames;
			})
		    ->move;
	}

	void rest_learner::mark_move(std::uint32_t move) noexcept
	{
		if (!is_move(move))
		{
			moves[move_next] = move;
			move_next = (move_next + 1) % move_capacity;
			move_count = (std::min)(move_count + 1, move_capacity);
		}
		const auto end = std::remove_if(entries.begin(), entries.begin() + count, [&](const entry& each)
			{
				return each.move == move;
			});
		for (auto at = end; at != entries.begin() + count; ++at)
			*at = {};
		count = static_cast<std::size_t>(end - entries.begin());
		if (stance == move)
			stance.reset();
	}

	bool rest_learner::observe(std::optional<std::uint32_t> move, bool neutral, teacher by) noexcept
	{
		if (!move || !neutral)
		{
			last = move;
			still = 0;
			return false;
		}
		if (last != move)
		{
			// Only our neutral shows a move ending; the game's Dummy Action moves the dummy between stances itself.
			if (last && by == teacher::port && main_stance() == *move && held != *last)
				mark_move(*last);
			last = move;
			still = 0;
		}
		if (still < rest_learn_frames)
			++still;
		if (still < rest_learn_frames || by == teacher::none)
			return false;
		if (by == teacher::game)
		{
			held = move;
			unmark_move(*move);
		}
		if (is_move(*move))
			return false;
		for (std::size_t i = 0; i < count; ++i)
			if (entries[i].move == *move)
			{
				if (by == teacher::port && entries[i].frames != 0xffffffffu)
					++entries[i].frames;
				return false;
			}
		if (count < capacity)
			entries[count++] = {*move, 1};
		else
			*std::min_element(entries.begin(), entries.end(), [](const entry& a, const entry& b)
				{
					return a.frames < b.frames;
				}) = {*move, 1};
		return true;
	}

	bool rest_learner::at_rest(std::uint32_t move) const noexcept
	{
		std::uint64_t most = 0;
		for (std::size_t i = 0; i < count; ++i)
			most = (std::max)(most, std::uint64_t{entries[i].frames});
		for (std::size_t i = 0; i < count; ++i)
			if (entries[i].move == move && std::uint64_t{entries[i].frames} * 4 >= most)
				return true;
		return false;
	}

	bool rest_learner::resting(std::uint32_t move, bool hurt) noexcept
	{
		if (hurt)
			return at_rest(move) || stance == move || held == move;
		const bool now = at_rest(move) || settled(move);
		if (now)
			stance = move;
		return now;
	}

	std::string direction_text(std::uint16_t word, screen_side side)
	{
		const auto relative = oriented(word, side);
		std::string text;
		if ((relative & up) && (relative & down))
			text = "ud";
		else if (relative & up)
			text = "u";
		else if (relative & down)
			text = "d";
		if ((relative & forward) && (relative & back))
			text += "fb";
		else if (relative & forward)
			text += "f";
		else if (relative & back)
			text += "b";
		return text.empty() ? std::string("n") : text;
	}

	std::string button_text(std::uint16_t word)
	{
		struct name
		{
			std::uint16_t bit;
			const char* text;
		};
		static constexpr std::array<name, 12> names{{{pad_bits::square, "1"}, {pad_bits::triangle, "2"}, {pad_bits::cross, "3"},
			{pad_bits::circle, "4"}, {pad_bits::l1, "L1"}, {pad_bits::r1, "R1"}, {pad_bits::l2, "L2"}, {pad_bits::r2, "R2"},
			{pad_bits::select, "SELECT"}, {pad_bits::l3, "L3"}, {pad_bits::r3, "R3"}, {pad_bits::start, "START"}}};
		std::string text;
		for (const auto& each : names)
		{
			if (!(word & each.bit))
				continue;
			if (!text.empty())
				text += "+";
			text += each.text;
		}
		return text;
	}

	std::string word_hex(std::uint16_t word)
	{
		char text[8]{};
		std::snprintf(text, sizeof(text), "0x%04x", static_cast<unsigned>(word));
		return text;
	}

	const char* side_text(std::optional<screen_side> side) noexcept
	{
		return !side ? "unknown" : *side == screen_side::left ? "left" :
		                                                        "right";
	}

	std::string input_row(std::uint64_t frame, std::uint64_t boundary, std::uint32_t port, std::uint16_t word,
		std::optional<screen_side> side, screen_side assumed)
	{
		return pbd::json::object_writer{}
		    .string("type", "input")
		    .integer("frame", frame)
		    .integer("boundary", boundary)
		    .integer("port", port)
		    .string("word", word_hex(word))
		    .string("dirs", direction_text(word, side.value_or(assumed)))
		    .string("buttons", button_text(word))
		    .string("side", side_text(side))
		    .line();
	}

	std::string steps_json(std::span<const std::uint16_t> take, screen_side side)
	{
		std::string text = "[";
		for (std::size_t at = 0; at < take.size();)
		{
			std::size_t end = at;
			while (end < take.size() && take[end] == take[at])
				++end;
			if (text.size() > 1)
				text += ",";
			text += pbd::json::object_writer{}
			            .integer("frames", end - at)
			            .string("word", word_hex(take[at]))
			            .string("dirs", direction_text(take[at], side))
			            .string("buttons", button_text(take[at]))
			            .text();
			at = end;
		}
		return text + "]";
	}
} // namespace pbd::practice::movement
