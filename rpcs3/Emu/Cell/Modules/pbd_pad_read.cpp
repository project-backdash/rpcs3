#include "stdafx.h"
#include "pbd_pad_read.h"
#include "cellPad.h"
#include "pbd_input_trace.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/PBD/core/practice/pbd_practice_presentation.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/core/session/pbd_supported_title.h"
#include "Emu/PBD/emulator/customs/pbd_practice_costume.h"
#include "Emu/PBD/emulator/input/pbd_scripted_pad.h"
#ifdef PBD_DIAGNOSTIC_BUILD
#include "Emu/PBD/emulator/input/pbd_pad_synth.h"
#endif
#include "Emu/PBD/emulator/match/pbd_versus_native.h"
#include "Emu/PBD/emulator/rollback/pbd_session_hooks.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Emu/Io/pad_types.h"
#include "Emu/RSX/RSXThread.h"
#include "Input/pad_thread.h"

#include <algorithm>
#include <array>
#include <string_view>
#include <utility>

namespace pbd::pad_read
{
	namespace
	{
		// PBD canonical pad record. In a peer session (PBD_PAD_CANONICAL=1, which the launcher sets for every session with a
		// peer role) the game must see identical pad records on both machines apart from the digital words, which the
		// session input callback injects for both ports from the published inputs. A real controller's record carries device-specific
		// data (record length changing with the sensor/pressure settings, sensor words, pressure values, stick offsets) that the
		// game copies into its input region (combat region 2): without this the peers' state hashes differ even
		// with equal injected inputs. The record is rebuilt the way the diagnostic input script builds it,
		// sticks centred (the left stick is folded into the d-pad bits first so an analog stick still moves the fighter).
		bool canonical_pad()
		{
			static pbd::configuration::decoded_switch<bool> enabled;
			return enabled.get([](const auto& switches)
				{
					const char* value = switches.find("PBD_PAD_CANONICAL");
					return value && value[0] == '1' && value[1] == 0;
				});
		}

		// Practice owns START+SELECT. The raw host state remains available to the Practice controller, while the guest receives the
		// same policy as an online session: SELECT is always consumed, and START is consumed from the combination until it is released.
		bool practice_owns_input()
		{
			return pbd::session_mode::practice_rewind();
		}

		// The pad's accumulated state (not the possibly "no change" record just written): digital words as the device
		// reports them, the left stick folded into directions when the handler provides one (0/0 = no analog data).
		void canonical_record(const port_read& r, const Pad& pad)
		{
			const CellPadData& live = pad.ldd ? pad.ldd_data : pad.data;
			u16 digital1 = live.button[CELL_PAD_BTN_OFFSET_DIGITAL1], digital2 = live.button[CELL_PAD_BTN_OFFSET_DIGITAL2];
			const u16 lx = live.button[CELL_PAD_BTN_OFFSET_ANALOG_LEFT_X], ly = live.button[CELL_PAD_BTN_OFFSET_ANALOG_LEFT_Y];
			if (!pad.ldd && (lx || ly))
			{
				if (lx < 64)
					digital1 |= CELL_PAD_CTRL_LEFT;
				if (lx > 192)
					digital1 |= CELL_PAD_CTRL_RIGHT;
				if (ly < 64)
					digital1 |= CELL_PAD_CTRL_UP;
				if (ly > 192)
					digital1 |= CELL_PAD_CTRL_DOWN;
			}
#ifdef PBD_DIAGNOSTIC_BUILD
			if (!pad.ldd)
				synthesize_pad(r.port, digital1, digital2);
#endif
			fill_canonical(r.data, r.config.port_setting[r.port], digital1, digital2);
		}

