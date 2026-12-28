#pragma once

#include "Emu/PBD/core/practice/pbd_move_catalog.h"

namespace pbd::move_list
{
	template <class Word, class Half>
	class readiness_walk
	{
	public:
		using reading = pbd::practice::frames::readiness_reading;
		using state = pbd::practice::frames::ready_state;
		using contact = pbd::practice::frames::contact;

		readiness_walk(u32 moves, contact kind, bool reacts, Word read_word, Half read_half)
			: bank(moves), outcome(kind), reaction(reacts), word(read_word), half(read_half)
		{
		}

		std::optional<reading> committed(u32 allocation, u32 cursor) const
		{
			if (!is_part(allocation))
				return {};
			reading out;
			const auto found = run(allocation, (std::max)(cursor, 1u), 0, true, &out);
			if (!found)
				return {};
			out.free = found->free;
			out.state = found->at;
			if (out.own && *out.own >= out.free)
				out.own.reset();
			return out;
		}
		// The accepted queue's target, using the entry parameter prepared by the game and the cursor it will execute on.
		std::optional<queued_reading> queued(u32 allocation, u32 execute, u32 parameter) const
		{
			if (!is_part(allocation) || !execute || execute > 32767 || parameter > 65535)
				return {};
			const auto entered = prepared_cursor(allocation, parameter, execute, execute, via::command);
			const auto next = committed(allocation, entered.cursor);
			return next ? std::optional<queued_reading>{{entered.cursor, *next}} : std::nullopt;
		}

	private:
		// The extra word of a cancel that, when it is taken, leaves by the part's end command instead.
		static constexpr u32 leaves_by_end = 0x3fff;
		// The execute cursor that stands for the part's last one.
		static constexpr u32 last_cursor = 0xff;
		static constexpr std::size_t max_parts = 8, max_entries = 512;
		// How a transition was made: by a picked command, by the end command on the last cursor, or by a command of the end
		// target run inside the end command's window. The last never keeps the cursor.
		enum class via : std::uint8_t
		{
			command,
			natural,
			chain
		};
		// A command that can be picked. plain, free and escape say what its requirements allow (see requirements).
		struct entry
		{
			u32 input = 0, data = 0;
			std::uint16_t target = 0, first = 0, last = 0, execute = 0;
			bool plain = false, free = false, escape = false;
		};
		// A part's pickable commands in list order, groups expanded in place, and its end command.
		struct part
		{
			u32 at = 0, length = 0, flags = 0;
			bool attack = false;
			std::vector<entry> entries;
			entry end;
		};
		struct stop
		{
			u32 free = 0;
			state at = state::stand;
		};
		// What a part does from its entry cursor: free or down, or hands over to `target`; `left` is its last input
		// cursor.
		struct course
		{
			enum class kind : std::uint8_t
			{
				free,
				down,
				hand_over
			} is = kind::free;
			u32 cursor = 0, left = 0, target = 0, data = 0, execute = 0;
			via how = via::command;
			state at = state::stand;
		};
		// A part on the walked path, for its escapes: the cursor it was entered on, the offset of its cursor 0 and the cursor
		// it was left on.
		struct visit
		{
			u32 at = 0, cursor = 0, offset = 0, left = 0;
		};
		struct entered_at
		{
			u32 cursor = 1;
			bool kept = false;
		};

		u32 bank;
		contact outcome;
		bool reaction;
		Word word;
		Half half;

