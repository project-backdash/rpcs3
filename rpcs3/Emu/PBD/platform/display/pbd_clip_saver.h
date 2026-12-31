#pragma once

// Writes the clips a player saves, on a thread of its own, while the recorder goes on encoding.
#include "Emu/PBD/platform/display/pbd_clip_writer.h"
#include "util/pbd_clips.h"

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace pbd::clips
{
	class clip_saver
	{
	public:
		struct job
		{
			options config;
			std::vector<packet_ptr> packets;
			std::vector<std::uint8_t> h264;
		};
		// The file of a clip, or what to tell the player instead and, when an exception ended it, that one's text.
		struct result
		{
			std::string saved, error, exception;
		};

	private:
		std::function<std::unique_ptr<mp4>(const job&)> m_open;
		std::function<void()> m_saved;
		std::mutex m_mutex;
		std::condition_variable m_wake;
		std::deque<job> m_jobs;
		std::deque<result> m_results;
		bool m_stopping = false;
		std::thread m_thread;

		result write(const job& clip) const;
		void run();

	public:
		// `open` opens a clip's file and `saved` says that take() has something; both run on the saver's thread.
		clip_saver(std::function<std::unique_ptr<mp4>(const job&)> open, std::function<void()> saved);
		~clip_saver();
		clip_saver(const clip_saver&) = delete;
		clip_saver& operator=(const clip_saver&) = delete;

		// False while two clips wait already or once finish() has closed the queue.
		bool add(job clip);
		// What became of the next clip written, in order; nothing once every one was told.
		std::optional<result> take();
		// Writes the clips that still wait and ends the thread. take() still has their results.
		void finish();
	};
} // namespace pbd::clips
