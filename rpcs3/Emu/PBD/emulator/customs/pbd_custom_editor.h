#pragma once

#include "Emu/PBD/core/customs/pbd_custom_look.h"

#include <atomic>

class ppu_thread;

namespace pbd::custom_editor
{
	using custom_look::u32;
	inline constexpr std::array<u32, 2> profile_draws{0x105bb4, 0x105eec};
	inline constexpr u32 select_rank_update = 0x105b18, select_rank_return = 0x1139b4;
	// The shop's initializer, whose code is checked before the editor enters it.
	inline constexpr u32 editor_initializer = 0x1500c8;
	// The rank's resource lookup must run; its select sprite is hidden through the stock opacity field.
	constexpr bool select_rank_sprite(u32 address, u32 caller) noexcept
	{
		return address == select_rank_update && caller == select_rank_return;
	}
	namespace detail
	{
		inline std::atomic<bool> save_blocked{false};
		inline std::atomic<std::uint64_t> save_generation{0};
	} // namespace detail
	bool blocks_saves(std::uint64_t generation) noexcept;
	// The PS3 user of the launcher's separate Customize boot.
	inline constexpr u32 editor_user = 3;
	// The select record's state byte. From set_up_again the stock select sets the side up again, then runs its shop and loads
	// the preview; done is the stock select's way out of the shop.
	namespace selector_state
	{
		inline constexpr u32 character = 3, set_up_again = 5, shop = 6, done = 7;
	}
	// The shop's own state: its menu, its item list, and the two on the way out of it.
	namespace shop_state
	{
		inline constexpr u32 menu = 2, items = 4;
	} // namespace shop_state
	struct observation
	{
		bool verified = false, offline = false, parent_ready = false;
		u32 user = 0, mode = 0, scene = 0, pending = 0, selector = 0, next_selector = 0, shop = 0;
	};
	enum class action
	{
		wait,
		enter,
		open_items,
		capture,
		refuse,
	};

	// Whether this is the launcher's own offline boot, at the stock select and staying there.
	bool at_select(const observation& value) noexcept;

	class flow
	{
		bool m_entered = false, m_open = false, m_finished = false;
		u32 m_frames = 0;
		std::uint16_t m_held = 0xffff;

	public:
		// Applied after the step, so even a long wait for the parent leaves the original timer for the entry snapshot.
		bool renew_timer() const noexcept
		{
			return m_entered && !m_finished;
		}
		action step(const observation& value, std::uint16_t pad = 0, bool settings_owns = false) noexcept;
	};

	// Everything costumes do at the game's boundary: Practice's pick, the picture of a worn look and the launcher's editor.
	// The caller stops the game when this returns false.
	bool boundary(ppu_thread& ppu, u32 address) noexcept;
	bool suppress_profile_paint(ppu_thread& ppu, u32 address) noexcept;
} // namespace pbd::custom_editor
