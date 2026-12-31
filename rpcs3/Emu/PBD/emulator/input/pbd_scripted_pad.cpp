#include "stdafx.h"
#include "pbd_scripted_pad.h"
#include "pbd_first_run_report.h"
#include "pbd_input_live.h"

#include "Emu/Cell/Modules/cellPad.h"
#include "Emu/Cell/Modules/pbd_input_script_runtime.h"
#include "Emu/Cell/Modules/pbd_input_trace.h"
#include "Emu/Io/pad_types.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/session/pbd_fight_tape.h"
#include "Emu/PBD/core/session/pbd_setup_capture.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/System.h"
#include "Input/pad_thread.h"

#include <memory>
#include <optional>

namespace pbd
{
	static fight_tape_clock& input_tape_clock()
	{
		static fight_tape_clock clock;
		return clock;
	}
	// Boundary observation must not load a scripted pad polling before its first eligible device read.
	bool fight_tape_enabled()
	{
		return input_script_fight_mode().load(std::memory_order_acquire);
	}
	void observe_fight_tape(std::uint32_t boundary, std::optional<std::uint32_t> scene, std::optional<std::uint32_t> pending, std::optional<std::uint32_t> ordinal,
		std::uint32_t delay)
	{
		input_tape_clock().observe(boundary, scene, pending, ordinal, delay);
	}
	std::optional<input_script_output> fight_tape_at(std::uint32_t port, std::uint64_t applied_boundary)
	{
		const auto frame = input_tape_clock().frame(applied_boundary);
		return frame ? get_input_script().at_frame(port, *frame) : std::nullopt;
	}
	static std::optional<input_script_output> next_pad_tape_sample(std::uint32_t port)
	{
		auto& tape = get_input_script();
		if (!tape.fight_anchored())
		{
			if (!tape.enabled())
				return std::nullopt;
			const auto& config = configuration::current();
			const auto* save = config.find_native("PBD_INPUT_TAPE_SAVESTATE");
			if (save && env::is(save, "1"))
			{
				if (!tape.admit_checkpoint(session_mode::practice_rewind()))
				{
					pbd_input_script_log.error("Practice checkpoint tape disabled: only port 0 may be scripted.");
					return std::nullopt;
				}
				const auto* verify = config.find_native("PBD_FIRST_RUN_VERIFY_PATH");
				return tape.next(port, port == 0 && verify && *verify);
			}
			return tape.next(port);
		}
		const auto frame = input_tape_clock().poll_frame();
		return frame ? tape.at_frame(port, *frame) : std::nullopt;
	}
} // namespace pbd

namespace pbd::pad_read
{
	bool virtual_pads(const port_read& r)
	{
		const auto& pads = r.handler.GetPads();
		return pads[0] && pads[1] && pads[0]->ldd && pads[1]->ldd &&
		       r.config.is_reportedly_connected(0) && r.config.is_reportedly_connected(1) && pads[0]->is_connected() && pads[1]->is_connected();
	}

	namespace
	{
		// Closed-loop first-run channel (pbd_input_live.h). Port 0 only; port 1 stays the virtual pad.
		void live_input(const port_read& r)
		{
			pbd::input_live::pad_facts facts;
			facts.virtual_pads = virtual_pads(r);
			if (facts.virtual_pads)
			{
				const CellPadData& other = r.handler.GetPads()[1]->ldd_data;
				facts.port1_neutral = other.button[CELL_PAD_BTN_OFFSET_DIGITAL1] == 0 && other.button[CELL_PAD_BTN_OFFSET_DIGITAL2] == 0 &&
				                      other.button[CELL_PAD_BTN_OFFSET_ANALOG_RIGHT_X] == 128 && other.button[CELL_PAD_BTN_OFFSET_ANALOG_RIGHT_Y] == 128 &&
				                      other.button[CELL_PAD_BTN_OFFSET_ANALOG_LEFT_X] == 128 && other.button[CELL_PAD_BTN_OFFSET_ANALOG_LEFT_Y] == 128;
			}
			const auto [digital1, digital2] = pbd::input_live::get().next(facts);
			fill_canonical(r.data, r.config.port_setting[r.port], digital1, digital2);
		}

