#include "Emu/PBD/emulator/rollback/pbd_correction_state.h"

#include "Emu/PBD/core/util/pbd_env.h"

namespace pbd::session_runtime
{
	bool correction_state::open_journal(const std::filesystem::path& directory)
	{
		const auto path = pbd::env::to_utf8(directory / "tick-correction.jsonl");
		if (!file.open(path))
			return false;
		row_text.reserve(16 * 1024);
		file.start(pbd::diagnostics::cancel_write);
		return true;
	}
} // namespace pbd::session_runtime
