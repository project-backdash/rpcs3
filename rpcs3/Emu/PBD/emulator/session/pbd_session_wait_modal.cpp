#include "stdafx.h"
#include "Emu/PBD/emulator/session/pbd_session_wait_modal.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/emulator/input/pbd_pad_words.h"
#include "Emu/RSX/Utils/rsx_utils.h"

bool pbd::session_runtime::session_wait_modal::poll()
{
	const auto now = session_clock::now();
	const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(now - from);
	if (!shown)
	{
		if (waited < pbd::session_wait::show_after)
			return false;
		shown = true;
		published_seconds = static_cast<u32>(waited.count() / 1000);
		pbd::session_wait::seconds().store(published_seconds, std::memory_order_release);
		pbd::session_wait::leave().store(kind, std::memory_order_release);
		pbd::session_wait::leave_held_ms().store(0, std::memory_order_release);
		pbd::session_wait::showing().store(true, std::memory_order_release);
	}
	if (const u32 whole = static_cast<u32>(waited.count() / 1000); whole != published_seconds)
	{
		published_seconds = whole;
		pbd::session_wait::seconds().store(whole, std::memory_order_release);
	}
	bool chosen = false;
	if (kind != pbd::session_wait::leave_kind::none && waited >= pbd::session_wait::leave_after && now >= next_read)
	{
		next_read = now + std::chrono::milliseconds(5);
		if (pbd::settings_menu::claimed())
			leave_read = {};
		else
			leave_read = pbd::session_wait::read_leave(waited, kind, pbd_local_pad_word(), leave_read);
		pbd::session_wait::leave_held_ms().store(leave_read.held_ms, std::memory_order_release);
		chosen = leave_read.chosen;
	}
	if (now >= next_flip)
	{
		next_flip = now + std::chrono::milliseconds(33);
		rsx::set_native_ui_flip();
	}
	return chosen;
}

void pbd::session_runtime::session_wait_modal::end() noexcept
{
	if (shown)
	{
		pbd::session_wait::showing().store(false, std::memory_order_release);
		pbd::session_wait::leave().store(pbd::session_wait::leave_kind::none, std::memory_order_release);
		pbd::session_wait::seconds().store(0, std::memory_order_release);
		pbd::session_wait::leave_held_ms().store(0, std::memory_order_release);
	}
	shown = false;
	leave_read = {};
}
