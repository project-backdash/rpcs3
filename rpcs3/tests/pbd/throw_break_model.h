#pragma once

// The held fighter of the throw break tests: guest memory with movesets laid out as the game's loader leaves them, one tick in the
// game's update order with the rule's probes in it, and the run of one hold on one PC.
#include "pbd_test.h"

#include "Emu/PBD/core/game/pbd_actor_layout.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"
#include "Emu/PBD/core/practice/pbd_throw_break.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace throw_fixture
{
	using namespace pbd::throw_break;
	using pbd::test::check;
	namespace actor_field = pbd::actor_field;
	namespace moveset_field = pbd::moveset_field;
	namespace move_field = pbd::move_field;
	namespace cancel_field = pbd::cancel_field;
	using s64 = std::int64_t;
	using u64 = std::uint64_t;

	// Raw words as PBD injects them. The model's fighter faces right (facing 0), so forward is right.
	inline constexpr u16 one = pbd::pad_bits::square, two = pbd::pad_bits::triangle, three = pbd::pad_bits::cross, four = pbd::pad_bits::circle,
						 both = one | two;
	using pbd::pad_bits::up;
	inline constexpr u16 forward = pbd::pad_bits::right, pad_down = pbd::pad_bits::down, pad_back = pbd::pad_bits::left;
	inline constexpr u16 start_button = pbd::pad_bits::start, select_button = pbd::pad_bits::select;
	inline constexpr u32 side_0 = pbd::replay_memory::actors, side_1 = pbd::replay_memory::actors + pbd::replay_memory::actor_stride;
	// The class words a pair commits: the holder's move started it (class 0x1800), the held fighter's is its reaction.
	inline constexpr u16 pair_class = 0x1ad6, reaction_class = 0x1f57;
	inline constexpr u32 bank_space = 0x20000000;

	// What the input update stores in the slot.
	constexpr u16 held_mask(u16 raw)
	{
		return static_cast<u16>(pbd::pad_bits::mapped_mask(raw));
	}

	template <typename Byte>
	constexpr u16 read16(const Byte& byte, u32 address)
	{
		return static_cast<u16>(byte(address) << 8 | byte(address + 1));
	}

	template <typename Byte>
	constexpr u32 read32(const Byte& byte, u32 address)
	{
		return u32{read16(byte, address)} << 16 | read16(byte, address + 2);
	}

	template <typename Byte, typename T>
	bool read_field(const Byte& byte, u32 at, T& value)
	{
		u32 field = 0;
		for (u32 i = 0; i < sizeof(T); ++i)
			field = (field << 8) | byte(at + i);
		value = static_cast<T>(field);
		return true;
	}

	// Guest memory: big-endian, zero where nothing was written.
	struct memory
	{
		std::vector<std::pair<u32, std::array<u8, 4096>>> pages;

		template <typename T>
		bool operator()(u32 address, T& value) const
		{
			return read_field(*this, address, value);
		}
		u8 operator()(u32 address) const
		{
			for (const auto& [page, bytes] : pages)
				if (page == address >> 12)
					return bytes[address & 0xfff];
			return 0;
		}
		u8& at(u32 address)
		{
			for (auto& [page, bytes] : pages)
				if (page == address >> 12)
					return bytes[address & 0xfff];
			pages.push_back({address >> 12, {}});
			return pages.back().second[address & 0xfff];
		}
		void put8(u32 address, u8 value)
		{
			at(address) = value;
		}
		void put16(u32 address, u16 value)
		{
			put8(address, static_cast<u8>(value >> 8));
			put8(address + 1, static_cast<u8>(value));
		}
		void put32(u32 address, u32 value)
		{
			put16(address, static_cast<u16>(value >> 16));
			put16(address + 2, static_cast<u16>(value));
		}
		u64 checksum() const
		{
			auto sorted = pages;
			std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b)
				{
					return a.first < b.first;
				});
			u64 hash = 0xcbf29ce484222325ull;
			for (const auto& [page, bytes] : sorted)
			{
				if (std::all_of(bytes.begin(), bytes.end(), [](u8 value)
						{
							return value == 0;
						}))
					continue;
				for (const u32 value : {page >> 24, page >> 16, page >> 8, page})
					hash = (hash ^ (value & 0xff)) * 0x100000001b3ull;
				for (const u8 value : bytes)
					hash = (hash ^ value) * 0x100000001b3ull;
			}
			return hash;
		}
	};

	// The loaded movesets, which nothing writes, and the state a run writes.
	struct guest
	{
		const memory* banks = nullptr;
		memory state;

		template <typename T>
		bool operator()(u32 address, T& value) const
		{
			return read_field(*this, address, value);
		}
		u8 operator()(u32 address) const
		{
			return address >= bank_space ? (*banks)(address) : state(address);
		}
	};

	// The latch's choice: 1+2 when both are held and either is fresh, else a fresh 1, else a fresh 2.
	enum class break_class : u8
	{
		none,
		one,
		two,
		both,
	};

	constexpr break_class classify(u16 held, u16 pressed)
	{
		if ((held & both) == both && (pressed & both))
			return break_class::both;
		if (pressed & one)
			return break_class::one;
		if (pressed & two)
			return break_class::two;
		return break_class::none;
	}

	inline u16 requirement_for(break_class wanted)
	{
		return wanted == break_class::one ? moves::break_one : wanted == break_class::two ? moves::break_two :
		                                                                                    moves::break_both;
	}

	// What the step leaves for the scan and the history: the fresh and held buttons as the command fields keep them (1, 2, 4
	// and 8 for buttons 1 to 4), and the direction fields actor_field::direction_held and direction_changed.
	struct step_fields
	{
		u8 fresh = 0, held = 0;
		u16 direction = 0x20, changed = 1;

		bool operator==(const step_fields&) const = default;
	};

	constexpr u8 nibble(u16 mask)
	{
		return static_cast<u8>((mask & one ? 1 : 0) | (mask & two ? 2 : 0) | (mask & three ? 4 : 0) | (mask & four ? 8 : 0));
	}

	struct cancel_def
	{
		u16 direction = 0, buttons = 0;
		std::vector<std::array<u16, 2>> requirements{}; // id, parameter; none: [0]
		int target = -1;
		u16 first = 1, last = 1, start = 1; // the window, and the frame from which the target commits
		u16 entry = 1;                      // the frame the target starts at
		u16 option = 0;                     // beyond the 0x01 the loader sets on a cancel without a command
		u16 group = 0;                      // a group jump's group
		u32 extra = 0x80;                   // a plain entry unless the cancel specifies another class
	};

	struct move_def
	{
		u32 bank = 1; // 0: the fighter's own moveset, 1: the opponent's
		std::vector<cancel_def> cancels{};
		bool final = false; // the run ends when it is committed
	};

	struct sequence_def
	{
		u16 frames = 0;
		std::vector<u8> presses{}; // button nibbles, oldest first
	};

	struct moveset_def
	{
		std::vector<move_def> moves{};
		std::vector<std::vector<cancel_def>> groups{};
		std::vector<sequence_def> sequences{}; // direction 0x8007 + index

		std::size_t index(int move) const
		{
			check(move >= 0 && static_cast<std::size_t>(move) < moves.size(), "missing move in the scenario");
			return static_cast<std::size_t>(move);
		}
	};

	inline cancel_def on(u16 direction, u16 buttons, int target, u16 first, u16 last, u16 start = 1)
	{
		cancel_def cancel;
		cancel.direction = direction;
		cancel.buttons = buttons;
		cancel.target = target;
		cancel.first = first;
		cancel.last = last;
		cancel.start = start;
		return cancel;
	}

	inline cancel_def automatic(int target, u16 frame)
	{
		return on(0, 0, target, frame, frame, frame);
	}

	inline cancel_def break_cancel(break_class wanted, int target, u16 first, u16 last, u16 start)
	{
		cancel_def cancel = on(0, 0, target, first, last, start);
		cancel.requirements = {{requirement_for(wanted), 0}};
		return cancel;
	}

	inline cancel_def group_jump(u16 group)
	{
		cancel_def cancel;
		cancel.direction = moves::group_jump;
		cancel.group = group;
		return cancel;
	}

	// A tech roll as thrown moves hold it: any of the buttons fresh (0x1000), extra word 0x90.
	inline cancel_def tech_roll(int target, u16 first, u16 last, u16 buttons = 0x100f)
	{
		cancel_def cancel = on(0, buttons, target, first, last);
		cancel.extra = 0x90;
		return cancel;
	}

	// Lays out a moveset the way the loader leaves a bank, once in each bank: header, moves, cancels with their
	// requirement lists and extra words, the group cancel table and the input sequences.
	struct layout
	{
		static constexpr std::array<u32, 2> base{0x21000000, 0x21400000};
		memory banks;
		std::array<std::vector<u32>, 2> moves;
	};

	inline layout lay_out(const moveset_def& set, bool terminate_requirements = true)
	{
		layout out;
		for (u32 bank = 0; bank < 2; ++bank)
		{
			const u32 base = layout::base[bank], groups = base + 0x8000, sequences = base + 0x60000;
			u32 cancel = base + 0x10000, requirement = base + 0x30000, extra = base + 0x50000, presses = base + 0x61000;
			out.banks.put32(base + moveset_field::moves, base + 0x1000);
			out.banks.put32(base + moveset_field::move_count, static_cast<u32>(set.moves.size()));
			out.banks.put32(base + moveset_field::cancels, cancel);
			out.banks.put32(base + moveset_field::extras, extra);
			out.banks.put32(base + moveset_field::group_cancels, groups);
			out.banks.put32(base + moveset_field::sequences, sequences);
			for (u32 at = 0; at < set.sequences.size(); ++at)
			{
				const sequence_def& sequence = set.sequences[at];
				out.banks.put16(sequences + 8 * at, sequence.frames);
				out.banks.put16(sequences + 8 * at + 2, static_cast<u16>(sequence.presses.size()));
				out.banks.put32(sequences + 8 * at + 4, presses);
				for (const u8 buttons : sequence.presses)
				{
					out.banks.put16(presses, 0x20);
					out.banks.put16(presses + 2, buttons);
					presses += 4;
				}
			}
			std::vector<u16> group_start;
			const auto put = [&](u32 at, const cancel_def& c)
			{
				out.banks.put16(at, c.direction);
				out.banks.put16(at + cancel_field::buttons, c.buttons);
				out.banks.put32(at + cancel_field::requirements, requirement);
				for (const auto& [id, parameter] : c.requirements.empty() ? std::vector<std::array<u16, 2>>(1, std::array<u16, 2>{0, 0}) : c.requirements)
				{
					out.banks.put16(requirement, id);
					out.banks.put16(requirement + 2, parameter);
					requirement += moves::requirement_stride;
				}
				if (terminate_requirements)
					out.banks.put16(requirement, moves::requirement_end);
				requirement += moves::requirement_stride;
				out.banks.put16(
					at + cancel_field::target, c.direction == moves::group_jump ? group_start.at(c.group) : static_cast<u16>(std::max(c.target, 0)));
				out.banks.put16(at + cancel_field::first, c.first);
				out.banks.put16(at + cancel_field::last, c.last);
				out.banks.put16(at + cancel_field::start, c.start);
				const u16 taken = c.target < 0 ? 0 : pbd::move_data::option_taken;
				out.banks.put16(at + cancel_field::option, static_cast<u16>(c.option | taken | (c.direction || c.buttons ? 0 : moves::option_unread)));
				out.banks.put32(at + cancel_field::extra, extra);
				out.banks.put32(extra, c.extra);
				extra += 4;
			};
			u16 entry = 0;
			for (const auto& list : set.groups)
			{
				group_start.push_back(entry);
				entry = static_cast<u16>(entry + list.size() + 1);
			}
			entry = 0;
			for (const auto& list : set.groups)
			{
				for (const cancel_def& c : list)
					put(groups + cancel_field::bytes * entry++, c);
				out.banks.put16(groups + cancel_field::bytes * entry++, moves::group_return);
			}
			for (u32 m = 0; m < set.moves.size(); ++m)
			{
				const u32 move = base + 0x1000 + move_field::bytes * m;
				out.moves[bank].push_back(move);
				out.banks.put32(move + move_field::cancels, cancel);
				for (const cancel_def& c : set.moves[m].cancels)
				{
					put(cancel, c);
					cancel += cancel_field::bytes;
				}
				out.banks.put16(cancel, moves::cancel_end);
				cancel += cancel_field::bytes;
			}
			out.banks.put32(base + moveset_field::cancels + 4, (cancel - base - 0x10000) / cancel_field::bytes);
			out.banks.put32(base + moveset_field::group_cancels + 4, entry);
			out.banks.put32(base + moveset_field::extras + 4, (extra - base - 0x50000) / 4);
		}
		return out;
	}

	// A moveset with its layout.
	struct world
	{
		moveset_def set;
		layout lay;

		explicit world(moveset_def definition)
			: set(std::move(definition)), lay(lay_out(set))
		{
		}
	};

	// The probe a run uses.
	enum class hook
	{
		none,
		rule,
		miss_command, // the first read of the held move cannot supply its command buttons
		forget_used,  // the rule, but it forgets the presses it used, so their copies in the stock words fire again
		without_view, // the rule, but the scan sees the stock direction fields
	};

	// The thrower's side of a hold, where a run plays it: the other port's word commits the held fighter's next move when
	// it presses `buttons` (held masks; none: at the first such frame) while the fighter runs move `from` within frames
	// first..last, as the thrower's scan of the tick before queues the pair and the commit phase commits it. A move the held
	// fighter queued itself goes first. The pair puts the thrower's actor in move `holder` from frame 1, where one is given.
	struct thrower_cancel
	{
		int from = 0;
		u16 buttons = 0;
		u16 first = 1, last = 0xffff;
		int target = 1;
		u16 entry = 1;
		int holder = -1;
	};

	struct scenario
	{
		const world* w = nullptr;
		int neutral = 0, held = 1; // the fighter's move before the grab, and the move the grab commits
		u32 grab = 12;
		u32 ticks = 120;
		std::vector<u16> samples{}; // raw words, indexed by the boundary at which the player's pad was read
		u32 delay = 0, lookahead = 0;
		hook hooks = hook::none;
		// Ticks with life 0, the game's no-fresh frame, a paused simulation, a step word Practice blanks, and input mode 0,
		// which sets actor_field::previous_held to the word instead of stepping.
		std::vector<u32> closed_gate{}, no_fresh{}, paused{}, blanked{}, edge_reset{};
		bool practice = false;    // the words come from the rows as Practice keeps them: the word before the delay, 2048 rows
		bool version_two = false; // replay a recording made under the old bank rule
		bool shared = false;      // a mirror match in which both fighters run one loaded moveset
		bool computer = false;
		bool tech_rolls = false; // only version 2 can count landing options as escapes
		u32 actor = side_0;
		u16 port = 0;
		u16 attacker_choice = 0;               // what requirement 208 compares with
		std::vector<thrower_cancel> thrower{}; // the other port's moves on the held fighter
		int holder = -1;                       // the thrower's move from the grab, in its actor
		// Ticks at which the thrower commits a move of its own moveset from a cancel that starts no pair (a walk, a throw
		// attempt), while the held fighter runs on.
		std::vector<std::pair<u32, int>> thrower_own{};
		bool snapshots = false;
	};

	struct outcome
	{
		std::vector<std::pair<u32, int>> commits; // from the grab on: the tick and the move
		const char* refusal = nullptr;
		u8 wanted = 0;
		bool matched = false;
		u16 guess = 0;
		bool slot_changed = false;  // a step left the slot other than the input update stored it
		std::vector<u64> snapshots; // the state memory after each tick
		std::vector<step_fields> history;
		std::vector<std::array<port_record, 2>> rows;

		bool operator==(const outcome& other) const
		{
			return commits == other.commits && !refusal == !other.refusal && wanted == other.wanted && matched == other.matched &&
			       guess == other.guess;
		}
		int last_move() const
		{
			return commits.empty() ? -1 : commits.back().second;
		}
		std::optional<u32> committed(int move) const
		{
			for (const auto& [tick, committed_move] : commits)
				if (committed_move == move)
					return tick;
			return std::nullopt;
		}
		// How many presses of each button the step fired.
		std::array<u32, 4> fired() const
		{
			std::array<u32, 4> out{};
			for (const step_fields& step : history)
				for (u32 button = 0; button < 4; ++button)
					out[button] += static_cast<u32>(step.fresh >> button) & 1u;
			return out;
		}
	};

	inline bool says(const char* refusal, std::string_view expected)
	{
		return refusal && expected == refusal;
	}

	inline bool listed(const std::vector<u32>& ticks, u32 tick)
	{
		return std::find(ticks.begin(), ticks.end(), tick) != ticks.end();
	}

	// Practice keeps this many rows (practice_window).
	inline constexpr u32 practice_rows = 2048;

	inline bool sequence_matches(const sequence_def& sequence, const std::vector<step_fields>& history)
	{
		if (history.empty() || sequence.presses.empty())
			return false;
		const std::size_t newest = history.size() - 1;
		if ((history[newest].fresh & sequence.presses.back()) != sequence.presses.back())
			return false;
		std::size_t remaining = sequence.presses.size() - 1;
		for (std::size_t ago = 1; remaining && ago <= newest && ago < sequence.frames; ++ago)
		{
			const auto mask = sequence.presses[remaining - 1];
			if ((history[newest - ago].fresh & mask) == mask)
				--remaining;
		}
		return remaining == 0;
	}

	// The command matcher on what the scan reads: the direction half against direction_held, and with 0x400 against
	// direction_changed too; then the button code (0x2000: one listed button fresh and all held; 0x1000: one fresh; neither: all fresh
	// on the frame; 0x4000: nothing fresh; 0x4001: nothing held), or a sequence read from the command history.
	inline bool command_matches(const cancel_def& c, const step_fields& now, const std::vector<step_fields>& history, const moveset_def& set)
	{
		if (c.direction >= moves::first_sequence)
			return sequence_matches(set.sequences.at(c.direction - moves::first_sequence), history);
		if (const u16 way = c.direction & 0x87ff)
		{
			if ((way & 0x400) && !(way & now.changed))
				return false;
			if (!(way & now.direction))
				return false;
		}
		const u16 code = c.buttons, listed_buttons = code & 0xf;
		if (code == 0)
			return true;
		if (code == 0x4000)
			return now.fresh == 0;
		if (code == 0x4001)
			return now.held == 0;
		if (code & 0x2000)
			return (now.fresh & listed_buttons) && (now.held & listed_buttons) == listed_buttons;
		if (code & 0x1000)
			return (now.fresh & listed_buttons) != 0;
		return (now.fresh & listed_buttons) == listed_buttons;
	}

	struct queued_move
	{
		int target;
		u16 at, entry;
	};

	// The thrown fighter's game state: what a checkpoint keeps and a correction restores.
	struct fighter
	{
		guest g;
		int current = -1;
		std::optional<queued_move> queued;
		std::vector<step_fields> history;
		u16 guess = 0;
		u16 thrower_last = 0, thrower_before = 0; // the other port's held masks at the last two steps
		bool ended = false;                       // the final move is committed
		const char* refusal = nullptr;
		bool slot_changed = false; // a step left the slot other than the input update stored it
		std::vector<std::pair<u32, int>> commits;

		// Everything a combat hash would see, and more: the state memory, the move, the queue and the input history.
		template <typename Mix>
		void visit_proof(Mix&& mix) const
		{
			std::vector<std::size_t> order(g.state.pages.size());
			for (std::size_t at = 0; at < order.size(); ++at)
				order[at] = at;
			std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b)
				{
					return g.state.pages[a].first < g.state.pages[b].first;
				});
			for (const std::size_t at : order)
			{
				const auto& [page, bytes] = g.state.pages[at];
				std::array<u64, 512> words{};
				std::memcpy(words.data(), bytes.data(), bytes.size());
				if (std::all_of(words.begin(), words.end(), [](u64 word)
						{
							return word == 0;
						}))
					continue;
				mix(page);
				for (const u64 word : words)
					mix(word);
			}
			mix(static_cast<u64>(current));
			mix(queued ? (u64{static_cast<u32>(queued->target)} << 32 | u64{queued->at} << 16 | queued->entry) : ~u64{0});
			mix(u64{guess} << 32 | u64{thrower_last} << 16 | thrower_before);
			mix(u64{ended} << 1 | u64{refusal != nullptr});
			for (const step_fields& step : history)
				mix(u64{step.fresh} | u64{step.held} << 8 | u64{step.direction} << 16 | u64{step.changed} << 32);
			for (const auto& [tick, move] : commits)
				mix(u64{tick} << 32 | static_cast<u32>(move));
		}
		u64 digest() const
		{
			u64 hash = 0xcbf29ce484222325ull;
			visit_proof([&](u64 value)
				{
					hash = (hash ^ value) * 0x100000001b3ull;
				});
			return hash;
		}
		std::vector<u8> proof_bytes() const
		{
			std::vector<u8> bytes;
			visit_proof([&](u64 value)
				{
					for (u32 shift = 0; shift < 64; shift += 8)
						bytes.push_back(static_cast<u8>(value >> shift));
				});
			return bytes;
		}
	};

	// A commit: the move runs from `frame` with the class word it was queued with in actor_field::move_class, and the
	// queued class is cleared.
	inline void commit(const scenario& c, fighter& f, int move, u16 frame, u16 klass)
	{
		const auto index = c.w->set.index(move);
		const u32 bank = c.shared ? 0 : c.w->set.moves[index].bank;
		memory& state = f.g.state;
		state.put32(c.actor + actor_field::move, c.w->lay.moves[bank][index]);
		state.put32(c.actor + actor_field::move_moveset, layout::base[bank]);
		state.put16(c.actor + actor_field::frame, frame);
		state.put16(c.actor + actor_field::move_class, klass);
		state.put32(c.actor + actor_field::queued_move, 0);
		state.put16(c.actor + actor_field::queued_class, 0);
		state.put8(c.actor + actor_field::escape_wanted, 0);
		state.put8(c.actor + actor_field::escape_matched, 0);
		f.current = move;
	}

	// The other fighter's actor: the thrower's.
	inline u32 thrower_actor(const scenario& c)
	{
		return c.actor == side_0 ? side_1 : side_0;
	}

	// A pair: the held fighter commits `move` with the reaction's class word, and the thrower's
	// actor `holder` of the thrower's moveset from frame 1 with the pair's, where one is given.
	inline void give(const scenario& c, fighter& f, int move, u16 frame, int holder)
	{
		commit(c, f, move, frame, reaction_class);
		if (holder < 0)
			return;
		memory& state = f.g.state;
		const u32 other = thrower_actor(c);
		const u32 bank = c.shared ? 0 : 1;
		state.put32(other + actor_field::moveset, layout::base[bank]);
		state.put32(other + actor_field::move_moveset, layout::base[bank]);
		state.put32(other + actor_field::move, c.w->lay.moves[bank][c.w->set.index(holder)]);
		state.put16(other + actor_field::frame, 1);
		state.put16(other + actor_field::move_class, pair_class);
	}

	inline fighter start(const scenario& c)
	{
		fighter f;
		f.g.banks = &c.w->lay.banks;
		memory& state = f.g.state;
		const u32 a = c.actor;
		state.put32(a + actor_field::controller, c.computer ? 0x01000000u : a == side_1 ? 0x00000101u :
																						  0u);
		state.put16(a + actor_field::port, c.port);
		state.put32(a + actor_field::moveset, layout::base[0]);
		state.put32(a + actor_field::life, 0x00910000u);
		state.put32(a + actor_field::direction_held, 0x00200001u);
		if (c.practice)
			state.put32(game_mode, practice_mode);
		commit(c, f, c.neutral, 1, 0);
		return f;
	}

	// The rule at the probes of one tick, run on the model's own memory. `held_at(port, source)` gives the words the rule
	// reads ahead. session_probes in throw_break_session_test.cpp hands the same four probes to a session.
	template <typename Words>
	struct rule_probes
	{
		const scenario& c;
		span_cache& spans;
		std::array<port_record, 2>& row;
		const u32 t;
		const std::array<u32, 2>& ahead;
		Words& held_at;
		port_record& record = row[c.port];
		u32 stock_fields = 0;

		bool on() const
		{
			return c.hooks != hook::none;
		}
		auto span_of(const guest& g) const
		{
			return [this, &g](u32 move, u32 moveset)
			{
				if (c.hooks == hook::miss_command && t == c.grab)
				{
					const auto buttons = read32(g, move + move_field::cancels) + cancel_field::buttons;
					return spans.get([&](u32 at, auto& value)
						{
							return at != buttons && g(at, value);
						},
						move, moveset, record.bank_rule);
				}
				return spans.get(g, move, moveset, record.bank_rule);
			};
		}

		void load_word(fighter& f)
		{
			if (!on() || c.computer)
				return;
			if (c.version_two)
				record.bank_rule = true;
			if (c.hooks == hook::forget_used)
			{
				record.escape.early = {};
				record.escape.used_held = 0;
			}
			step_plan plan = at_word_load(f.g, c.actor, *read_actor_checked(f.g, c.actor), c.port, t, ahead, row, c.tech_rolls, span_of(f.g), held_at);
			if (plan.refusal)
			{
				f.refusal = plan.refusal;
				return;
			}
			if (c.hooks == hook::without_view)
				plan.view.reset();
			take_plan(record, plan);
			if (plan.slot)
				f.g.state.put32(slot_of(c.port), *plan.slot);
			if (plan.previous_held)
				f.g.state.put32(c.actor + actor_field::previous_held, *plan.previous_held);
		}
		void latch(fighter& f, u16 held, u16 pressed)
		{
			const auto actor = read_actor_checked(f.g, c.actor);
			note_step(record, *actor, held);
			if (!on())
				return;
			f.refusal = check_latch_entry(f.g, c.actor, *actor, record, {held, pressed});
			if (!f.refusal && record.loaded() && record.slot != record.stock)
				f.g.state.put32(slot_of(c.port), record.stock);
		}
		bool view() const
		{
			return on() && record.loaded() && record.view;
		}
		void enter_scan(fighter& f)
		{
			if (on() && record.loaded() && record.scan_latch && !record.blanked)
			{
				const u32 at = c.actor + actor_field::escape_latch;
				f.g.state.put32(at, latch_word(read32(f.g, at), *record.scan_latch));
			}
			if (on() && record.loaded() && record.scan_buttons.mask && !record.blanked)
			{
				const u32 at = c.actor + actor_field::buttons;
				record.saved_buttons = read16(f.g, at);
				f.g.state.put16(at, record.scan_buttons.apply(*record.saved_buttons));
			}
			stock_fields = read32(f.g, c.actor + actor_field::direction_held);
			if (view())
				f.g.state.put32(c.actor + actor_field::direction_held, record.view_fields);
		}
		void leave_scan(fighter& f)
		{
			if (record.saved_buttons)
			{
				f.g.state.put16(c.actor + actor_field::buttons, *record.saved_buttons);
				record.saved_buttons.reset();
			}
			if (view())
				f.g.state.put32(c.actor + actor_field::direction_held, stock_fields);
		}
	};

	// One tick of the thrown fighter in guest memory, in the game's update order: the input update stores the
	// word the tick runs (`executed`, raw) in the slot; then commit and frame advance; then the input step: the no-fresh
	// mark, the word load (the rule's first probe), held and pressed from the slot and previous_held, Practice's blank and
	// the life gate, the direction fields, the latch entry (the second probe), the latch, the command fields and history,
	// previous_held takes held; then the cancel scan between its entry and exit probes. `thrower` is the other port's raw word.
	template <typename Probes>
	void tick(const scenario& c, fighter& f, Probes&& probes, u32 t, u16 executed, u16 thrower = 0)
	{
		if (f.ended || f.refusal)
			return;
		const moveset_def& set = c.w->set;
		guest& g = f.g;
		memory& state = g.state;
		const u32 a = c.actor;
		const u16 port = c.port;
		state.put32(slot_of(port), held_mask(executed));
		if (listed(c.paused, t))
			return;
		// Commit phase: the thrower's frame advances, and a pair or a move of its own puts it back at 1.
		if (const u32 other = thrower_actor(c); read32(g, other + actor_field::move))
			state.put16(other + actor_field::frame, static_cast<u16>(read16(g, other + actor_field::frame) + 1));
		for (const auto& [at, move] : c.thrower_own)
			if (at == t)
			{
				const u32 other = thrower_actor(c);
				state.put32(other + actor_field::move, c.w->lay.moves[c.shared ? 0 : 1][set.index(move)]);
				state.put16(other + actor_field::frame, 1);
				state.put16(other + actor_field::move_class, 0x0080);
			}
		const u16 frame = read16(g, a + actor_field::frame);
		const u16 thrower_pressed = static_cast<u16>(f.thrower_last & ~f.thrower_before);
		const auto pair = std::find_if(c.thrower.begin(), c.thrower.end(), [&](const thrower_cancel& p)
			{
				return p.from == f.current && p.first <= frame && frame <= p.last && (thrower_pressed & p.buttons) == p.buttons;
			});
		if (t == c.grab)
		{
			f.queued.reset();
			give(c, f, c.held, 1, c.holder);
			f.commits.push_back({t, c.held});
		}
		else if (f.queued && frame >= f.queued->at)
		{
			commit(c, f, f.queued->target, f.queued->entry, read16(g, a + actor_field::queued_class));
			f.commits.push_back({t, f.queued->target});
			f.queued.reset();
			if (set.moves[set.index(f.current)].final)
			{
				f.ended = true;
				return;
			}
		}
		else if (!f.queued && pair != c.thrower.end())
		{
			give(c, f, pair->target, pair->entry, pair->holder);
			f.commits.push_back({t, pair->target});
			if (set.moves[set.index(f.current)].final)
			{
				f.ended = true;
				return;
			}
		}
		else
			state.put16(a + actor_field::frame, static_cast<u16>(frame + 1));
		// Input step.
		if (listed(c.edge_reset, t))
			state.put32(a + actor_field::previous_held, held_mask(executed));
		else
		{
			const bool gate = !listed(c.closed_gate, t);
			state.put32(a + actor_field::life, gate ? 0x00910000u : 0u);
			if (listed(c.no_fresh, t))
				state.put32(a + actor_field::previous_held, no_fresh_mark);
			probes.load_word(f);
			if (f.refusal)
				return;
			const u32 previous = read32(g, a + actor_field::previous_held);
			u16 held = static_cast<u16>(read32(g, slot_of(port)));
			u16 pressed = static_cast<u16>(held & ~previous);
			if (listed(c.blanked, t) || !gate)
				held = pressed = 0;
			const u32 fields = direction_fields(held, pressed, previous, read16(g, a + actor_field::direction_held), g(a + actor_field::input_facing));
			probes.latch(f, held, pressed);
			if (f.refusal)
				return;
			f.slot_changed = f.slot_changed || read32(g, slot_of(port)) != held_mask(executed);
			if (!(g(a + actor_field::escape_wanted) && g(a + actor_field::escape_latch)))
				state.put8(a + actor_field::escape_latch, static_cast<u8>(classify(held, pressed)));
			state.put16(a + actor_field::buttons, static_cast<u16>(nibble(pressed) | (nibble(held) << 4)));
			state.put32(a + actor_field::direction_held, fields);
			f.history.push_back({nibble(pressed), nibble(held), static_cast<u16>(fields >> 16), static_cast<u16>(fields)});
			state.put32(a + actor_field::previous_held, held);
		}
		f.thrower_before = f.thrower_last;
		f.thrower_last = held_mask(thrower);
		// Cancel scan, skipped while a move is queued, between the scan probes.
		if (f.queued)
			return;
		probes.enter_scan(f);
		const u16 now_frame = read16(g, a + actor_field::frame);
		step_fields now = f.history.empty() ? step_fields{} : f.history.back();
		const u16 buttons = read16(g, a + actor_field::buttons);
		now.fresh = buttons & 15;
		now.held = (buttons >> 4) & 15;
		now.direction = read16(g, a + actor_field::direction_held);
		now.changed = read16(g, a + actor_field::direction_changed);
		const auto consider = [&](const cancel_def& cancel)
		{
			if (now_frame < cancel.first || now_frame > cancel.last || (cancel.option & moves::option_skipped))
				return false;
			const bool command = cancel.direction || cancel.buttons;
			if (command && !(cancel.option & moves::option_unread) && !command_matches(cancel, now, f.history, set))
				return false;
			for (const auto& [id, parameter] : cancel.requirements)
			{
				if (moves::is_break(id))
				{
					const auto wanted = static_cast<u8>(id - moves::break_one + 1);
					state.put8(a + actor_field::escape_wanted, wanted);
					state.put8(a + actor_field::escape_matched, g(a + actor_field::escape_latch) == wanted);
					if (!g(a + actor_field::escape_matched))
						return false;
				}
				else if (id == 0x8060)
					f.guess = parameter;
				else if (id == 208 && c.attacker_choice != parameter)
					return false;
			}
			// A queue of the fighter's own writes the cancel's class word.
			f.queued = queued_move{cancel.target, cancel.start, cancel.entry};
			const auto target = set.index(cancel.target);
			state.put32(a + actor_field::queued_move, c.w->lay.moves[c.shared ? 0 : set.moves[target].bank][target]);
			state.put16(a + actor_field::queued_class, static_cast<u16>(cancel.extra & 0x3fff));
			return true;
		};
		for (const cancel_def& cancel : set.moves[set.index(f.current)].cancels)
		{
			bool matched = false;
			if (cancel.direction == moves::group_jump)
			{
				for (const cancel_def& entry : set.groups.at(cancel.group))
					if ((matched = consider(entry)))
						break;
			}
			else
				matched = consider(cancel);
			if (matched)
				break;
		}
		probes.leave_scan(f);
	}

	template <typename Words>
	void tick(const scenario& c, fighter& f, span_cache& spans, std::array<port_record, 2>& row, u32 t, u16 executed,
		const std::array<u32, 2>& ahead, Words&& held_at, u16 thrower = 0)
	{
		tick(c, f, rule_probes<std::remove_reference_t<Words>>{c, spans, row, t, ahead, held_at}, t, executed, thrower);
	}

	// One fighter's run on one PC. A session holds the words each tick runs: tick t runs the sample of boundary t - delay,
	// and at tick t the words through t + delay are fixed.
	inline outcome run(const scenario& c)
	{
		fighter f = start(c);
		const u16 port = c.port;
		const auto sampled = [&](s64 boundary) -> u16
		{
			if (boundary < 0)
				return 0;
			const auto at = static_cast<std::size_t>(boundary);
			return at < c.samples.size() ? c.samples[at] : u16{0};
		};
		const auto executed = [&](u32 tick)
		{
			return sampled(static_cast<s64>(tick) - c.delay);
		};
		std::vector<std::array<port_record, 2>> rows(c.ticks);
		span_cache spans;
		std::array<u32, 2> ahead{};
		ahead[port] = c.lookahead;
		outcome out;
		for (u32 t = 0; t < c.ticks; ++t)
		{
			auto& row = rows[t];
			auto& record = row[port];
			if (c.practice)
			{
				record.practice_word = sampled(t);
				record.practice_delay = static_cast<u8>(c.delay);
				if (t >= practice_rows)
					rows[t - practice_rows] = {};
			}
			carry(record, t ? &rows[t - 1][port] : nullptr, t);
			const auto held_at = [&](u16 at_port, u32 source) -> std::optional<u16>
			{
				if (at_port != port)
					return std::nullopt;
				if (c.practice)
				{
					const auto word = practice_word_at(record, t, source - ahead[port]);
					return word ? std::optional<u16>{held_mask(*word)} : std::nullopt;
				}
				if (source > t + c.delay)
					return std::nullopt;
				return held_mask(executed(source));
			};
			tick(c, f, spans, row, t, executed(t), ahead, held_at);
			if (f.ended || f.refusal)
				break;
			if (c.snapshots)
				out.snapshots.push_back(f.g.state.checksum());
		}
		out.commits = f.commits;
		out.refusal = f.refusal;
		out.slot_changed = f.slot_changed;
		out.wanted = f.g(c.actor + actor_field::escape_wanted);
		out.matched = f.g(c.actor + actor_field::escape_matched) != 0;
		out.guess = f.guess;
		out.history = std::move(f.history);
		if (!c.practice)
			out.rows = std::move(rows);
		return out;
	}
} // namespace throw_fixture
