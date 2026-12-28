#include "stdafx.h"
#include "util/pbd_clips.h"
#include "Emu/PBD/core/display/pbd_clip_buffer.h"
#include "Emu/PBD/core/display/pbd_clip_sound_queue.h"
#include "Emu/PBD/platform/display/pbd_clip_saver.h"
#include "Emu/PBD/platform/display/pbd_clip_sound.h"
#include "Emu/PBD/platform/display/pbd_clip_writer.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "Emu/PBD/core/display/pbd_display_shape.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

#ifdef _WIN32
#include "Emu/PBD/platform/windows/pbd_clip_video_encoder.h"
#endif

LOG_CHANNEL(clips_log, "PBD Clips");

namespace pbd::clips
{
	namespace
	{
		std::atomic<bool> save_requested{false}, record_requested{false};
		using clock = std::chrono::steady_clock;
		// The encoded size follows this player's picture shape (pbd_display_shape.h), which is fixed for the process.
		const display_shape::clip_size& clip_frame()
		{
			static const display_shape::clip_size size = display_shape::encoded_clip(display_shape::requested());
			return size;
		}
	} // namespace

	struct recorder::impl
	{
		std::function<void(status)> publish;
		std::mutex mutex;
		std::condition_variable wake;
		// Readbacks finished at the same fence check arrive together; they wait for the encoder in order. About 130 ms
		// of frames covers a slow file write or a late encoder input request; only a full queue loses a frame (counted).
		static constexpr std::size_t queued_frames = 8;
		std::deque<utils::video_sink::encoder_frame> frames, waiting;
		sound_queue heard;
		options config, next;
		bool changed = false, stopping = false, save_asked = false, toggle_asked = false;
		std::atomic<bool> accepting{false};
		std::atomic<std::uint64_t> dropped{0};
		status state;
		buffer recent;
		live_recording<mp4> recording;
		clock::time_point record_deadline{}, last_publish{};
		std::thread worker;
		sound_encoder sound;
		std::vector<u8> h264; // the parameter sets every file starts with
		std::optional<clip_saver> saver;
		bool clip_written = false; // the saver has a result for report_clip()
#ifdef _WIN32
		video_encoder video;
		void pump_video()
		{
			video.pump([this](packet_ptr value)
				{
					if (h264.empty())
						h264 = video.header();
					accept_packet(std::move(value));
				});
		}
#endif
		impl(options value, std::function<void(status)> callback)
			: publish(std::move(callback)), config(std::move(value)), next(config)
		{
			worker = std::thread([this]
				{
					run();
				});
		}
		void notify()
		{
			state.background = state.available && config.background;
			state.recording = recording.active();
			state.dropped = dropped.load();
			if (publish)
				publish(state);
			last_publish = clock::now();
		}
		void report_error(std::string text)
		{
			state.error = std::move(text);
			++state.errors;
		}
		// Finishes a recording's file, up to its last whole packet, and says what became of it. `whole`: nothing failed
		// while it recorded.
		void end_file(std::unique_ptr<mp4> file, bool whole)
		{
			const auto written = file ? file->finish() : written_file{};
			state.error.clear();
			if (written.complete)
			{
				state.saved = env::to_utf8(written.path);
				clips_log.notice("Saved the recording as %s", state.saved);
				if (!whole)
					report_error("Recording stopped early. The part before that is saved.");
			}
			else if (!written.path.empty())
			{
				clips_log.error("The recording could not be finished; its file was kept.");
				report_error("Couldn't finish the recording. The unfinished file is in the Clips folder.");
			}
			else
				report_error("Couldn't save the recording. Check the Clips folder.");
		}
		void finish_recording()
		{
			if (auto file = recording.stop())
				end_file(std::move(file), true);
			accepting = config.background && state.available;
			notify();
		}
		void accept_packet(packet_ptr value)
		{
			if (config.background)
				recent.push(value);
			const auto open = [this](std::int64_t start)
			{
				return open_file(config, true, clip_frame(), h264, sound.track(), start);
			};
			const auto failed = [this](std::unique_ptr<mp4> file)
			{
				clips_log.warning("Recording failed: %s", pbd::current_exception_text());
				end_file(std::move(file), false);
				accepting = config.background && state.available;
			};
			if (recording.append(value, open, failed))
				notify();
		}
		void save_recent()
		{
			auto packets = recent.snapshot();
			if (packets.empty())
			{
				report_error(config.background ? "The clip buffer is getting ready." : "Turn on background recording to save the last part.");
				notify();
				return;
			}
			if (!saver->add({config, std::move(packets), h264}))
			{
				report_error("A clip is still saving. Try again in a moment.");
				notify();
			}
		}
		// What became of the clips written since the last look, for the player and the log.
		void report_clips()
		{
			std::string error;
			bool any = false;
			while (auto clip = saver->take())
			{
				any = true;
				if (clip->saved.empty())
					clips_log.error("Saving a clip failed: %s", clip->exception.empty() ? clip->error : clip->exception);
				else
				{
					clips_log.notice("Saved the clip as %s", clip->saved);
					state.saved = std::move(clip->saved);
				}
				if (!clip->error.empty())
					error = std::move(clip->error);
			}
			if (!any)
				return;
			if (error.empty())
				state.error.clear();
			else
				report_error(std::move(error));
			notify();
		}
#ifdef _WIN32
		void start_or_stop_recording()
		{
			if (recording.active())
			{
				finish_recording();
				return;
			}
			recording.start();
			state.error.clear();
			record_deadline = clock::now() + std::chrono::minutes(60);
			video.force_keyframe();
			notify();
		}
		// The options that may change while the recorder runs; the sound format stays as it started.
		void apply_options()
		{
			config.background = next.background;
			config.seconds = next.seconds;
			config.folder = next.folder;
			config.label = next.label;
			recent.seconds(config.seconds);
			if (!config.background)
				recent.clear();
			notify();
		}

