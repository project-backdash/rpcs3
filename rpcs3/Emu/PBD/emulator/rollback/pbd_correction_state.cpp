#include "Emu/PBD/emulator/rollback/pbd_correction_state.h"

#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"

namespace pbd::session_runtime
{
	bool correction_state::open_journal(const std::filesystem::path& directory)
	try
	{
		const auto path = pbd::env::to_utf8(directory / "tick-correction.jsonl");
		if (!file.open(path))
			return false;
		row_text.reserve(16 * 1024);
		return file.start(pbd::diagnostics::cancel_write);
	}
	catch (...)
	{
		file.close();
		return false;
	}

	void correction_state::finish_journal() noexcept
	{
		if (file && !file.finish() && !summary_warned.test_and_set())
			pbd_session_log.warning("Correction journal summary incomplete.");
	}
} // namespace pbd::session_runtime
