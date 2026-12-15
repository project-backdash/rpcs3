#pragma once
#include "Emu/PBD/core/util/pbd_platform.h"

#include <memory>
#include <cstdint>
#include "Emu/PBD/core/display/pbd_display_rate.h"

class QWindow;
class QEvent;

namespace pbd::game_host
{
	class window
	{
		struct state;
		std::unique_ptr<state> m_state;

	public:
		explicit window(QWindow& game);
		~window();
		static platform::availability availability() noexcept
		{
			return platform::query(platform::service::game_host);
		}
		bool managed() const;
		bool configured() const;
		bool attached() const;
		bool focused() const;
		bool fullscreen() const;
		std::uintptr_t native_handle() const;
		int width_px() const;
		int height_px() const;
		display_rate::sample refresh_rate() const;
		bool visible() const;
		void show_loading();
		void first_frame();
		void toggle_fullscreen();
		bool event(QEvent* event);
		void shutdown();
	};
} // namespace pbd::game_host
