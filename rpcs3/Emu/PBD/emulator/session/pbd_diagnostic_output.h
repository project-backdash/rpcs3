#pragma once

#include "Emu/PBD/core/session/pbd_diagnostic_file.h"
#include "Utilities/File.h"

namespace pbd
{
	// Only disposable outputs use this adapter. Essential records retain their explicit publication result.
	class diagnostic_output : public diagnostics::file
	{
	public:
		diagnostic_output() = default;
		diagnostic_output(const std::string& path, bs_t<fs::open_mode> mode)
		{
			open(path, mode);
		}
		bool open(const std::string& path, bs_t<fs::open_mode> mode = fs::write_new)
		{
			return diagnostics::file::open(path, !!(mode & fs::trunc));
		}
	};
} // namespace pbd
