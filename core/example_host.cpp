#include "Emu/PBD/core/util/pbd_platform.h"
#include "Emu/PBD/core/session/pbd_fight_tape.h"
#include "Emu/PBD/core/replay/pbd_replay_pacing.h"
#include "Emu/PBD/core/rollback/pbd_owner_timeline.h"
#include "Crypto/utils.h"

// Stand-ins for the functions core calls but does not define. The example has no fight tape, CPU-cycle counter,
// renderer or native platform service.
namespace pbd
{
	bool fight_tape_enabled()
	{
		return false;
	}
	void observe_fight_tape(std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {}
	std::optional<input_script_output> fight_tape_at(std::uint32_t, std::uint64_t)
	{
		return {};
	}
} // namespace pbd
namespace pbd::owner_timeline
{
	u64 thread_cycles()
	{
		return 0;
	}
} // namespace pbd::owner_timeline
namespace pbd::replay_pacing
{
	void notify_vblank() {}
} // namespace pbd::replay_pacing
void mbedtls_zeroize(void* value, size_t size)
{
	// Volatile stores keep the compiler from dropping the erase of a dead key.
	volatile unsigned char* bytes = static_cast<volatile unsigned char*>(value);
	while (size--)
		*bytes++ = 0;
}

namespace pbd::platform
{
	availability query(service) noexcept
	{
		return availability::not_available;
	}
} // namespace pbd::platform
