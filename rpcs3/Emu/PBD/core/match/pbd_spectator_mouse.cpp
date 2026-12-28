#include "Emu/PBD/core/match/pbd_spectator_mouse.h"

#include <cmath>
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
		if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(width) || !std::isfinite(height) || !std::isfinite(left) ||
			!std::isfinite(top) || width <= 0 || height <= 0)
			return false;
		const float px = (x - left) * 1280.f / width, py = (y - top) * 720.f / height;
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		for (std::uint32_t i = 0; i < shared.current.count; ++i)
		{
			const auto& control = shared.current.targets[i];
			if (!control.contains(px, py))
				continue;
			if (press && !(focusing && control.what == kind::view) && shared.pending.size() < 8)
				shared.pending.push_back({control.what, control.value});
			return true;
		}
		if (press && !focusing && shared.current.picture && px >= 0.f && py >= 0.f && px < 1280.f && py < 720.f && shared.pending.size() < 8)
			shared.pending.push_back({kind::picture, 0});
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
