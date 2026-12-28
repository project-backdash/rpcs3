#pragma once

#include "Emu/PBD/core/practice/pbd_practice_frame_model.h"
#include "Emu/PBD/core/practice/pbd_practice_startup.h"

namespace pbd::practice::frames
{
	// A stock commit at cursor c on frame t reaches cursor n on frame t + n - c. Advantage compares the move-data
	// readiness of both fighters at each contact; the queued reaction can commit up to two frames after contact.
	class calculator
	{
		struct motion
		{
			bool known = false;
			std::uint32_t move = 0;
			// The frame on which the move's cursor would have read 0.
			std::int64_t origin = 0;
		};
		struct waiting
		{
			bool active = false;
			tick at = 0;
		};
		// A fighter's latest reading in absolute frames, from its latest attack, reaction, cancel or contact. close is the last
		// frame on which one of its escapes can still be committed; once it passes, the fighter took the plain branch.
		struct standing
		{
			bool valid = false, settled = false;
			std::int64_t close = 0;
			std::optional<std::int64_t> ready, alt;
			ready_state state = ready_state::stand;
			readiness_reading data;
		};
		void remember(unsigned side, std::int64_t origin, const std::optional<readiness_reading>& reading);
		// `side` took a branch of its latest reading: the plain one, or the escape that leaves it free on frame `realized`.
		void settle(unsigned side, branch taken, std::optional<std::int64_t> realized = {});
		// The side was free on `frame`, earlier than its reading said (it attacked out of a stance before that).
		void observed_free(unsigned side, std::int64_t frame);
		std::array<standing, 2> readings{};
		// Whether latest[side]'s attacker frames follow readings[side], whether latest[1 - side]'s defender frames do, and
		// whether the side's latest commit was an attack.
		std::array<bool, 2> drives{}, defends{}, attacking{};
		std::array<motion, 2> motions{};
		std::array<startup_sequence, 2> startups{};
		// Indexed by attacker: a contact whose reaction has not started yet.
		std::array<waiting, 2> pending{};
		// Indexed by fighter: hit since its own last attack, so a wall reaction it enters belongs to the opponent's result.
		std::array<bool, 2> struck{};
		struct queued_cancel
		{
			std::uint32_t source = 0, target = 0, cursor = 1, revision = 0;
			tick commits = 0;
			readiness_reading data;
		};
		std::array<std::optional<queued_cancel>, 2> previews{};
		std::array<calculated, 2> shown{};
		std::uint32_t revision = 0;

		struct move_commit
		{
			unsigned side;
			std::uint32_t move, cursor;
			std::int64_t at, origin;
			std::optional<readiness_reading> reading;
			std::optional<std::int64_t> ready, alt;
			ready_state state;
		};

		bool choose_reading(const move_commit& c, bool attack, bool after_attack);
		bool apply_reaction(const move_commit& c, bool reaction);
		void apply_wall(unsigned side);
		void start_attack(const move_commit& c, std::optional<std::uint32_t> last_active, std::optional<std::uint32_t> startup);
		void continue_move(const move_commit& c, bool reacted, bool chose);

	public:
		static constexpr tick reaction_delay = 2;
		std::array<calculated, 2> latest{};

		void reset();
		void clear_preview(unsigned side);
		// Only a move actually accepted into the game's queue is previewed. The committed readings stay intact until its
		// commit arrives, so a replaced queue, an interruption or a restart can discard the preview without restoring data.
		void preview_cancel(unsigned side, std::uint32_t source, std::uint32_t target, tick now, tick commits,
			std::uint32_t cursor, const std::optional<readiness_reading>& data);
		void check_queue(unsigned side, std::uint32_t source, std::uint32_t target);
		const std::array<calculated, 2>& displayed();
		// Whether a commit of `side` on frame `now` is the reaction to the opponent's latest contact.
		bool reacting(unsigned side, tick now) const;
		// A fighter commits `move` at `cursor` on frame `now`; its readiness gives the frame it is free again, its
		// state and escapes.
		void commit_reading(unsigned side, std::uint32_t move, tick now, std::uint32_t cursor, const std::optional<readiness_reading>& data,
			bool attack, std::optional<std::uint32_t> last_active = {}, std::optional<std::uint32_t> startup = {}, bool wall = false,
			bool windup = false);
		// `side` entered the thrower's half of a connected throw (a move of throw_level): the game enters it only once the
		// throw has caught, so the result is a throw whatever the contact reads.
		void throw_connected(unsigned side);
		// The start of frame `now`: an attack whose active frames ended without a contact shows its whiff recovery, and a
		// reading whose escapes can no longer be committed took its plain branch.
		void boundary(tick now);
		// The game applied a contact of `attacker`'s move to the other fighter on frame `now`; `label` is what it led to
		// (classify) and `level` the hit level the contact check read (hit_level_text).
		void applied_contact(unsigned attacker, contact kind, tick now, outcome_label label = outcome_label::none, std::uint32_t level = 0);
		// The attacker's move read again on the contact frame, now that the contact kind is known; its origin stays the
		// commit's.
		void reread(unsigned attacker, std::uint32_t move, const std::optional<readiness_reading>& reading);
	};
} // namespace pbd::practice::frames