		// The replay session injects both sides from its ledger. Real host input belongs exclusively to the viewer,
		// including before the first fight and during a paused menu; read_pad() still sees m_buttons_external above.
		// Never neutralize LDD/scripted sources, which are also used by the replay's checkpoint setup.
		void neutral_for_viewer(const port_read& r, const Pad& pad, bool scripted)
		{
			static pbd::configuration::decoded_switch<bool> viewer_owns_input;
			if (viewer_owns_input.get([](const auto& switches)
					{
						const auto viewer = switches.find("PBD_REPLAY_VIEWER");
						const auto controls = switches.find("PBD_REPLAY_CONTROLS");
						return viewer && std::string_view(viewer) == "1" && controls && std::string_view(controls) == "1";
					}) &&
				!pad.ldd && !scripted && r.data.len > CELL_PAD_BTN_OFFSET_DIGITAL2)
			{
				r.data.button[CELL_PAD_BTN_OFFSET_DIGITAL1] = 0;
				r.data.button[CELL_PAD_BTN_OFFSET_DIGITAL2] = 0;
				for (u32 i = CELL_PAD_BTN_OFFSET_ANALOG_RIGHT_X; i <= CELL_PAD_BTN_OFFSET_ANALOG_LEFT_Y; ++i)
					r.data.button[i] = 128;
				for (u32 i = CELL_PAD_BTN_OFFSET_PRESS_RIGHT; i <= CELL_PAD_BTN_OFFSET_PRESS_R2; ++i)
					r.data.button[i] = 0;
			}
		}

		// Every guest reader receives neutral words while Practice owns the paused frame, or while the in-game Settings menu
		// holds this PC's controllers in Practice or offline play (until their buttons are released after it closes),
		// including the second port.
		void neutral_for_menus(const port_read& r)
		{
			const bool menu_owns_ports = practice_owns_input() || pbd::session_mode::offline_play();
			if (pbd::practice::input_claim().load(std::memory_order_acquire) ||
				(menu_owns_ports && pbd::settings_menu::claimed()))
			{
				for (u32 offset = CELL_PAD_BTN_OFFSET_DIGITAL1; offset < std::min<u32>(r.data.len, CELL_PAD_MAX_CODES); ++offset)
					r.data.button[offset] = offset >= CELL_PAD_BTN_OFFSET_ANALOG_RIGHT_X && offset <= CELL_PAD_BTN_OFFSET_ANALOG_LEFT_Y ? 128 : 0;
			}
		}

		// Offline play's Versus (Emu/PBD/emulator/match/pbd_versus.h): at its character select Triangle opens Controller Setup instead of reaching
		// the game, and while a menu, a panel or a steered select holds a port the game gets the word it gives, sticks centred.
		// It steps on every read, since a read with nothing new carries no record (len 0) and the game keeps the last one: a held
		// port therefore gets a whole record each read, and once it is let go the pad resends its own state.
		void versus(const port_read& r)
		{
			if (!pbd::session_mode::offline_play() || r.port >= 2 || pbd::settings_menu::claimed())
				return;
			static std::array<bool, 2> holding{};
			const auto given = pbd::versus::at_read(r.port);
			if (given.word)
			{
				holding[r.port] = true;
				if (r.data.len < CELL_PAD_LEN_CHANGE_DEFAULT)
					r.data.len = CELL_PAD_LEN_CHANGE_DEFAULT;
				r.data.button[0] = 0;
				r.data.button[1] = (0x7 << 4) | std::min<u32>(r.data.len / 2, 15);
				for (u32 offset = CELL_PAD_BTN_OFFSET_DIGITAL1; offset < std::min<u32>(r.data.len, CELL_PAD_MAX_CODES); ++offset)
					r.data.button[offset] = offset >= CELL_PAD_BTN_OFFSET_ANALOG_RIGHT_X && offset <= CELL_PAD_BTN_OFFSET_ANALOG_LEFT_Y ? 128 : 0;
				r.data.button[CELL_PAD_BTN_OFFSET_DIGITAL1] = *given.word >> 8;
				r.data.button[CELL_PAD_BTN_OFFSET_DIGITAL2] = *given.word & 0xff;
				return;
			}
			if (holding[r.port])
			{
				holding[r.port] = false;
				r.handler.GetPads()[r.port]->m_buffer_cleared = true;
			}
			if (r.data.len <= CELL_PAD_BTN_OFFSET_DIGITAL2)
				return;
			if (given.hidden || given.added)
			{
				const u16 digital1 = r.data.button[CELL_PAD_BTN_OFFSET_DIGITAL1], digital2 = r.data.button[CELL_PAD_BTN_OFFSET_DIGITAL2];
				r.data.button[CELL_PAD_BTN_OFFSET_DIGITAL1] = ((digital1 & ~(given.hidden >> 8)) | (given.added >> 8)) & 0xff;
				r.data.button[CELL_PAD_BTN_OFFSET_DIGITAL2] = ((digital2 & ~given.hidden) | given.added) & 0xff;
				if (r.data.len > CELL_PAD_BTN_OFFSET_PRESS_L1)
				{
					// The pressure bytes follow the buttons the game now gets: Triangle's is the press L1 gave it.
					const u16 l1 = r.data.button[CELL_PAD_BTN_OFFSET_PRESS_L1];
					r.data.button[CELL_PAD_BTN_OFFSET_PRESS_TRIANGLE] = (given.added & CELL_PAD_CTRL_TRIANGLE) ? (l1 ? l1 : u16{255}) : u16{0};
					if (given.hidden & CELL_PAD_CTRL_L1)
						r.data.button[CELL_PAD_BTN_OFFSET_PRESS_L1] = 0;
				}
			}
		}