		static bool guards(u32 flags)
		{
			namespace frames = pbd::practice::frames;
			return (flags & frames::guarding_flag) && !(flags & (frames::falling_flag | frames::airborne_flag));
		}
		static bool knocked_down(u32 flags)
		{
			return pbd::practice::frames::knocked_down(flags);
		}
		static void note(reading& out, u32 at)
		{
			if (!at)
				return;
			for (u32 index = 0; index < out.path_count; ++index)
				if (out.path[index] == at)
					return;
			if (out.path_count < out.path.size())
				out.path[out.path_count++] = at;
		}
		bool is_part(u32 at) const
		{
			return move_data::contains(bank, move_data::moves, at, word);
		}
		bool attack(u32 at) const
		{
			return pbd::practice::frames::attack_window(half(at + move_field::attack_first), half(at + move_field::attack_last), half(at + move_field::length));
		}
		u32 record(u32 target) const
		{
			return move_data::target_move(bank, target, word);
		}
		// The stance a target returns the fighter to, if it is standing or crouching.
		std::optional<state> neutral(u32 target) const
		{
			const u32 stance = move_data::stance_of(bank, target, word);
			if (!stance)
				return {};
			return stance == move_data::standing ? state::stand : state::crouch;
		}
		// How the fighter stands in the part at `at`.
		state standing(u32 at) const
		{
			if (at == record(move_data::standing))
				return state::stand;
			if (at == record(move_data::crouching))
				return state::crouch;
			return state::stance;
		}
		// Reads a requirement list for the plain path, a free part's input and an escape.
		void requirements(u32 list, entry& out) const
		{
			bool plain = true, free = true, escape = true;
			for (unsigned index = 0; index < 16; ++index, list += moveset_field::requirement_bytes)
			{
				if (!move_data::contains(bank, move_data::requirements, list, word))
					break;
				const u32 id = half(list);
				if (id == move_data::requirement_end)
				{
					out.plain = plain;
					out.free = free;
					out.escape = escape;
					return;
				}
				if (id == 0)
					continue;
				free = false;
				// These three ask what the move's contact was.
				plain = plain && ((id == 42 && outcome == contact::hit) || (id == 43 && outcome == contact::block) ||
									 (id == 44 && outcome == contact::unavailable));
				escape = escape && (id >= 0x8000 || (id >= 113 && id <= 116));
			}
			out.plain = out.free = out.escape = false;
		}
		entry read_entry(u32 command, u32 input) const
		{
			entry out;
			out.input = input;
			const u32 data = word(command + cancel_field::extra);
			out.data = move_data::contains(bank, move_data::extras, data, word) ? word(data) : move_data::plain_entry;
			out.target = static_cast<std::uint16_t>(half(command + cancel_field::target));
			out.first = static_cast<std::uint16_t>(half(command + cancel_field::first));
			out.last = static_cast<std::uint16_t>(half(command + cancel_field::last));
			out.execute = static_cast<std::uint16_t>(half(command + cancel_field::start));
			if (input != move_data::end_input)
				requirements(word(command + cancel_field::requirements), out);
			return out;
		}
		bool load(u32 at, part& out) const
		{
			out.entries.clear();
			if (!is_part(at))
				return false;
			out.at = at;
			out.length = half(at + move_field::length);
			out.flags = word(at + move_field::flags);
			out.attack = attack(at);
			if (!out.length || out.length > 32767)
				return false;
			const u32 last = move_data::walk_cancels(bank, at, word, half, [&](u32 command, u32 input)
				{
					if (out.entries.size() == max_entries)
						return true;
					out.entries.push_back(read_entry(command, input));
					return false;
				});
			if (!last)
				return false;
			out.end = read_entry(last, move_data::end_input);
			return true;
		}
		// An input that makes its fighter free: one that asks for nothing else and leads into an attack or to standing or
		// crouching.
		bool action(const entry& command) const
		{
			if (!command.input || !command.free || command.data == leaves_by_end)
				return false;
			if (neutral(command.target))
				return true;
			const u32 at = command.target < move_data::first_alias ? record(command.target) : 0;
			return at && attack(at);
		}
		static u32 execute_cursor(const entry& command, u32 length)
		{
			return command.execute == last_cursor ? length : command.execute;
		}
		// The cursor a command taken on `taken` executes on: its execute cursor, not before the cursor it was taken on and
		// at the latest on the part's last cursor.
		static u32 executes(const entry& command, u32 taken, u32 length)
		{
			return (std::min)((std::max)(taken, execute_cursor(command, length)), length);
		}
		// The first cursor a transition's target shows, from the low 14 bits of its extra word, clamped to the target's
		// length.
		entered_at entry_cursor(u32 target_at, u32 data, u32 cursor, u32 execute, via how) const
		{
			const u32 length = (std::max)(half(target_at + move_field::length), 1u);
			const u32 first = half(target_at + move_field::attack_first), last = half(target_at + move_field::attack_last);
			u32 value = data & 0x3fff;
			const u32 low = value & 0x3f;
			const bool short_form = low >= 2 && low <= 4;
			if ((value & 0x3c00) == 0x400)
			{
				if (first && execute + 1 < last && length >= last)
					value = short_form ? value : ((value & ~0x3fu) | 2);
				else if (short_form)
					value = 0x213;
			}
			else if (low <= 11 && ((0x81cu >> low) & 1) && !first)
				value = 0x213;
			return prepared_cursor(target_at, value, cursor, execute, how);
		}
		// The mapping from an adjusted form to the target's entry cursor. A queued move's entry parameter is already
		// adjusted for its target, so only this step remains for it.
		entered_at prepared_cursor(u32 target_at, u32 value, u32 cursor, u32 execute, via how) const
		{
			const u32 length = (std::max)(half(target_at + move_field::length), 1u);
			const u32 first = half(target_at + move_field::attack_first), last = half(target_at + move_field::attack_last);
			entered_at out;
			switch (value & 0x3c00)
			{
			case 0x0000:
			case 0x0800:
			case 0x0c00:
			case 0x1000:
			case 0x1800: break;
			case 0x0400:
				if (how != via::chain && !(first && (length < first || last < cursor)))
					out = {cursor + 1, true};
				break;
			case 0x1400: out = {cursor + 1, true}; break;
			case 0x2000: out = {execute, false}; break;
			default: out = {cursor, true}; break;
			}
			out.cursor = (std::clamp)(out.cursor, 1u, length);
			return out;
		}
		// The first cursor from `from` on at which a property of the part sets flags that can guard, or, with `down`, those
		// of a knockdown.
		std::optional<u32> property_flags(u32 at, u32 from, bool down) const
		{
			// The property whose value holds the flags in its high half.
			constexpr u32 sets_flags = 0x8073;
			std::optional<u32> found;
			u32 property = word(at + move_field::properties);
			for (unsigned index = 0; property && index < 16; ++index, property += property_field::bytes)
			{
				if (!move_data::contains(bank, move_data::properties, property, word))
					break;
				const u32 frame = half(property + property_field::frame);
				if (!frame || frame > 32767)
					break;
				if (half(property + property_field::id) != sets_flags || frame < from || (found && *found <= frame))
					continue;
				const u32 flags = word(property + property_field::value) >> 16;
				if (down ? knocked_down(flags) : guards(flags))
					found = frame;
			}
			return found;
		}
		// The end command's window, where the target's cursor-1 commands already run.
		std::optional<course> chain(const entry& end) const
		{
			part target;
			const u32 at = record(end.target);
			if (!at || !load(at, target))
				return {};
			const bool floor = move_data::is_floor_alias(end.target);
			for (const entry& command : target.entries)
			{
				if (command.first > 1 || command.last < 1)
					continue;
				if (command.input)
				{
					if (floor ? command.escape && command.data != leaves_by_end : !target.attack && action(command))
					{
						course out;
						out.is = floor ? course::kind::down : course::kind::free;
						out.target = end.target;
						out.at = floor ? state::down : standing(at);
						return out;
					}
					continue;
				}
				if (!command.plain)
					continue;
				if (command.data == leaves_by_end)
					return {};
				course out;
				out.is = course::kind::hand_over;
				out.target = command.target;
				out.data = command.data;
				out.execute = end.first;
				out.how = via::chain;
				return out;
			}
			return {};
		}
		// What part `p` does without input from cursor `from`, taking the first matching command on each cursor.
		std::vector<u32> follow_cursors(const part& p, u32 from, u32 length, bool checks, std::optional<u32>& guard) const
		{
			std::vector<u32> cursors{from, length};
			const auto add = [&](u32 cursor)
			{
				if (cursor >= from && cursor <= length)
					cursors.push_back(cursor);
			};
			for (const entry& command : p.entries)
			{
				add(command.first);
				add(command.last + 1u);
			}
			add(p.end.first);
			if (checks)
			{
				if (guards(p.flags))
					guard = from;
				if (const auto property = property_flags(p.at, from, false); property && (!guard || *property < *guard))
					guard = property;
				if (guard)
					add(*guard);
			}
			std::sort(cursors.begin(), cursors.end());
			cursors.erase(std::unique(cursors.begin(), cursors.end()), cursors.end());

			return cursors;
		}

