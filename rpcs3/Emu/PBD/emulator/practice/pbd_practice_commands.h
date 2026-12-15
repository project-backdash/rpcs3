#pragma once

#include "Emu/PBD/emulator/practice/pbd_practice_native.h"
#include "Emu/PBD/core/practice/pbd_practice_stage.h"

namespace pbd::practice::commands
{
	enum class stock_operation : u8
	{
		sound,
		select_stage,
		request_load
	};
	struct bindings
	{
		bool (*matches)(u32 address, u32 bytes, const char* expected);
		bool (*invoke)(ppu_thread& ppu, stock_operation operation, u32 value);
	};
	pbd::practice::native::result execute(ppu_thread& ppu, const pbd::practice::native::request& command,
		const pbd::practice::native::owner_view& owner, stage::load_watch& watch, bindings calls);
	stage::progress observe_load(stage::load_watch& watch, u32 boundary) noexcept;
} // namespace pbd::practice::commands