		// Practice consumes SELECT, and START from the START+SELECT combination until it is released.
		void practice_start_select(const port_read& r)
		{
			if (practice_owns_input() && r.data.len > CELL_PAD_BTN_OFFSET_DIGITAL1)
			{
				static std::array<bool, CELL_MAX_PADS> start_held{};
				const u16 raw = r.data.button[CELL_PAD_BTN_OFFSET_DIGITAL1];
				const bool select = (raw & CELL_PAD_CTRL_SELECT) != 0;
				const bool start = (raw & CELL_PAD_CTRL_START) != 0;
				start_held[r.port] = start && (select || start_held[r.port]);
				r.data.button[CELL_PAD_BTN_OFFSET_DIGITAL1] = raw & ~CELL_PAD_CTRL_SELECT;
				if (start_held[r.port])
					r.data.button[CELL_PAD_BTN_OFFSET_DIGITAL1] &= ~CELL_PAD_CTRL_START;
			}
		}

		// The record the game got, for the input diagnostics.
		void observe(const port_read& r)
		{
			if (r.observation)
			{
				r.observation->has_length = true;
				r.observation->length = r.data.len;
				if (r.observation->length > 0)
				{
					r.observation->button_count = std::min<u32>(static_cast<u32>(r.observation->length), static_cast<u32>(r.observation->button_words.size()));
					for (u32 index = 0; index < r.observation->button_count; ++index)
					{
						r.observation->button_words[index] = r.data.button[index];
					}
				}
			}
		}
	} // namespace

	void fill_canonical(CellPadData& out, u32 setting, u16 digital1, u16 digital2,
		const std::array<u8, 4>& sticks)
	{
		out.len = setting & CELL_PAD_SETTING_SENSOR_ON ? CELL_PAD_LEN_CHANGE_SENSOR_ON :
		          setting & CELL_PAD_SETTING_PRESS_ON  ? CELL_PAD_LEN_CHANGE_PRESS_ON :
		                                                 CELL_PAD_LEN_CHANGE_DEFAULT;
		std::fill(std::begin(out.button), std::end(out.button), 0);
		out.button[1] = (0x7 << 4) | std::min(out.len / 2, 15);
		out.button[CELL_PAD_BTN_OFFSET_DIGITAL1] = digital1;
		out.button[CELL_PAD_BTN_OFFSET_DIGITAL2] = digital2;
		for (u32 i = 0; i < 4; ++i)
			out.button[CELL_PAD_BTN_OFFSET_ANALOG_RIGHT_X + i] = sticks[i];
		if (setting & CELL_PAD_SETTING_PRESS_ON)
		{
			constexpr std::array<std::pair<u32, u16>, 4> d1_pressure = {{{CELL_PAD_BTN_OFFSET_PRESS_RIGHT, CELL_PAD_CTRL_RIGHT},
				{CELL_PAD_BTN_OFFSET_PRESS_LEFT, CELL_PAD_CTRL_LEFT}, {CELL_PAD_BTN_OFFSET_PRESS_UP, CELL_PAD_CTRL_UP},
				{CELL_PAD_BTN_OFFSET_PRESS_DOWN, CELL_PAD_CTRL_DOWN}}};
			constexpr std::array<std::pair<u32, u16>, 8> d2_pressure = {{{CELL_PAD_BTN_OFFSET_PRESS_TRIANGLE, CELL_PAD_CTRL_TRIANGLE},
				{CELL_PAD_BTN_OFFSET_PRESS_CIRCLE, CELL_PAD_CTRL_CIRCLE}, {CELL_PAD_BTN_OFFSET_PRESS_CROSS, CELL_PAD_CTRL_CROSS},
				{CELL_PAD_BTN_OFFSET_PRESS_SQUARE, CELL_PAD_CTRL_SQUARE}, {CELL_PAD_BTN_OFFSET_PRESS_L1, CELL_PAD_CTRL_L1},
				{CELL_PAD_BTN_OFFSET_PRESS_R1, CELL_PAD_CTRL_R1}, {CELL_PAD_BTN_OFFSET_PRESS_L2, CELL_PAD_CTRL_L2},
				{CELL_PAD_BTN_OFFSET_PRESS_R2, CELL_PAD_CTRL_R2}}};
			for (const auto& [offset, bit] : d1_pressure)
				out.button[offset] = digital1 & bit ? 255 : 0;
			for (const auto& [offset, bit] : d2_pressure)
				out.button[offset] = digital2 & bit ? 255 : 0;
		}
		if (setting & CELL_PAD_SETTING_SENSOR_ON)
		{
			out.button[CELL_PAD_BTN_OFFSET_SENSOR_X] = DEFAULT_MOTION_X;
			out.button[CELL_PAD_BTN_OFFSET_SENSOR_Y] = DEFAULT_MOTION_Y;
			out.button[CELL_PAD_BTN_OFFSET_SENSOR_Z] = DEFAULT_MOTION_Z;
			out.button[CELL_PAD_BTN_OFFSET_SENSOR_G] = DEFAULT_MOTION_G;
		}
	}

