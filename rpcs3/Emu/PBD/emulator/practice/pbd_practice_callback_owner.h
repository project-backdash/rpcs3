#pragma once

#include <memory>

namespace pbd::practice
{
	// The main PPU can call back between boundaries. Borrow the last binding on this thread
	// for one event. Ending a session must leave no state behind for the next session.
	template <typename State>
	class callback_owner
	{
		std::shared_ptr<State> state = std::make_shared<State>();
		inline static thread_local std::weak_ptr<State> observing;

	public:
		callback_owner() = default;
		callback_owner(const callback_owner&) = delete;
		callback_owner& operator=(const callback_owner&) = delete;
		State& get() noexcept
		{
			return *state;
		}
		const State& get() const noexcept
		{
			return *state;
		}
		void bind_callbacks() const noexcept
		{
			observing = state;
		}
		static std::shared_ptr<State> receiver() noexcept
		{
			return observing.lock();
		}
	};
} // namespace pbd::practice