		// What the other threads left for the recorder's thread since it last looked.
		struct work
		{
			std::deque<sound_block> sound;
			bool save = false, toggle = false;
		};
		// Waits for work; nothing once the recorder is to stop.
		std::optional<work> next_work()
		{
			// The encoder answers without a wake-up, so its answers are looked for while a frame or a packet waits on it.
			const auto look_again = video.busy() || !waiting.empty() ? std::chrono::milliseconds(3) : std::chrono::milliseconds(1000);
			std::unique_lock lock(mutex);
			wake.wait_for(lock, look_again, [&]
				{
					return stopping || !frames.empty() || heard.ready() || changed || save_asked || toggle_asked || clip_written;
				});
			if (stopping)
				return std::nullopt;
			if (std::exchange(changed, false))
				apply_options();
			if (std::exchange(clip_written, false))
				report_clips();
			for (auto& value : frames)
				waiting.push_back(std::move(value));
			frames.clear();
			return work{heard.take(), std::exchange(save_asked, false), std::exchange(toggle_asked, false)};
		}
		// The encoder asks for each input; a frame waits for that request, or for a pooled frame to come back, rather than
		// being dropped when a group of frames arrives faster.
		void encode_frames()
		{
			if (!accepting)
				waiting.clear();
			while (waiting.size() > queued_frames)
			{
				waiting.pop_front();
				++dropped;
			}
			while (!waiting.empty() && video.submit(waiting.front()))
			{
				waiting.pop_front();
				pump_video();
			}
		}
		void encode_sound(const std::deque<sound_block>& blocks)
		{
			for (const auto& block : blocks)
				if (accepting)
					sound.encode(block, [this](packet_ptr value)
						{
							accept_packet(std::move(value));
						});
		}

		void open_encoders()
		{
			video.open(clip_frame());
			state.encoder = "Media Foundation hardware H.264";
			sound.open(config.channels, config.sample_rate);
			state.available = true;
			accepting = config.background;
			recent.seconds(config.seconds);
			notify();
			saver.emplace([this](const clip_saver::job& clip)
				{
					return open_file(clip.config, false, clip_frame(), clip.h264, sound.track(), clip.packets.front()->time_us);
				},
				[this]
				{
					{
						std::lock_guard lock(mutex);
						clip_written = true;
					}
					wake.notify_one();
				});
		}
		void record_until_stopped()
		{
			while (const auto now = next_work())
			{
				if (now->toggle)
					start_or_stop_recording();
				accepting = config.background || recording.active();
				pump_video();
				encode_frames();
				encode_sound(now->sound);
				if (now->save)
					save_recent();
				if (recording.active() && clock::now() >= record_deadline)
					finish_recording();
				if (state.dropped != dropped.load() && clock::now() - last_publish >= std::chrono::seconds(1))
					notify();
			}
			finish_recording();
			// The player asked for a clip just before the game closed.
			if (save_asked)
				save_recent();
		}
		// The files still open once the recorder ended or failed.
		void finish_files()
		{
			if (saver)
			{
				saver->finish();
				const auto stopped = state.error;
				report_clips();
				if (state.error.empty())
					state.error = stopped;
			}
			if (auto file = recording.stop())
			{
				end_file(std::move(file), false);
				state.error += " Restart the game to record again.";
			}
		}
#endif
		void run()
		{
#ifdef _WIN32
			media_foundation platform;
			try
			{
				platform.start();
				open_encoders();
				record_until_stopped();
			}
			catch (...)
			{
				clips_log.warning("Clip recorder %s: %s", state.available ? "stopped" : "unavailable", pbd::current_exception_text());
				report_error(state.available ? "Clip recording stopped. Restart the game to try again." : "Needs a graphics card video encoder");
			}
			accepting = false;
			finish_files();
			video.close();
#else
			report_error("Needs a graphics card video encoder");
#endif
			state.available = false;
			state.recording = false;
			notify();
			sound.close();
		}
	};

