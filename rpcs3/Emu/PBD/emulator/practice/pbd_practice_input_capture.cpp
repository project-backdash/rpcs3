#include "stdafx.h"
#include "Emu/PBD/emulator/practice/pbd_practice_steps.h"
#include "Emu/PBD/emulator/practice/pbd_practice_native.h"
#include "Emu/PBD/core/util/pbd_env.h"

namespace pbd::session_runtime
{
	bool practice_input_capture::open(const std::filesystem::path& path) noexcept
	{
		try
		{
			opened = file.open(pbd::env::to_utf8(path), fs::rewrite);
			return opened;
		}
		catch (...)
		{
			return false;
		}
	}

	void practice_input_capture::flush_locked() noexcept
	{
		if (buffer.empty() || !file || stopped)
		{
			buffer.clear();
			return;
		}
		if (file.write(buffer.data(), buffer.size()) != buffer.size())
			stopped = true;
		buffer.clear();
		flushed = std::chrono::steady_clock::now();
	}

	void practice_input_capture::append(std::string_view text) noexcept
	{
		try
		{
			std::lock_guard lock(mutex);
			if (stopped || !file)
				return;
			buffer += text;
			if (buffer.size() >= (16u << 10) || std::chrono::steady_clock::now() - flushed >= std::chrono::seconds(1))
				flush_locked();
		}
		catch (...)
		{
			stopped = true;
		}
	}

	void practice_input_capture::flush() noexcept
	{
		try
		{
			std::lock_guard lock(mutex);
			flush_locked();
		}
		catch (const std::system_error&)
		{
			// Only the lock can throw; the rows stay buffered for the next flush.
		}
	}
} // namespace pbd::session_runtime

// Each port's consumed word when it changes, only for frames that ran.
void pbd::session_runtime::practice_capture::capture_inputs()
{
	auto& capture = inputs;
	if (!capture.active())
		return;
	for (u32 port = 0; port < 2; ++port)
	{
		const u16 word = completed.words[port];
		if (capture.last[port] == word)
			continue;
		capture.last[port] = word;
		capture.write_row([&]
			{
				return pbd::practice::movement::input_row(input_frame, completed.index, port + 1, word,
					completed.sides[port], port ? pbd::practice::movement::screen_side::right : pbd::practice::movement::screen_side::left);
			});
	}
	// A held direction can leave the last burst buffered indefinitely because it produces no further rows.
	// Persist it once per second of advancing gameplay, including when a bounded capture later closes the process.
	if (input_frame % 60 == 0)
		capture.flush();
}

// A Restart or a return to the remembered moment starts a new stretch of the capture; the next frame writes both
// ports' words again so each stretch reads on its own.
void pbd::session_runtime::practice_capture::capture_mark(const char* kind, u32 index)
{
	pbd::practice::native::frame_reset();
	auto& capture = inputs;
	if (!capture.active())
		return;
	capture.last = {};
	movement.moves_logged = {};
	capture.write_row([&]
		{
			return pbd::json::object_writer{}
				.string("type", kind)
				.integer("frame", input_frame)
				.integer("boundary", index)
				.line();
		});
}
