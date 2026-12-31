#pragma once

#include "Emu/PBD/core/util/pbd_host.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"

namespace pbd::host
{
	// Recognition is independent of the optional strings in a diagnostic report.
	template <class Describe>
	facts detect_host(signs found, Describe describe) noexcept
	{
		const auto [host, seen] = classify(found);
		facts out;
		out.host = host;
		out.seen = seen;
		if (found.wine_export)
			try_optional([&] { describe(out); });
		return out;
	}
}
