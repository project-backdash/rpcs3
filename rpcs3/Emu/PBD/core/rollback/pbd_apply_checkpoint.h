#pragma once

namespace pbd::checkpoint
{
	struct options
	{
		bool readback;        // read the restored memory again and note what differs
		bool strict_readback; // and let a difference fail the restore
		bool count_present_restore;
	};

	struct result
	{
		bool started = false; // A failed write may already have changed guest memory.
		bool undo_ok = false, write_ok = false, voice_refused = false, voice_history_refused = false;
		bool restore_counted = false;
	};

	// The host owns the checkpoint, the journal walk and the page loops. Only the writes run inside
	// rewind (which must call its argument synchronously, once). Sound stays locked through the owner write.
	template <typename Host>
	bool apply(Host& host, options policy, result& out)
	{
		out = {};
		if (!host.lock_sound())
		{
			out.voice_refused = true;
			return false;
		}
		struct release
		{
			Host& target;
			~release()
			{
				target.unlock_sound();
			}
		} lease{host};
		if (!host.sound_history_ok())
		{
			out.voice_history_refused = true;
			return false;
		}

		host.rewind([&]
			{
				out.restore_counted = policy.count_present_restore && host.count_picture();
				out.started = true;
				out.undo_ok = host.undo();
				out.write_ok = out.undo_ok && host.write_pages();
			});
		if (!out.write_ok)
		{
			if (out.restore_counted)
				host.cancel_picture();
			return false;
		}

		// Even a strict mismatch leaves the owner at the restored boundary. Only a failed write
		// cancels the picture count. Ordinary corrections record readback failures and keep playing.
		const bool matches = !policy.readback || host.read_pages();
		host.write_owner();
		return !policy.strict_readback || matches;
	}
} // namespace pbd::checkpoint
