#pragma once

#include "pbd_versus_model.h"

#include <array>
#include <utility>

namespace pbd::versus
{
	class director
	{
		struct plan
		{
			next choice = next::rematch;
			pbd::rematch::selection selected;
			bool choose_stage = false, submitted = false;
		};
		std::array<setup, sides> m_setup{};
		std::array<std::string, sides> m_setup_device{};
		menu m_menu{};
		std::optional<plan> m_plan;
		bool m_played = false;
		std::optional<unsigned> m_loser;
		pbd::rematch::selection m_previous;
		bool m_known = false;
		u32 m_tick = 0, m_load_from = 0;
		std::array<bool, sides> m_release{};
		// Set for each player by a failed load, until that player chooses again.
		std::array<bool, sides> m_rechoose{};
		std::array<u16, sides> m_last{};
		std::string m_notice;
		u32 m_notice_until = 0, m_menu_from = 0;
		std::array<u32, sides> m_leave_hold{};

		void release_all();
		void start(next choice, u32 random);
		void choose_stage(u16 pressed);
		// The next game while it is being chosen and loaded, the menu after a game, and the select with each player's
		// Controller Setup.
		void run_plan(bool at_select, u16 pressed, output& out);
		void run_menu(const frame& f, output& out);
		void run_setups(const frame& f, const std::array<u16, sides>& pressed, output& out);

	public:
		void load_failed();
		// The game refused a direct load. One that had set nothing goes back to the select; false when the game cannot go on.
		bool load_refused(bool partly_set);
		output step(const frame& f);
		view snapshot(const frame& f) const;
	};

	// The director's view for the overlay to draw, with a revision that changes with it.
	void publish(const view& value);
	std::pair<view, std::uint64_t> read();
} // namespace pbd::versus
