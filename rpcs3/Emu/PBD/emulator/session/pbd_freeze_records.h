#pragma once

#include <string>

// What a freeze record reads of the stopped game, as text rows: where every PPU thread waits, the scene, and the geometry
// lists. A lock that is busy or memory that cannot be read is named in its row and never waited for.
namespace pbd::freeze_probe
{
	std::string thread_records();
	std::string scene_records();
	std::string geometry_probe();
} // namespace pbd::freeze_probe