	void note_read([[maybe_unused]] u32 port)
	{
#ifdef PBD_DIAGNOSTIC_BUILD
		// When the game last read this port, for the input-age measurement.
		if (port < 2)
			g_pbd_pad_getdata_ns[port].store(pbd::steady_ns(), std::memory_order_relaxed);
#endif
	}

	void after_read(const port_read& r)
	{
		const auto& pad = r.handler.GetPads()[r.port];
		// This read has taken the buttons this PC's controller tapped since the game's previous read (Input/pbd_controller_ports.h).
		r.handler.note_game_read(*pad);
		if (!supported_title::running())
			return;
		if (canonical_pad())
			canonical_record(r, *pad);
		const bool scripted = scripted_input(r);
		neutral_for_viewer(r, *pad, scripted);
		neutral_for_menus(r);
		versus(r);
		practice_start_select(r);
		// Character select reads pads without entering the battle input callback.
		if (r.data.len > CELL_PAD_BTN_OFFSET_DIGITAL2)
		{
			const u16 raw = (r.data.button[CELL_PAD_BTN_OFFSET_DIGITAL1] << 8) | r.data.button[CELL_PAD_BTN_OFFSET_DIGITAL2];
			if (const auto selected = pbd::practice_costume::select_word(r.port, raw))
			{
				fill_canonical(r.data, r.config.port_setting[r.port], *selected >> 8, *selected & 0xff);
				// A real pad sends changes only. Resample after a synthesized confirm so the guest gets its release even
				// while the device remains held, and so a dummy's fresh row cannot inherit the player's confirm.
				pad->m_buffer_cleared = true;
			}
		}
		observe(r);
	}

	error_code observed(u32 port, vm::ptr<CellPadData> data, get_data_function get_data)
	{
#ifndef PBD_DIAGNOSTIC_BUILD
		return get_data(port, data, nullptr);
#else
		auto& trace_writer = pbd::input_trace_writer::get();
		if (!trace_writer.enabled())
		{
			return get_data(port, data, nullptr);
		}

		pbd::input_observation observation;
		observation.port = port;
		observation.data_address = data.addr();
		if (const auto ppu = get_current_cpu_thread<ppu_thread>())
		{
			observation.has_ppu = true;
			observation.ppu_id = ppu->id;
			observation.ppu_pc = ppu->cia;
			observation.ppu_lr = ppu->lr;
		}
		if (const auto rsx = rsx::get_current_renderer())
		{
			observation.has_vblank = true;
			observation.vblank = rsx->display_ctrl().get_vblank_count();
			// int_flip_index is non-atomic RSX-owned state; do not race it here.
		}
		const error_code result = get_data(port, data, &observation);
		trace_writer.append(observation, result);
		return result;
#endif
	}
} // namespace pbd::pad_read
