#pragma once

#include "util/types.hpp"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/practice/pbd_practice_stage.h"
#include "pbd_practice_callback_owner.h"
#include "Emu/PBD/core/practice/pbd_practice_punish.h"
#include "Emu/PBD/core/practice/pbd_practice_recording_guard.h"
#include "Emu/PBD/core/practice/pbd_practice_wakeup.h"
#include "Emu/PBD/core/practice/pbd_practice_throw_escape.h"
#include <array>
#include <memory>

class ppu_thread;
namespace pbd::practice::frames
{
	struct attack_result;
	struct calculated;
} // namespace pbd::practice::frames
namespace pbd::practice
{
	struct feedback;
}

namespace pbd::practice::native
{
	// The stock routines the Practice operations call: the menu sound, the options commit, the command list and the
	// character select request.
	inline constexpr u32 menu_sound = 0xac9b8, options_commit = 0x456a4, command_list = 0x1ce80, character_select = 0x4e9dc;
	// The move code's events frame_event reads: a move's preview, commit, transition, recovery and terminal frames, which
	// hold the actor in r31, and a contact between the fighters, which holds it in r3.
	namespace frame_site
	{
		inline constexpr auto& code = executables::retail.match.code;
		inline constexpr auto& punish_code = executables::retail.match.punish_code;
		inline constexpr u32 preview = 0xf0600, commit = executables::retail.match.commit(), transition = code.addresses[1],
							 recovery = 0xf0764, terminal = code.addresses[2], contact = executables::retail.match.contact();
		inline constexpr std::array<u32, 6> all{preview, commit, transition, recovery, terminal, contact};
		// The return address of the call that applies a contact, after the call that classifies it.
		inline constexpr u32 contact_applied = executables::retail.match.contact_applied();
	} // namespace frame_site
	using wakeup_view = pbd::practice::wakeup_observation;
	std::optional<wakeup_view> read_wakeup(unsigned side = 1) noexcept;
	// The dummy while it is held in a throw whose escape window is open; nothing otherwise.
	std::optional<pbd::practice::throw_escape_view> read_throw_escape() noexcept;
	struct guard_state
	{
		getup_guard_rule getup;
		dummy_recording_guard recording;
		bool movement = false;
	};
	using guard_owner = callback_owner<guard_state>;
	// Bound by live Practice alone. This display never belongs to a replay keyframe or a remembered situation.
	struct punish_display
	{
		punish::popup word;
		// The dummy's side is never drawn. A player who turns the dummy's reversal around takes its word over.
		punish::popup dummy;
		u64 generation = 0;
	};
	using punish_owner = callback_owner<punish_display>;
	// At every Practice boundary removes the dummy's guard while it gets up if the chosen action never guards; the
	// Movement dummy never guards.
	void getup_guard(guard_owner& owner, u32 chosen_action, bool movement = false, bool recording = false) noexcept;
	// option_restore writes all five menu options at once (values packed by pbd::practice::pack_game_options).
	enum class operation : u8
	{
		sound,
		option_commit,
		command_list,
		character_select,
		option_restore,
		stage_load
	};
	enum class option : u8
	{
		action,
		counter,
		command_capture,
		attack_data,
		hit_analysis
	};
	enum class sound : u32
	{
		cursor = 2,
		cancel = 3,
		confirm = 6
	};
	struct request
	{
		operation kind = operation::sound;
		option choice = option::action;
		u32 value = 0;
		u64 generation = 0;
		u32 boundary = 0;
		u32 menu_choice = 0; // Guard and Random share native values with other choices.

		// A stage has its full loading interval once the queued call can actually run.
		void dispatch_at(u32 index) noexcept
		{
			if (kind == operation::stage_load)
				boundary = index;
		}
	};
	struct owner_view
	{
		u64 generation = 0;
		u32 practice = 0, initiating = 0, opponent = 0, port = 0;
		bool owned = false, pause_acknowledged = false;
	};
	struct result
	{
		u32 entry = 0;
		bool accepted = false, preserved = false, readback = false;
		bool load_started = false;
	};
	bool in_native_call() noexcept;
	bool boundary_ready(const ppu_thread& ppu) noexcept;
	bool boundary_readable(const ppu_thread& ppu) noexcept;
	bool start_models_match(const std::array<u32, 2>& rows) noexcept;
	owner_view inspect(bool owned) noexcept;
	result execute(ppu_thread& ppu, const request& command, const owner_view& owner, stage::load_watch& load) noexcept;
	void frame_event(ppu_thread& ppu, u32 address) noexcept;
	void frame_boundary(u32 counter, bool valid, bool completed = true) noexcept;
	void frame_reset() noexcept;
	// Each side's latest attack with the whiff the game showed.
	const std::array<pbd::practice::frames::attack_result, 2>& frame_attacks() noexcept;
	// Each side's latest attack and its advantage from move data at contact.
	const std::array<pbd::practice::frames::calculated, 2>& frame_calculated() noexcept;
	struct frame_state;
	std::shared_ptr<const frame_state> frame_save() noexcept;
	void frame_restore(const std::shared_ptr<const frame_state>& saved) noexcept;
	void frame_feedback(std::array<pbd::practice::feedback, 2>& out) noexcept;
} // namespace pbd::practice::native
