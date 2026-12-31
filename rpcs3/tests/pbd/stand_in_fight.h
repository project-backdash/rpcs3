#pragma once

// A fight against another PC, played on one game thread through the session's own callbacks.
//
// The game is a small stand-in. Its frame loop calls the session at the addresses where the game's code calls it, in the
// same order and with the same registers, and stores to guest memory between the calls. All it knows is in that memory and
// in its registers, so a correction takes it back like the real game, and what one tick got wrong stays in every later one.
//
// The other PC is the words it sends and the boundary at which each of them is there to be read. No word depends on how
// this PC plays, so nothing else of the other PC has to run.
#include "guest_memory.h"
#include "lobby_set_driver_model.h"
#include "peer_match_fixture.h"

#include "Emu/PBD/core/game/pbd_game_addresses.h"

#include <array>
#include <functional>
#include <initializer_list>
#include <optional>
#include <span>
#include <vector>

namespace pbd::test
{
	class stand_in_fight
	{
	public:
		// The first tick that may run with a predicted word, and how far one may run ahead of the words that have arrived.
		static constexpr u32 first_predicted = 4, max_prediction = 8;
		// The boundaries after the fight's last tick that still predict.
		static constexpr u32 predicted_after_fight = 2;
		// A block that is the test's own. No checkpoint copies its pages: a correction finds them by the writes to them.
		static constexpr u32 own_block = 0x20100000;

		// A word of the other PC and the boundary that finds it. `in_correction`: it comes while that boundary's correction runs.
		struct arrival
		{
			u32 tick = 0, boundary = 0;
			bool in_correction = false;
		};

		// A tick the game has run, and whether a correction ran it.
		struct played_tick
		{
			u32 tick = 0;
			bool again = false;

			bool operator==(const played_tick&) const = default;
		};

		// The pad reader writes once, before or after the game stores its masks on the same page.
		struct pad_write
		{
			static constexpr u32 address = 0x10099f38;
			u32 tick, value;
			bool first;
		};

		struct setup
		{
			u32 role = 0;
			u32 fight_ticks = 40;                  // the round's time, after which the game goes on without battle updates
			u32 delay = 2;                         // the ticks from a pad's reading to the tick that runs its word
			std::array<std::vector<u16>, 2> words; // each port's by tick
			std::vector<arrival> arrivals;         // each of the other PC's words once
			// The rows of the other PC, from which it reports the state it has confirmed.
			const std::vector<session_runtime::trace_snapshot>* reported = nullptr;
			std::function<bool(const session_runtime::trace_snapshot&)> write_trace;
			std::optional<pad_write> reader;
		};

		using battle = std::function<void(const std::array<u32, 2>& held, const std::array<u32, 2>& pressed)>;

		explicit stand_in_fight(setup settings);
		~stand_in_fight();

		// Runs the game's frame loop until its tick `through` has run and no correction is left.
		void play(u32 through, const battle& update);

		// The tick that the game runs or, between two ticks, its next one.
		u32 tick() const;

		std::vector<played_tick> played;
		std::vector<session_runtime::trace_snapshot> published;

		// The game's stores. The first one to a protected page has the session keep the page, as the fault handler has it.
		void store_bytes(u32 address, std::span<const u8> bytes);
		template <typename Value>
		void store(u32 address, Value value)
		{
			const be_t<Value> word = value;
			store_bytes(address, std::span(reinterpret_cast<const u8*>(&word), sizeof(word)));
		}
		template <typename Value>
		static Value load(u32 address)
		{
			return *vm::get_super_ptr<const be_t<Value>>(address);
		}

		// The time that the game's main thread reads.
		u64 time();
		// The seed of the C library's random generator, which the main thread keeps in its own storage.
		static constexpr u32 random_seed = 0x20001000;

		// More memory, before the first tick.
		void add_block(u32 base)
		{
			m_memory.add_block(base);
		}
		// All of the memory that a fight writes, in one piece.
		std::vector<u8> memory() const;

		ppu_thread& thread() const
		{
			return *session.owner;
		}
		session_runtime::rollback_engine& engine() const
		{
			return session.engine();
		}
		// Ends the test when the session has ended itself.
		void check_alive() const;

	private:
		struct fight_memory : guest_memory
		{
			static constexpr std::initializer_list<u32> blocks{0x10050000, 0x10080000, 0x10090000, 0x104c0000, 0x10740000, 0x20000000, 0x20010000, own_block};
			fight_memory() : guest_memory(blocks) {}
		};

		void prepare_session();
		void prepare_game();
		void frame(const battle& update);
		void call(u32 pc);
		void count_battle_update();
		u64 timebase(u32 pc);
		void fix_own_words(u32 boundary);
		void deliver(u32 boundary, bool in_correction);

		const setup m_settings;
		u32 m_words_through = 0; // the other PC has sent every word before this tick
		std::vector<bool> m_sent;
		no_kernel_objects m_objects;
		lobby_test_state::sample_document m_document;
		fight_memory m_memory;
		const bool m_saved_undo;

	public:
		peer_match_fixture session;
	};

	// The same tick with the same words, state and time.
	bool same_row(const session_runtime::trace_snapshot& a, const session_runtime::trace_snapshot& b);
} // namespace pbd::test
