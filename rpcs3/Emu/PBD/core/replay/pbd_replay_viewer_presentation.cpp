#include "Emu/PBD/core/replay/pbd_replay_viewer_presentation.h"

namespace pbd::replay_viewer
{
	void command_history::update(std::uint32_t index, word input) noexcept
	{
		if (index == boundary)
			return;
		if (index < boundary && boundary != ~0u)
			rows = {};
		boundary = index;
		if (rows[0].held && rows[0].input == input)
			++rows[0].held;
		else
		{
			for (std::size_t i = rows.size() - 1; i; --i)
				rows[i] = rows[i - 1];
			rows[0] = {input, 1};
		}
	}

	void shared_presentation::store(const snapshot& s) noexcept
	{
		std::lock_guard lock(m_guard);
		m_view = s;
		enabled.store(s.enabled, std::memory_order_relaxed);
		paused.store(s.paused, std::memory_order_relaxed);
	}

	snapshot shared_presentation::load() const noexcept
	{
		std::lock_guard lock(m_guard);
		snapshot s = m_view;
		s.enabled = enabled.load(std::memory_order_relaxed);
		return s;
	}

	pointer_position pointer_coordinates(float x, float y, const pointer_rectangle& viewport) noexcept
	{
		if (viewport.width <= 0 || viewport.height <= 0 || x < static_cast<float>(viewport.x) || y < static_cast<float>(viewport.y) ||
			x >= static_cast<float>(viewport.x + viewport.width) || y >= static_cast<float>(viewport.y + viewport.height))
			return {};
		return {(x - static_cast<float>(viewport.x)) * 1280.f / static_cast<float>(viewport.width),
			(y - static_cast<float>(viewport.y)) * 720.f / static_cast<float>(viewport.height)};
	}

	void pointer_surface::publish(const snapshot& view, const std::array<pointer_rectangle, 12>& areas, std::uint32_t size, bool hidden_controls)
	{
		std::lock_guard lock(guard);
		rectangles = areas;
		count = view.enabled ? std::min<std::uint32_t>(size, 12) : 0;
		picture = view.enabled && hidden_controls;
		identity = (std::uint64_t(view.match) << 32) | (std::uint64_t(view.menu) << 24) | (std::uint64_t(view.takeover) << 16);
	}

	std::uint32_t pointer_surface::hit(float x, float y)
	{
		std::lock_guard lock(guard);
		return find(x, y);
	}

	bool pointer_surface::press(float x, float y, bool focusing)
	{
		std::lock_guard lock(guard);
		auto row = find(x, y);
		if (focusing && row == pointer_view)
			row = pointer_discard;
		else if (row == pointer_none)
			row = picture && !focusing ? pointer_picture : pointer_discard;
		std::uint64_t empty = 0;
		return pending.compare_exchange_strong(empty, identity | (row + 1u), std::memory_order_release, std::memory_order_relaxed);
	}

	bool pointer_surface::back()
	{
		std::lock_guard lock(guard);
		if (!(identity & 0x00ff0000ull) && !(identity & 0xff000000ull))
			return false;
		std::uint64_t empty = 0;
		return pending.compare_exchange_strong(empty, identity | (pointer_back + 1u), std::memory_order_release, std::memory_order_relaxed);
	}

	std::uint32_t pointer_surface::take(page menu, pbd::replay_takeover::phase takeover, std::uint32_t match) noexcept
	{
		const auto packet = pending.exchange(0, std::memory_order_acquire);
		const auto current = (std::uint64_t(match) << 32) | (std::uint64_t(menu) << 24) | (std::uint64_t(takeover) << 16);
		if (!packet)
			return pointer_none;
		return (packet & ~std::uint64_t(0xffff)) == current ? static_cast<std::uint32_t>(packet & 0xffff) - 1u : pointer_discard;
	}

	void pointer_surface::clear()
	{
		pending.store(0, std::memory_order_relaxed);
		std::lock_guard lock(guard);
		count = 0;
		picture = false;
	}

	std::uint32_t pointer_surface::find(float x, float y) const
	{
		for (std::uint32_t i = 0; i < count; ++i)
		{
			const auto& r = rectangles[i];
			if (x >= static_cast<float>(r.x) && y >= static_cast<float>(r.y) &&
				x < static_cast<float>(r.x + r.width) && y < static_cast<float>(r.y + r.height))
				return r.row;
		}
		return pointer_none;
	}

	const char* speed_text(std::uint32_t speed)
	{
		constexpr const char* text[] = {"1/4x", "1/2x", "1x", "2x", "4x"};
		return speed < 5 ? text[speed] : "1x";
	}
} // namespace pbd::replay_viewer
