#pragma once

#include "Emu/PBD/core/customs/pbd_custom_wire.h"
#include "Emu/PBD/emulator/customs/pbd_custom_photo.h"

#include "Emu/PBD/core/game/pbd_supported_game.h"

#include <optional>
#include <utility>
#include <vector>

class ppu_thread;

namespace pbd::custom_photo
{
	// The saved looks that still have no picture, and those the capture under way is for. A look leaves only once its
	// picture is handed over, so a capture that ends without one is tried again for as long as the opening lasts
	// (entry_pose), and at the next opening after that.
	class picture_queue
	{
		std::vector<custom_wire::drawn> m_waiting, m_capturing;
		u64 m_ticket = 0, m_after_flip = 0;

	public:
		void load(std::vector<custom_wire::drawn> looks)
		{
			m_waiting = std::move(looks);
		}
		template <typename Verify>
		bool ready(u32 mode, bool neutral, Verify verify) const
		{
			return mode == supported_game::practice_mode && neutral && (!m_waiting.empty() || !m_capturing.empty()) && verify();
		}
		const std::vector<custom_wire::drawn>& waiting() const noexcept
		{
			return m_waiting;
		}
		const std::vector<custom_wire::drawn>& capturing() const noexcept
		{
			return m_capturing;
		}

		// Takes the worn look's entries for a capture after the given flip and drops those that have a picture already.
		// False when none is left to capture.
		template <class Pictured>
		bool begin(const custom_wire::bytes& worn, u64 after_flip, Pictured pictured)
		{
			std::erase_if(m_waiting, [&](const custom_wire::drawn& look)
				{
					if (look.value != worn)
						return false;
					if (!pictured(look))
						m_capturing.push_back(look);
					return true;
				});
			m_after_flip = after_flip;
			return !m_capturing.empty();
		}

		// The picture once it has come. A request the channel refuses is made again at the next call.
		std::optional<frame> poll(channel& pictures, u64 generation)
		{
			if (!m_ticket)
			{
				if (pictures.latest_flip() >= m_after_flip)
					m_ticket = pictures.request(generation, pictures.latest_flip() + 2);
				return {};
			}
			auto picture = pictures.take(m_ticket);
			if (picture)
				m_ticket = 0;
			return picture;
		}
		void finish() noexcept
		{
			m_capturing.clear();
		}
		void give_back(channel& pictures)
		{
			pictures.cancel(m_ticket);
			m_ticket = 0;
			m_waiting.insert(m_waiting.end(), m_capturing.begin(), m_capturing.end());
			m_capturing.clear();
		}
	};

	// Runs at every costume boundary; takes a picture the first time a saved look is worn in Practice.
	void capture_worn_look(ppu_thread& ppu, u64 generation);
} // namespace pbd::custom_photo
