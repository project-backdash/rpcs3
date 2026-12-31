#include "stdafx.h"
#include "pbd_practice_paint.h"
#include "Emu/PBD/emulator/game/pbd_indicator_memory.h"
#include "Emu/PBD/core/practice/pbd_practice_presentation.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/emulator/practice/pbd_practice_native.h"
#include "Emu/PBD/emulator/game/pbd_guest_code.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/System.h"
#include "Emu/Memory/vm.h"

#include <atomic>
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/emulator/game/pbd_supported_executable.h"

namespace pbd::practice::paint
{
	namespace
	{
		std::atomic<u64> paint_generation{0};
		struct paint_scope
		{
			u64 generation = 0, sp = 0, lr = 0;
			u32 object = 0;
		};
		// What the paint callbacks keep on their PPU thread: the pause frame being painted, and the game's pause object
		// with the emulation it was seen in.
		struct paint_thread_state
		{
			paint_scope frame;
			u64 pause_object_generation = 0;
			u32 pause_object = 0;
		};
		thread_local paint_thread_state paint;
		// The pause menu code the paint callbacks depend on, by digest (pbd::code_digest).
		constexpr code_digest::site<4> menu_resource_code{
			{menu_resource_draw, 0x10824c, 0x1082c4, 0x1082c8}, code_digest::parse("e2c01bafd72c23431c846d692f52fc3159b6ed79f898351181bb30abdfb23aae")};
		constexpr code_digest::site<4> pause_entry_code{
			{pause_draw, 0x1eed18, 0x1eed1c, 0x1eed20}, code_digest::parse("9d00091460376438ade959dc623efb291b08d87acdf56f0edb06f5034106f035")};
		constexpr code_digest::site<5> pause_frame_code{{pause_draw, 0x1eed18, 0x1eed58, 0x1eede4, pause_draw_exit},
			code_digest::parse("50177260b53fccfa93957ca73cbef6208a614f18d0cfbca95c394d99b8138156")};
		constexpr code_digest::site<4> menu_text_code{
			{menu_text_draw, 0x139d48, 0x139d98, 0x139d9c}, code_digest::parse("5a6181ae58b0837925342841060ba2971e09864f5811c2be59ec465edd143395")};
		using pbd::guest_memory::word;
	} // namespace

	void claim_paint(bool owned, u64 generation) noexcept
	{
		paint_generation.store(owned ? generation : 0, std::memory_order_release);
	}
	namespace
	{
		bool suppress_menu_resource(ppu_thread& ppu, u64 generation) noexcept
		{
			if (!paint.pause_object || paint.pause_object_generation != generation || word(paint.pause_object) != game_address::pause_object_class ||
				word(paint.pause_object + 0x5c) != 6 || word(game_address::pause_menu_state) != 0 ||
				!pbd::practice::native::inspect(true).pause_acknowledged)
				return false;
			const u32 resource = static_cast<u32>(ppu.gpr[3]);
			// The menu's resource handle identifies the persistent banner and row artwork, which has its own draw callback.
			// Its update and allocation callbacks must still run while the final resource draw belongs to the PBD pause.
			return resource && word(paint.pause_object + 0x54) == resource && word(resource) == game_address::pause_resource_class &&
			       word(resource + 0x0c) == word(paint.pause_object + 0x58) && word(resource + 0x58) != 0 &&
			       word(game_address::pause_resource_draw) == game_address::pause_resource_draw_descriptor &&
			       word(game_address::pause_resource_draw_descriptor) == menu_resource_draw &&
			       word(game_address::pause_resource_draw_descriptor + 4) == supported_game::toc &&
			       pbd::guest_code::matches(menu_resource_code);
		}
	} // namespace
	bool suppress_paint(ppu_thread& ppu, u32 address) noexcept
	{
		// Only in live Practice, and only at the stock text formatter. Leave the timers, running combo
		// and other Attack Data calls intact. This skippable site already serves the Practice pause menu.
		if (address == menu_text_draw && punish::stock_indicator(ppu.lr) && requested() &&
			punish::replacing.load(std::memory_order_acquire) && punish::font_ready.load(std::memory_order_acquire) &&
			ppu.id == supported_game::main_ppu_id && ppu.gpr[2] == supported_game::toc && supported_executable::running() &&
			indicator_memory::owns_memory(ppu))
		{
			indicator_memory::reader read;
			const u32 mode = read.word(supported_game::game_mode_address), scene = read.word(supported_game::scene_address);
			if (!practice_fight(mode, scene, read.word(game_address::pending_phase)) ||
				read.word(game_address::mode_object_pointer) != replay_memory::left_wins)
				return false;
			return code_digest::matches(menu_text_code, [&](u32 at, u32& value)
				{
					value = read.word(at);
					return read.valid;
				});
		}
		if (address == pause_draw && ppu.id == supported_game::main_ppu_id && supported_executable::running() &&
			word(static_cast<u32>(ppu.gpr[3]) + 0x5c) == 6 && pbd::guest_code::matches(pause_entry_code))
		{
			paint.pause_object = static_cast<u32>(ppu.gpr[3]);
			paint.pause_object_generation = static_cast<u64>(Emu.GetEmulationIdentifier());
		}
		const u64 generation = paint_generation.load(std::memory_order_acquire);
		if (!generation || generation != static_cast<u64>(Emu.GetEmulationIdentifier()) || ppu.id != supported_game::main_ppu_id ||
			!supported_executable::running())
		{
			paint.frame = {};
			return false;
		}
		if (address == menu_resource_draw)
			return suppress_menu_resource(ppu, generation);
		if (address == pause_draw_exit)
		{
			if (paint.frame.generation == generation && ppu.gpr[1] == paint.frame.sp && ppu.lr == paint.frame.lr)
				paint.frame = {};
			return false;
		}
		if (address == pause_draw)
		{
			const u32 object = static_cast<u32>(ppu.gpr[3]);
			const auto owner = pbd::practice::native::inspect(true);
			paint.frame = {};
			if (owner.pause_acknowledged && word(object + 0x5c) == 6 && pbd::guest_code::matches(pause_frame_code))
				paint.frame = {generation, ppu.gpr[1], ppu.lr, object};
			return false;
		}
		// Suppress formatted menu text within the dispatcher. Persistent artwork has a separate resource callback.
		return address == menu_text_draw && paint.frame.generation == generation && ppu.gpr[1] < paint.frame.sp &&
		       word(paint.frame.object + 0x5c) == 6 && pbd::practice::native::inspect(true).pause_acknowledged &&
		       pbd::guest_code::matches(menu_text_code);
	}
	bool screen_returned() noexcept
	{
		return paint.pause_object && paint.pause_object_generation == static_cast<u64>(Emu.GetEmulationIdentifier()) &&
		       word(paint.pause_object + 0x5c) == 6 && word(game_address::pause_menu_state) == 0 && pbd::practice::native::inspect(true).pause_acknowledged;
	}
} // namespace pbd::practice::paint
