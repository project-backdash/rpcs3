#pragma once

#include <utility>

namespace pbd::test
{
	// Declare after the worker so unwinding unblocks it before its destructor joins.
	template <typename Release>
	class release_on_exit
	{
		Release release;
		bool pending = true;

	public:
		explicit release_on_exit(Release action) : release(std::move(action)) {}
		release_on_exit(const release_on_exit&) = delete;
		release_on_exit& operator=(const release_on_exit&) = delete;
		void finish()
		{
			if (std::exchange(pending, false))
				release();
		}
		~release_on_exit()
		{
			finish();
		}
	};
} // namespace pbd::test
