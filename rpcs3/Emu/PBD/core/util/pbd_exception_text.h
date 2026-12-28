#pragma once

namespace pbd
{
	// The message of the exception being handled, for a catch (...) block that logs the failure and carries on. Call it
	// only inside a handler: the text belongs to the exception object, which lives until that handler ends.
	const char* current_exception_text() noexcept;
} // namespace pbd
