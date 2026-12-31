#pragma once

#include "Emu/Cell/ErrorCodes.h"
#include "Emu/Memory/vm_ptr.h"
#include "util/types.hpp"

#include <array>

struct CellPadData;
struct Pad;
struct pad_info;
class pad_thread;

namespace pbd
{
	struct input_observation;
}

namespace pbd::pad_read
{
	// One read of a port by the game (cellPadGetData), after RPCS3 has written the device's record. Under the pad lock.
	struct port_read
	{
		pad_thread& handler;
		const pad_info& config;
		u32 port;
		CellPadData& data;
		pbd::input_observation* observation;
	};

	// Direction bits supplied by mapped left-stick axes on a canonical read.
	u16 stick_directions(const Pad& pad);

	// The record a pad with this setting reports for these buttons; the sticks are RX, RY, LX, LY.
	void fill_canonical(CellPadData& out, u32 setting, u16 digital1, u16 digital2,
		const std::array<u8, 4>& sticks = {128, 128, 128, 128});

	// Remove only the indicated buttons from a live controller report, including their pressure and stick values.
	void mask_buttons(CellPadData& out, u16 mask);

	// Replace even an unchanged offline pad report, and request the device's state on the next read.
	void hold_offline_pad(CellPadData& out, u32 setting, bool& resend);

	// When the game last read this port, for the input-age measurement.
	void note_read(u32 port);

	// What PBD changes in the record the game gets: the canonical record of a peer session, a scripted or live first-run
	// input, and neutral words while a replay viewer, Practice or the in-game menu holds the controller.
	void after_read(const port_read& r);

	// cellPadGetData through get_data, with the input diagnostics observing each read when they are on.
	using get_data_function = error_code (*)(u32 port, vm::ptr<CellPadData> data, pbd::input_observation* observation);
	error_code observed(u32 port, vm::ptr<CellPadData> data, get_data_function get_data);
} // namespace pbd::pad_read
