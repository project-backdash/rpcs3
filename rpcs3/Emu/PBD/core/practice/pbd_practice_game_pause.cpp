#include "Emu/PBD/core/practice/pbd_practice_game_pause.h"

#include "Emu/PBD/core/input/pbd_pad_bits.h"

namespace pbd::practice::controls
{
	namespace
	{
		// The game takes an injected START only as a fresh press in pausable phases; retry after pause_retry_frames with
		// neutral frames between presses.
		constexpr std::uint32_t pause_retry_frames = 4;

		// An unowned pause is answered as a START press would be once it has held for takeover_frames boundaries in a row, so one
		// misread cannot open the menu over a running game.
		constexpr std::uint32_t takeover_frames = 2;
	} // namespace

	bool pause_press_lost(bool injected, std::uint32_t injected_at, std::uint32_t boundary, bool readable, bool paused) noexcept
	{
		if (!injected || injected_at == ~0u || !readable || paused)
			return false;
		return boundary < injected_at || boundary - injected_at >= pause_retry_frames;
	}

	bool frame_ran(bool before_valid, std::uint32_t before, bool now_valid, std::uint32_t now) noexcept
	{
		return before_valid && now_valid && now != before;
	}

	bool native_paused(bool flag_paused, bool ran) noexcept
	{
		return flag_paused && !ran;
	}

	void resume_watch::sent(std::uint32_t boundary) noexcept
	{
		sent_at = boundary;
		++presses;
	}

	void resume_watch::clear() noexcept
	{
		sent_at = ~0u;
		presses = 0;
	}

	resume_watch::outcome resume_watch::update(std::uint32_t boundary, bool readable, bool paused, bool wanted) noexcept
	{
		if (!in_flight())
			return outcome::none;
		if (readable && !paused)
		{
			clear();
			return outcome::confirmed;
		}
		if (boundary >= sent_at && boundary - sent_at < resume_retry_frames)
			return outcome::waiting;
		const bool again = wanted && readable && boundary >= sent_at && presses < resume_presses;
		const std::uint32_t made = presses;
		clear();
		if (!again)
			return outcome::given_up;
		presses = made;
		return outcome::resend;
	}

	bool pause_unowned(const pause_scene& s) noexcept
	{
		return s.fight && s.paused && s.game_menu && !s.menu && !s.requested && !s.resuming;
	}

	bool claims_paint(const pause_scene& s, bool menu_shown) noexcept
	{
		return menu_shown || s.requested || s.resuming || (s.fight && (s.flag || s.paused));
	}

	bool claims_input(const pause_scene& s) noexcept
	{
		return s.menu || s.requested || s.resuming || (s.fight && s.paused);
	}

	bool pause_takeover::update(bool unowned) noexcept
	{
		held = unowned ? held + 1 : 0;
		if (held < takeover_frames)
			return false;
		held = 0;
		return true;
	}

	std::uint32_t fight_word(std::uint32_t word, bool fight) noexcept
	{
		return fight ? word & ~std::uint32_t{pad_bits::start} : word;
	}
} // namespace pbd::practice::controls