	recorder::recorder(options config, std::function<void(status)> publish) : m(std::make_unique<impl>(std::move(config), std::move(publish)))
	{
		use_internal_audio = true;
		use_internal_video = true;
		m_framerate = 60;
	}
	recorder::~recorder()
	{
		stop();
	}
	void recorder::configure(options config)
	{
		std::lock_guard lock(m->mutex);
		m->next = std::move(config);
		m->changed = true;
		m->wake.notify_one();
	}
	void recorder::save_clip()
	{
		std::lock_guard lock(m->mutex);
		m->save_asked = true;
		m->wake.notify_one();
	}
	void recorder::toggle_recording()
	{
		std::lock_guard lock(m->mutex);
		m->toggle_asked = !m->toggle_asked;
		m->wake.notify_one();
	}
	// Every presented frame is wanted while the buffer or a recording runs. A frame still waiting for the encoder
	// must not turn the next flip away: that skip happened before anything could count it.
	bool recorder::wants_frame() const
	{
		return m->accepting && !m_paused;
	}
	bool recorder::offer_frame(std::vector<u8>& frame, u32 pitch, u32 width, u32 height, s32 pixel_format, usz timestamp_ms)
	{
		if (!wants_frame())
			return false;
		if (!width || !height || width > 16384 || height > 16384 || pitch < width * 4 || frame.size() < static_cast<std::size_t>(pitch) * height)
		{
			++m->dropped;
			return false;
		}
		// The encoder thread never encodes while holding this lock, so the frame-copy thread waits only for a queue swap.
		std::lock_guard lock(m->mutex);
		if (m->frames.size() >= impl::queued_frames)
		{
			++m->dropped;
			return false;
		}
		m->frames.emplace_back(timestamp_ms, pitch, width, height, pixel_format, std::move(frame));
		m->wake.notify_one();
		return true;
	}
	void recorder::frame_dropped()
	{
		++m->dropped;
	}
	bool recorder::offer_samples(const u8* buf, u32 count, u16 channels, usz timestamp_us)
	{
		if (!m->accepting || m_paused)
		{
			m->heard.forget();
			return false;
		}
		if (!buf || !count || count > 4096 || !channels || channels > 8)
			return false;
		if (!m->heard.offer({timestamp_us, count, channels, std::vector<u8>(buf, buf + count * channels * sizeof(float))}, m->mutex))
		{
			++m->dropped;
			return false;
		}
		m->wake.notify_one();
		return true;
	}
	void recorder::stop(bool)
	{
		if (!m || !m->worker.joinable())
			return;
		{
			std::lock_guard lock(m->mutex);
			m->stopping = true;
			m->accepting = false;
		}
		m->wake.notify_one();
		m->worker.join();
	}
	void recorder::pause(bool)
	{
		m_paused = true;
	}
	void recorder::resume()
	{
		m_paused = false;
	}
	void request_save()
	{
		save_requested = true;
	}
	void request_record()
	{
		record_requested = true;
	}
	pad_requests take_requests()
	{
		return {save_requested.exchange(false), record_requested.exchange(false)};
	}
	bool hardware_available()
	{
#ifdef _WIN32
		try
		{
			media_foundation platform;
			platform.start();
			video_encoder encoder;
			encoder.open(clip_frame());
			return true;
		}
		catch (...)
		{
			clips_log.notice("Clip recording is not available: %s", pbd::current_exception_text());
			return false;
		}
#else
		return false;
#endif
	}
} // namespace pbd::clips
