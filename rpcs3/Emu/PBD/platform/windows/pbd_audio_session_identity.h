#pragma once

// The game's name, icon and group in the volume mixer of Windows.
#ifdef _WIN32
#include <Windows.h>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace pbd::audio_session
{
	// A stable grouping lets the Windows mixer control all related sound together.
	inline constexpr GUID grouping{0x96f04c3a, 0x9a08, 0x4f3c, {0xb8, 0xf1, 0x72, 0x5d, 0xd8, 0xc5, 0x6e, 0xa1}};

	// Labels the game's sessions twice a second for the whole run. Every output device has a session of its own, and the game
	// gets a new one whenever its stream is opened again: the player picks another output, a headset is plugged in, a game
	// starts. Until that session joins the group it plays at a volume of its own and not at the one set in the mixer, so a
	// longer wait could be heard. Windows can announce new sessions instead, but only through an object kept alive for each
	// device and a second listener for devices that come and go, both called on threads of the sound service.
	class identity_worker
	{
		std::mutex m_mutex;
		std::condition_variable m_wake;
		bool m_stop = false;
		std::thread m_thread;

		void keep_labelled();
		void run() noexcept;

	public:
		identity_worker();
		~identity_worker();
	};

	// Starts the worker of this process, once.
	void start() noexcept;
} // namespace pbd::audio_session
#endif
