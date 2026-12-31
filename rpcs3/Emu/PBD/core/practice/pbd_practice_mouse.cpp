#include "Emu/PBD/core/practice/pbd_practice_mouse.h"

#include "Emu/PBD/core/display/pbd_overlay_fit.h"

#include <cstddef>

namespace pbd::practice::mouse
{
	namespace
	{
		void enqueue(shared_state& shared, const command& next)
		{
			const bool hover = next.kind == action::hover_row || next.kind == action::hover_option;
			if (hover && !shared.pending.empty() && shared.pending.back().kind == next.kind && shared.pending.back().owner == next.owner)
				shared.pending.back() = next;
			else if (shared.pending.size() < 32)
				shared.pending.push_back(next);
		}

		// The first of `count` areas under a point, or nothing.
		template <std::size_t Capacity>
		const rectangle* under(const std::array<rectangle, Capacity>& areas, std::uint32_t count, float x, float y) noexcept
		{
			for (std::uint32_t i = 0; i < count && i < Capacity; ++i)
				if (areas[i].contains(x, y))
					return &areas[i];
			return nullptr;
		}
	} // namespace

	shared_state& state()
	{
		static shared_state value;
		return value;
	}

	std::atomic<bool>& captured_buttons() noexcept
	{
		return state().captured_buttons;
	}

	void publish(const layout& next)
	{
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		if (!next.active || !next.owner.same_page(shared.current.owner))
		{
			shared.pending.clear();
			shared.hovered_page = -1;
			shared.hovered_prompt = -1;
		}
		shared.current = next;
	}

	bool pointer(float x, float y, float width, float height, bool click, float left, float top)
	{
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		shared.hovered_page = -1;
		shared.hovered_prompt = -1;
		const overlay_canvas::picture_area picture{left, top, width, height};
		const auto at = overlay_canvas::under_pointer(display_shape::requested(), picture, x, y);
		if (!at || !overlay_canvas::in_picture(picture, x, y))
			return false;
		const auto& view = shared.current;
		if (!view.active || !view.owner.generation)
			return false;
		const float px = at->x, py = at->y;
		// The control bar sits below every panel and dropdown, so it is checked first and answers in every state.
		for (std::uint32_t i = 0; i < view.prompt_count && i < view.prompts.size(); ++i)
		{
			if (!view.prompts[i].area.contains(px, py))
				continue;
			shared.hovered_prompt = static_cast<int>(view.prompts[i].group);
			if (click)
				enqueue(shared, {view.owner, action::prompt, view.prompts[i].area.value});
			return true;
		}
		if (view.modal)
		{
			if (const auto* option = under(view.options, view.option_count, px, py))
			{
				enqueue(shared, {view.owner, click ? action::choose_option : action::hover_option, option->value});
				return true;
			}
			if (click)
				enqueue(shared, {view.owner, action::dismiss, 0});
			return click;
		}
		if (const auto* stepper = under(view.steppers, view.stepper_count, px, py))
		{
			if (click)
				enqueue(shared, {view.owner, action::frequency, stepper->value});
			return true;
		}
		if (const auto* page = under(view.pages, view.page_count, px, py))
		{
			shared.hovered_page = static_cast<int>(page->value);
			if (click)
				enqueue(shared, {view.owner, action::choose_page, page->value});
			return true;
		}
		if (const auto* row = under(view.rows, view.row_count, px, py))
		{
			enqueue(shared, {view.owner, click ? action::choose_row : action::hover_row, row->value});
			return true;
		}
		return false;
	}

	void wheel(bool previous)
	{
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		if (shared.current.active && shared.current.owner.generation)
			enqueue(shared, {shared.current.owner, action::scroll, previous ? 0u : 1u});
	}

	void back()
	{
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		if (shared.current.active && shared.current.owner.generation)
			enqueue(shared, {shared.current.owner, action::back, 0});
	}

	int hovered_page(scope owner)
	{
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		return shared.current.owner == owner && shared.current.active ? shared.hovered_page : -1;
	}

	int hovered_prompt(scope owner)
	{
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		return shared.current.owner == owner && shared.current.active ? shared.hovered_prompt : -1;
	}

	std::optional<command> take(scope owner)
	{
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		while (!shared.pending.empty())
		{
			const auto next = shared.pending.front();
			shared.pending.pop_front();
			const bool focused = next.kind == action::frequency || next.kind == action::prompt;
			if (owner.generation && (focused ? next.owner == owner : next.owner.same_page(owner)))
				return next;
		}
		return {};
	}
} // namespace pbd::practice::mouse
