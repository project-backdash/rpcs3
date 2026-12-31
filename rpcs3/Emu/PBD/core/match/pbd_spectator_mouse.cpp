#include "Emu/PBD/core/match/pbd_spectator_mouse.h"

#include "Emu/PBD/core/display/pbd_overlay_fit.h"

#include <deque>
#include <mutex>

namespace pbd::spectator::mouse
{
	namespace
	{
		struct shared_state
		{
			std::mutex mutex;
			layout current;
			std::deque<click> pending;
		};

		shared_state& state()
		{
			static shared_state value;
			return value;
		}
	} // namespace

	void layout::add(const target& next) noexcept
	{
		if (count < targets.size())
			targets[count++] = next;
	}

	void publish(const layout& next)
	{
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		if (!next.count && !next.picture)
			shared.pending.clear();
		shared.current = next;
	}

	bool active()
	{
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		return shared.current.count != 0 || shared.current.picture;
	}

	bool pointer(float x, float y, float width, float height, bool press, float left, float top, bool focusing)
	{
		const overlay_canvas::picture_area picture{left, top, width, height};
		const auto at = overlay_canvas::under_pointer(display_shape::requested(), picture, x, y);
		if (!at)
			return false;
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		for (std::uint32_t i = 0; i < shared.current.count; ++i)
		{
			const auto& control = shared.current.targets[i];
			if (!control.contains(at->x, at->y))
				continue;
			if (press && !(focusing && control.what == kind::view) && shared.pending.size() < 8)
				shared.pending.push_back({control.what, control.value, shared.current.chat});
			return true;
		}
		if (press && !focusing && shared.current.picture && overlay_canvas::in_picture(picture, x, y) && shared.pending.size() < 8)
			shared.pending.push_back({kind::picture, 0, shared.current.chat});
		return false;
	}

	std::optional<click> take()
	{
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		if (shared.pending.empty())
			return std::nullopt;
		const click next = shared.pending.front();
		shared.pending.pop_front();
		return next;
	}
} // namespace pbd::spectator::mouse
