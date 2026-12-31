#pragma once

#include "Utilities/File.h"

#include <cstdint>
#include <span>

namespace pbd::screenshot
{
	// Only exclusive creation claims a name when two captures have the same time and title.
	inline fs::file open_png(std::string& path)
	{
		fs::file output(path, fs::write_new);
		if (!output && fs::g_tls_error == fs::error::exist)
		{
			const auto stem = path.substr(0, path.size() - 4);
			for (unsigned n = 2; !output && fs::g_tls_error == fs::error::exist && n < 100; ++n)
			{
				path = stem + "_" + std::to_string(n) + ".png";
				output.open(path, fs::write_new);
			}
		}
		return output;
	}

	// Both screenshot copies are optional. A partial PNG must not trigger the saved notification.
	bool write(auto& file, std::span<const std::uint8_t> png)
	{
		return !png.empty() && file.write_checked(png.data(), png.size()) == png.size() && file.close_checked();
	}
} // namespace pbd::screenshot
