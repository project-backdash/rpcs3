#include "Emu/PBD/core/util/pbd_exception_text.h"

#include <exception>

namespace pbd
{
	const char* current_exception_text() noexcept
	{
		try
		{
			throw;
		}
		catch (const std::exception& error)
		{
			return error.what();
		}
		catch (...)
		{
			return "an exception of unknown type";
		}
	}
} // namespace pbd
