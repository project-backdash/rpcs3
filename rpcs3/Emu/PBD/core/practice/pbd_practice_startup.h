#pragma once

#include "Emu/PBD/core/practice/pbd_practice_frame_model.h"

namespace pbd::practice::frames
{
	// A jump can carry its cursor into an attack or finish a separate windup before the attack restarts. Keep the
	// input's origin across those parts; an attack window abandoned before its first active frame is not a first hit.
	class startup_sequence
	{
		std::optional<std::int64_t> origin, active;
		std::optional<std::uint32_t> first;
		std::optional<std::uint32_t> grab;
		bool windup = false;
		bool abandoned = false;

	public:
		void reset()
		{
			*this = {};
		}
		std::optional<std::uint32_t> connected() const
		{
			return grab;
		}
		bool skipped() const
		{
			return abandoned;
		}

		std::optional<std::uint32_t> commit(tick now, std::uint32_t cursor, bool attack, bool prelude,
			bool continues, std::optional<std::uint32_t> first_active, std::optional<std::uint32_t> last_active);
	};
} // namespace pbd::practice::frames