		std::optional<course> follow(const part& p, u32 from, bool checks, std::optional<u32>* own, std::optional<u32>* inputs) const;
		// Walks from part `at` shown on `cursor`, noting the plain path, free cursor and escapes in `out`.
		std::optional<stop> run(u32 at, u32 cursor, u32 offset, bool committed, reading* out) const;
		// A part met again on the same cursor (a loop), or one past the limit: free where its inputs open, or on the cursor.
		std::optional<stop> loop(u32 at, u32 cursor, u32 offset) const
		{
			part p;
			if (!load(at, p))
				return {};
			std::optional<u32> inputs;
			follow(p, cursor, false, nullptr, &inputs);
			return stop{offset + (inputs ? *inputs : (std::min)(cursor, p.length)), standing(at)};
		}
		// A walk stopped on the floor: the escapes of the parts before it (tech rolls) are noted.
		std::optional<stop> finish(stop found, const std::array<visit, max_parts>& visits, std::size_t parts, bool committed_attack, reading* out) const
		{
			if (out)
			{
				reading escapes;
				collect(visits, parts, committed_attack, ~0u, escapes);
				copy_escapes(escapes, *out);
			}
			return found;
		}
		static void copy_escapes(const reading& from, reading& to)
		{
			to.escape = from.escape;
			to.escape_target = from.escape_target;
			to.routes = from.routes;
			to.route_count = from.route_count;
		}
		// Collects the non-attack escapes that free the fighter before `before`, the fastest route per target.
		void collect(const std::array<visit, max_parts>& visits, std::size_t parts, bool committed_attack, u32 before, reading& out) const;
		static void add_route(reading& out, std::array<u32, 4>& totals, const pbd::practice::frames::escape_route& route, u32 total)
		{
			if (!out.escape || total < *out.escape)
			{
				out.escape = total;
				out.escape_target = route.target;
			}
			std::size_t slot = out.route_count;
			for (std::size_t index = 0; index < out.route_count; ++index)
				if (out.routes[index].target == route.target)
					slot = index;
			if (slot == out.route_count && out.route_count == out.routes.size())
			{
				// Full: the slowest route gives way to a faster one.
				slot = 0;
				for (std::size_t index = 1; index < out.routes.size(); ++index)
					if (totals[index] > totals[slot])
						slot = index;
			}
			if (slot < out.route_count && totals[slot] <= total)
				return;
			if (slot == out.route_count)
				++out.route_count;
			out.routes[slot] = route;
			totals[slot] = total;
		}
	};

	// A move's readiness from the loaded bank: the frame on which the fighter is free again, how it stands then, and
	// the escapes on the way, by applying the move data's command rules for at most eight parts.
	template <class Word, class Half>
	std::optional<pbd::practice::frames::readiness_reading> readiness(u32 bank, u32 allocation, u32 cursor,
		pbd::practice::frames::contact outcome, Word word, Half half, bool reaction = false)
	{
		if (!move_data::moveset_address(bank))
			return {};
		return readiness_walk<Word, Half>(bank, outcome, reaction, word, half).committed(allocation, cursor);
	}
	template <class Word, class Half>
	std::optional<queued_reading> queued_readiness(u32 bank, u32 allocation, u32 execute, u32 parameter,
		pbd::practice::frames::contact outcome, Word word, Half half)
	{
		if (!move_data::moveset_address(bank))
			return {};
		return readiness_walk<Word, Half>(bank, outcome, false, word, half).queued(allocation, execute, parameter);
	}
} // namespace pbd::move_list

#include "Emu/PBD/core/practice/pbd_move_readiness_impl.h"
