#pragma once

#include "Emu/PBD/core/practice/pbd_practice_frame_model.h"

namespace pbd::practice::frames
{
	// A fighter's latest attack, and its whiff once it has recovered without touching anything.
	struct attack_result
	{
		std::uint32_t move = 0, revision = 0;
		std::optional<std::uint32_t> startup{};
		std::optional<std::int32_t> on_whiff{};
		std::optional<tick> last_active{}, ready{};
	};

	// Counts a whiff from the attack's last active frame to the fighter's first free one, as the game reaches them. The panel
	// shows it for a move whose data the calculator cannot read. Events come from the points where the game applies a move
	// transition, an end command and a contact. No elapsed wall time, learned resting pose or animation duration says that a
	// fighter is free.
	class whiff_tracker
	{
		struct attempt
		{
			bool active = false;
			tick started = 0;
			std::uint32_t last_active = 0;
		};
		std::array<attempt, 2> attempts{};
		std::array<std::uint32_t, 2> current{};
		std::optional<tick> clock;
		std::uint32_t revision = 0;

		void clear_whiff(unsigned side);

	public:
		std::array<attack_result, 2> latest{};
		void reset();
		void boundary(tick frame);
		void commit(unsigned side, std::uint32_t move, std::optional<std::uint32_t> attack_startup, bool attack = false,
			std::optional<std::uint32_t> fixed_last_active = {});
		void applied_contact(unsigned attacker);
		void actionable(unsigned side, std::uint32_t move, std::uint32_t cursor);
		void reject_recovery(unsigned side, std::uint32_t move);
	};
} // namespace pbd::practice::frames
