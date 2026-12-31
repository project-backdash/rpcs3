#pragma once

#include <atomic>
#include <filesystem>

// The launcher's STOP for a command-line run. Exactly one reader answers it at a time and the flag file stays until the
// run ends, so nothing is missed at a hand-over.
namespace pbd::stop_request
{
	// STOP also belongs to boot: no guest boundary or render window needs to exist to read the launcher's request.
	bool requested();
	std::atomic<void (*)()>& watch_starter() noexcept;

	// A boot from a stopped emulator while PBD_STOP_FILE is set, for as long as it is on the main thread's stack. A stopped
	// emulator has no session left, so the boot watch answers STOP again until this boot's session takes it.
	class boot_scope
	{
	public:
		explicit boot_scope(bool fresh);
		~boot_scope();
		boot_scope(const boot_scope&) = delete;
		boot_scope& operator=(const boot_scope&) = delete;

	private:
		bool m_active;
	};

	// Where a session's reader starts. True when it answers STOP from here on. False only when the boot watch already took STOP
	// and is ending the run: the session must not read STOP then, and meets that teardown as it meets any emulation stop.
	bool hand_over() noexcept;

	// The STOP file a session's reader polls, taken over from the boot watch; empty when there is none for it to read.
	std::filesystem::path session_path();

	// The STOP file as a session's readers see it. The watch asks the disk, which may be slow to answer; the game's
	// main thread reads only the flag.
	class session_file
	{
	public:
		// Once, by the thread that takes STOP over. The watch may run already, so the path is complete before it looks.
		void name(std::filesystem::path path);
		bool named() const noexcept
		{
			return m_named.load(std::memory_order_acquire);
		}
		// Asks the disk until the file is there.
		void look() noexcept;
		bool written() const noexcept
		{
			return m_written.load(std::memory_order_acquire);
		}

	private:
		std::filesystem::path m_path;
		std::atomic<bool> m_named{false}, m_written{false};
	};

	// While the session watch is unavailable the shell timer can still update the session's flag.
	// The session alone acts on it. Destroy this registration before releasing the file.
	class session_poll
	{
	public:
		explicit session_poll(session_file& file);
		~session_poll();
		session_poll(const session_poll&) = delete;
		session_poll& operator=(const session_poll&) = delete;

	private:
		session_file& m_file;
	};

	enum class watch_action
	{
		wait,   // keep watching
		retire, // stop watching and do nothing: the session answers STOP, or the run already ends through the watch
		join,   // STOP taken: a teardown already in flight ends the run
		quit,   // STOP taken with nothing booted
		kill,   // STOP taken with a boot loaded or running: native teardown
	};

	// One look by the boot watch, given the emulator's state now.
	watch_action watch_step(bool stopped, bool stopping);
} // namespace pbd::stop_request
