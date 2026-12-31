#include "stdafx.h"
#include "Emu/PBD/emulator/session/pbd_session_wait_modal.h"
#include "Emu/PBD/core/display/pbd_settings_signals.h"
#include "Emu/PBD/emulator/input/pbd_pad_words.h"
#include "Emu/RSX/Utils/rsx_utils.h"

extern bool is_input_allowed();

void pbd::session_runtime::session_wait_modal::open_leave_after(std::chrono::seconds after) noexcept
{
	leave_after = after;
	if (session_clock::now() - from >= after)
		return;
	leave_read = {};
	if (shown)
		pbd::session_wait::leave_held_ms().store(0, std::memory_order_release);
}

bool pbd::session_runtime::session_wait_modal::poll(bool visible)
{
	const auto now = session_clock::now();
	const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(now - from);
	const bool sample = kind != pbd::session_wait::leave_kind::none && waited >= leave_after && now >= next_read;
	if (sample)
	{
		// The menu holds the controller, or another window has the focus without background input: nothing is read, and
		// nothing counts as a release.
		const bool withheld = pbd::settings_menu::claimed() || !is_input_allowed();
		// While the picture is still playing, a busy controller is read on the next pass instead of being waited for.
		const auto pad = withheld ? std::optional<u16>{0} : visible ? std::optional{pbd_local_pad_word()} :
		                                                              pbd_local_pad_word_try();
		if (pad)
		{
			next_read = now + std::chrono::milliseconds(5);
			leave_read = withheld ? pbd::session_wait::leave_read{} : pbd::session_wait::read_leave(waited, kind, static_cast<u16>(*pad & ~pbd::settings_menu::legacy_pad_mask()), leave_read, leave_after);
		}
		else
		{
			// Circle can have gone up and down again unseen: a hold counts only from where it is seen again.
			leave_read.held_from.reset();
			leave_read.held_ms = 0;
			leave_read.chosen = false;
		}
	}
	if (!visible)
		return false;
	pbd::session_wait::opens_after().store(static_cast<u32>(leave_after.count()), std::memory_order_release);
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
	if (sample)
		pbd::session_wait::leave_held_ms().store(leave_read.held_ms, std::memory_order_release);
	if (now >= next_flip)
	{
		next_flip = now + std::chrono::milliseconds(33);
		rsx::set_native_ui_flip();
	}
	return sample && leave_read.chosen;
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