		// PBD_INPUT_TAPE_SAVESTATE=1 saves a savestate and stops when the input script's last event is applied,
		// so a character-select savestate can be made from a fresh boot without keyboard input or window focus.
		void finish_script(const port_read& r, const pbd::input_script_output& scripted, const pbd::env::native_char* verification_path)
		{
			static atomic_t<bool> script_saved{false};
			const pbd::env::native_char* flag = pbd::configuration::current().find_native("PBD_INPUT_TAPE_SAVESTATE");
			if (!flag || !pbd::env::is(flag, "1") || script_saved.exchange(true))
				return;
			const pbd::env::native_char* run_id_wide = pbd::configuration::current().find_native("PBD_FIRST_RUN_RUN_ID");
			const pbd::env::native_char* exe_sha_wide = pbd::configuration::current().find_native("PBD_FIRST_RUN_EXE_SHA256");
			bool verified = !verification_path || !*verification_path;
			if (verification_path && *verification_path && run_id_wide && *run_id_wide && exe_sha_wide && *exe_sha_wide)
				verified = first_run_report::write(r, scripted, verification_path, run_id_wide, exe_sha_wide);
			pbd_input_script_log.warning("Input tape finished on port %u at poll %u: %s and stopping (PBD_INPUT_TAPE_SAVESTATE)",
				r.port, scripted.poll, verified ? "saving a savestate" : "verification refused; not saving");
			// This is a pad poll, in the middle of a frame: the state is saved by the game's main thread at its next frame
			// boundary (pbd_setup_capture.h). A game whose boundary cannot do that ends without a state.
			if (verified && pbd::setup_capture::served().load(std::memory_order_acquire))
			{
				pbd::setup_capture::request(static_cast<u64>(Emu.GetEmulationIdentifier()));
				return;
			}
			if (verified)
				pbd_input_script_log.error("Input tape: this game's frame boundary cannot save a state (no frame-boundary callback, or the game is not "
				                           "compiled); stopping without one");
			Emu.CallFromMainThread([]()
				{
					Emu.Kill(true, false);
				});
		}

		void script_input(const port_read& r, const pbd::input_script_output& scripted)
		{
			const pbd::env::native_char* verification_path = pbd::configuration::current().find_native("PBD_FIRST_RUN_VERIFY_PATH");
			if (r.port == 0 && verification_path && *verification_path && scripted.completed_action)
				first_run_report::observe(scripted);
			if (scripted.poll % 300 == 0)
				pbd_input_script_log.notice(
					"Input tape port %u at poll %u (digital1 0x%x digital2 0x%x)", r.port, scripted.poll, scripted.sample.digital1, scripted.sample.digital2);
			if (scripted.final)
				finish_script(r, scripted, verification_path);
			fill_canonical(r.data, r.config.port_setting[r.port], scripted.sample.digital1, scripted.sample.digital2,
				scripted.sample.sticks);
			if (r.observation)
			{
				r.observation->has_script_poll = true;
				r.observation->script_poll = scripted.poll;
			}
			// Force the real device state to be sent on the first poll after release.
			if (scripted.final)
				r.handler.GetPads()[r.port]->m_buffer_cleared = true;
		}
	} // namespace

	bool scripted_input(const port_read& r)
	{
		const PadInfo& rinfo = r.handler.GetInfo();
		if (!(rinfo.system_info & CELL_PAD_INFO_INTERCEPTED) && !rinfo.ignore_input)
		{
			if (r.port == 0 && pbd::input_live::get().enabled())
			{
				live_input(r);
				return true;
			}
			if (const auto scripted = pbd::next_pad_tape_sample(r.port))
			{
				script_input(r, *scripted);
				return true;
			}
			return false;
		}
		if (r.port == 0 && pbd::input_live::get().enabled())
		{
			pbd::input_live::get().note_intercepted();
		}
		return false;
	}
} // namespace pbd::pad_read
