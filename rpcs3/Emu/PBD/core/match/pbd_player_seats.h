#pragma once

#include "Emu/PBD/core/input/pbd_controller_mapper.h"

#include <array>
#include <cassert>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>

// Offline play's two local players. Start joins a free player and locks it to that controller until it is unplugged;
// while a controller is asked a question only it answers, and its buttons reach the game only after release.
namespace pbd::controllers::seats
{
	inline constexpr unsigned players = 2;

	struct pad
	{
		std::string id, name;
		std::uint32_t buttons = 0; // logical bits (pbd_controller_mapper.h bit())
	};

	// The question on screen: which player `device` is. Left/Right choose the player; Down reaches Button setup.
	struct prompt
	{
		bool open = false;
		std::string device, name;
		unsigned player = 0;
		bool setup_focused = false;
		bool operator==(const prompt&) const = default;
	};

	struct view
	{
		prompt question;
		// Each player's controller, by id and by name (empty without one).
		std::array<std::string, players> ids{}, names{};
		std::uint64_t revision = 0;
	};

	enum class outcome
	{
		none,
		seated,
		setup
	};

	class table
	{
		std::array<std::string, players> m_seat{};
		std::map<std::string, std::string, std::less<>> m_names;
		std::map<std::string, std::uint32_t, std::less<>> m_last;
		std::set<std::string, std::less<>> m_release;
		prompt m_prompt;
		std::uint64_t m_revision = 1;
		// The controller that answered last, and the player it chose or its Button setup.
		std::string m_answered;
		unsigned m_answered_player = 0;

		int seat_of(std::string_view id) const;

		void ask(const std::string& id, unsigned seat);

		// The asked controller gives nothing to the game until every button it holds now is up.
		void close();

		// `id` becomes `player`; the controller there before takes `id`'s old player, so the two trade sides.
		void seat(unsigned player, const std::string& id);

		outcome answer(std::uint32_t pressed);

	public:
		// Every connected controller's report this poll.
		outcome update(std::span<const pad> pads);

		// `id`, a controller without a player, takes `player` while it has none. That press only joins: the controller gives the
		// game nothing until it has let go. True when the controller took the player.
		bool claim(unsigned player, const std::string& id);

		// Both players free, and nobody asked. A button held now is let go before it joins or reaches the game.
		void reset();

		const std::string& player(unsigned i) const
		{
			assert(i < players);
			return m_seat[i];
		}
		bool seated(std::string_view id) const
		{
			return seat_of(id) >= 0;
		}

		// Input that stays out of the game: the asked controller, and one still holding a button from its answer.
		bool withheld(std::string_view id) const
		{
			return (m_prompt.open && m_prompt.device == id) || m_release.contains(id);
		}

		// The controller that answered last (outcome::seated, outcome::setup) and the player it chose.
		const std::string& answered() const
		{
			return m_answered;
		}
		unsigned answered_player() const
		{
			return m_answered_player;
		}

		view snapshot() const;
	};

	// The table's view for the overlay to draw.
	void publish(const view& value);
	view read();
} // namespace pbd::controllers::seats
