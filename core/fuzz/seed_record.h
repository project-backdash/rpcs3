#pragma once

#include "Emu/PBD/core/util/pbd_fnv1a.h"

#include <cstdint>
#include <string>

namespace pbd::fuzz
{
	// The fixed corpus is generated locally. Detect missing seeds, short reads and changed bytes.
	inline std::string seed_record(const std::string& name, const std::string& bytes)
	{
		fnv1a64 digest;
		digest.add_bytes({reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()});
		return name + " " + std::to_string(bytes.size()) + " " + std::to_string(digest.value());
	}
} // namespace pbd::fuzz
