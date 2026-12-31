#pragma once

namespace pbd
{
	// Keep a failed optional operation inside its owner. Only wrap work whose loss the caller can report or absorb.
	template <typename Work>
	bool try_optional(Work&& work) noexcept
	{
		try
		{
			work();
			return true;
		}
		catch (...)
		{
			return false;
		}
	}

	// The message of the exception being handled, for a catch (...) block that logs the failure and carries on. Call it
	// only inside a handler: the text belongs to the exception object, which lives until that handler ends.
	const char* current_exception_text() noexcept;
} // namespace pbd
