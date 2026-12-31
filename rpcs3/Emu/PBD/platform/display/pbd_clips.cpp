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
#include <future>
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
		std::int64_t after_frame_us = 0, requested_us = 0;
		std::optional<std::int64_t> force_from_us;
		options config, next;
		bool changed = false, stopping = false, flush = true, save_asked = false, toggle_asked = false;
		std::optional<bool> recording_asked;
		std::atomic<bool> accepting{false};
		std::atomic<std::uint64_t> dropped{0};
		status state;
		buffer recent;
		live_recording<mp4> recording;
		clock::time_point record_deadline{}, last_publish{};
		std::promise<void> finished;
		sound_encoder sound;
		std::vector<u8> h264; // the parameter sets every file starts with
		std::optional<clip_saver> saver;
		bool clip_written = false; // the saver has a result for report_clip()
#ifdef _WIN32
		video_encoder video;
		std::int64_t record_since_us = 0;
		void pump_video()
		{
			video.pump([this](packet_ptr value)
				{
					if (h264.empty() || video.output_changed())
						video_header(h264, video.header(), recent, recording, record_since_us,
							[this](std::unique_ptr<mp4> part) { end_file(std::move(part), true); });
					accept_packet(std::move(value));
				});
		}
#endif
		impl(options value, std::function<void(status)> callback)
			: publish(std::move(callback)), config(std::move(value)), next(config)
		{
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
			state.last_error = state.error;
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
				state.saved = state.recorded = env::to_utf8(written.path);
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
				clips_log.warning("Could not open or append to the recording.");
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
		void start_recording(std::int64_t since_us)
		{
			record_since_us = since_us;
			recording.start(since_us);
			state.error.clear();
			record_deadline = clock::now() + std::chrono::minutes(60);
			force_from_us = since_us;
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
			bool save, start, finish, exit, flush;
			std::int64_t since_us;
		};
		// Stop takes the queue under the same lock as an incoming frame. Later pictures belong only to the buffer.
		work next_work()
		{
			// The encoder answers without a wake-up, so its answers are looked for while a frame or a packet waits on it.
			const auto look_again = video.busy() || !waiting.empty() ? std::chrono::milliseconds(3) : std::chrono::milliseconds(1000);
			std::unique_lock lock(mutex);
			wake.wait_for(lock, look_again, [&]
				{
					return stopping || !frames.empty() || heard.ready() || changed || save_asked || toggle_asked || recording_asked || clip_written;
				});
			if (std::exchange(changed, false))
				apply_options();
			if (std::exchange(clip_written, false))
				report_clips();
			for (auto& value : frames)
				waiting.push_back(std::move(value));
			frames.clear();
			const bool active = recording.active();
			const bool wanted = std::exchange(recording_asked, std::nullopt).value_or(active) != std::exchange(toggle_asked, false);
			const bool start = wanted && !active && !stopping;
			const bool finish = active && (!wanted || stopping || clock::now() >= record_deadline);
			accepting = !stopping && (config.background || start || (recording.active() && !finish));
			return {heard.take(accepting), std::exchange(save_asked, false), start, finish, stopping, flush, requested_us};
		}
		// The encoder asks for each input; a frame waits for that request, or for a pooled frame to come back, rather than
		// being dropped when a group of frames arrives faster.
		void encode_frames(bool finishing)
		{
			while (!finishing && waiting.size() > queued_frames)
			{
				waiting.pop_front();
				++dropped;
			}
			while (!waiting.empty())
			{
				if (force_from_us && static_cast<std::int64_t>(waiting.front().timestamp_ms) * 1000 >= *force_from_us)
				{
					video.force_keyframe();
					force_from_us.reset();
				}
				if (!video.submit(waiting.front()))
					break;
				waiting.pop_front();
				pump_video();
			}
		}
		void encode_sound(const std::deque<sound_block>& blocks)
		{
			for (const auto& block : blocks)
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
			{
				std::lock_guard lock(mutex);
				if (stopping)
					return;
				state.available = true;
				accepting = config.background;
			}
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
		void finish_recording(const work& now)
		{
			// Keep the normal three-millisecond encoder cadence. A stalled card must not trap the window on exit.
			const auto limit = clock::now() + std::chrono::milliseconds(250);
			recording.finish([&]
				{
					pump_video();
					encode_frames(true);
					if (waiting.empty())
						video.drain();
					if (!waiting.empty() || video.busy())
						return false;
					encode_sound(now.sound);
					sound.finish([this](packet_ptr packet) { accept_packet(std::move(packet)); });
					return true;
				},
				[&]
				{
					if (clock::now() >= limit)
					{
						encode_sound(now.sound);
						return false;
					}
					std::this_thread::sleep_for(std::chrono::milliseconds(3));
					return true;
				},
				[&](std::unique_ptr<mp4> file, bool complete)
				{
					end_file(std::move(file), complete);
				});
			dropped += waiting.size();
			waiting.clear();
			notify();
		}
		void record_until_stopped()
		{
			for (;;)
			{
				const auto now = next_work();
				if (now.start)
					start_recording(now.since_us);
				if (now.exit && !now.flush)
				{
					if (recording.active())
						end_file(recording.stop(), false);
					break;
				}
				if (now.finish)
					finish_recording(now);
				else
				{
					pump_video();
					if (config.background || recording.active())
					{
						encode_frames(false);
						encode_sound(now.sound);
					}
					else
						waiting.clear();
				}
				if (now.save)
					save_recent();
				if (now.exit)
					break;
				if (state.dropped != dropped.load() && clock::now() - last_publish >= std::chrono::seconds(1))
					notify();
			}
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
				if (state.available)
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
		void run_worker()
		{
			if (!pbd::try_optional([this]
					{
						run();
					}))
				accepting = false;
			saver.reset();
			finished.set_value();
		}
	};

	recorder::recorder(options config, std::function<void(status)> publish)
		: m(std::make_shared<impl>(std::move(config), std::move(publish))), worker(&impl::run_worker, m)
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
		m->requested_us = m->after_frame_us;
		m->wake.notify_one();
	}
	void recorder::set_recording(bool on)
	{
		std::lock_guard lock(m->mutex);
		m->recording_asked = on;
		m->toggle_asked = false;
		m->requested_us = m->after_frame_us;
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
		if (!m->accepting || m->stopping)
			return false;
		if (m->frames.size() >= impl::queued_frames || !pbd::try_optional([&]
			{
				m->frames.emplace_back(timestamp_ms, pitch, width, height, pixel_format, std::move(frame));
			}))
		{
			++m->dropped;
			return false;
		}
		m->after_frame_us = static_cast<std::int64_t>(timestamp_ms) * 1000 + 1;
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
		if (!m->heard.copy_samples(count, [&]
			{
				return sound_block{timestamp_us, count, channels, std::vector<u8>(buf, buf + count * channels * sizeof(float))};
			}))
		{
			++m->dropped;
			return false;
		}
		m->wake.notify_one();
		return true;
	}
	void recorder::readback_unavailable()
	{
		std::lock_guard lock(m->mutex);
		m->stopping = true;
		m->accepting = false;
		m->wake.notify_one();
	}
	void recorder::stop(bool flush)
	{
		if (!worker.joinable())
			return;
		{
			std::lock_guard lock(m->mutex);
			m->stopping = true;
			m->flush = flush;
			m->accepting = false;
		}
		m->wake.notify_one();
		// The recorder owns the saver callbacks, audio track and encoder. Keep them together if storage
		// stalls. Until the trailer and close succeed the writer has only a .part or unfinished file.
		if (m->finished.get_future().wait_for(std::chrono::seconds(2)) == std::future_status::ready)
			worker.join();
		else
			worker.detach();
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
