#include "stdafx.h"
#include "pbd_custom_photo.h"
#include "Emu/PBD/core/customs/pbd_picture_facing.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "png.h"

#include <algorithm>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#define STBI_WRITE_NO_STDIO
#include "stb_image_write.h"
#include <condition_variable>
#include <deque>
#include <fstream>
#include <thread>

LOG_CHANNEL(pbd_photo_log, "PBD Costume Picture");

namespace pbd::custom_photo
{
	void observe_input(u32 word, bool fighting) noexcept
	{
		if (word && fighting)
			input_serial.fetch_add(1, std::memory_order_release);
	}

	void entry_pose::arm_practice() noexcept
	{
		m_practice = true;
		m_frames = 0;
		m_input = input_serial.load(std::memory_order_acquire);
	}

	bool entry_pose::observe(u32 mode, u32 scene, u32 phase, bool visible) noexcept
	{
		const bool local_practice = mode == supported_game::practice_mode;
		// Loading may finish while the host still hides the game; remember that opening until it is shown.
		if (local_practice && scene == supported_game::scene::resource_load)
			arm_practice();
		if (!local_practice || scene == supported_game::scene::character_select)
			finish();
		if (local_practice && m_practice &&
			(input_serial.load(std::memory_order_acquire) != m_input ||
				(visible && scene == supported_game::scene::round_play && ++m_frames > maximum_opening_boundaries)))
			finish();
		return visible && scene == supported_game::scene::round_play &&
		       (local_practice ? phase == supported_game::battle_phase::practice_fight && m_practice : phase == supported_game::battle_phase::round_call);
	}

	frame portrait(const frame& source, bool player_one, bool player_two)
	{
		frame out{source.ticket, source.generation, source.flip, 320, 480};
		if (!source.valid || source.width < 2 || source.height < 2 || source.rgba.size() != u64{source.width} * source.height * 4)
			return out;
		out.valid = true;
		out.rgba.resize(out.width * out.height * 4);
		// The stock fight bars and Practice damage text occupy the top quarter of the guest image.
		const u32 top = source.height / 4;
		const u32 crop_height = source.height - top;
		const u32 crop_width = std::min(source.width, crop_height * 2 / 3);
		const u32 centre = player_one ? source.width / 3 : player_two ? source.width * 2 / 3 :
		                                                                source.width / 2;
		const u32 left = std::min(source.width - crop_width, centre > crop_width / 2 ? centre - crop_width / 2 : 0);
		for (u32 y = 0; y < out.height; ++y)
			for (u32 x = 0; x < out.width; ++x)
			{
				const auto from = (u64{top + y * crop_height / out.height} * source.width + left + x * crop_width / out.width) * 4;
				std::copy_n(source.rgba.begin() + from, 4, out.rgba.begin() + (y * out.width + x) * 4);
			}
		return out;
	}

	u64 channel::request(u64 generation, u64 after_flip)
	{
		std::lock_guard lock(m_mutex);
		if (m_ticket && generation == m_generation)
			return 0;
		m_ticket = ++m_serial;
		m_generation = generation;
		m_after = after_flip;
		m_copied = false;
		m_result.reset();
		m_pending.store(true, std::memory_order_release);
		return m_ticket;
	}

	u64 channel::wants_frame(u64 generation, u64 flip)
	{
		m_latest_flip.store(flip, std::memory_order_release);
		if (!m_pending.load(std::memory_order_acquire))
			return 0;
		std::lock_guard lock(m_mutex);
		if (!m_ticket || m_copied || generation != m_generation || flip <= m_after)
			return 0;
		m_copied = true;
		return m_ticket;
	}

	void channel::deliver(u64 ticket, u64 generation, u64 flip, std::span<const u8> pixels, u32 width, u32 height, bool bgra, bool fence_ok)
	{
		std::lock_guard lock(m_mutex);
		if (!ticket || ticket != m_ticket || generation != m_generation || flip <= m_after || m_result)
			return;
		frame value{ticket, generation, flip, width, height};
		const u64 bytes = u64{width} * height * 4;
		value.valid = fence_ok && width && height && width <= 4096 && height <= 4096 && pixels.size() == bytes;
		if (value.valid)
		{
			value.rgba.assign(pixels.begin(), pixels.end());
			for (std::size_t at = 0; at < value.rgba.size(); at += 4)
			{
				if (bgra)
					std::swap(value.rgba[at], value.rgba[at + 2]);
				value.rgba[at + 3] = 255;
			}
		}
		m_result = std::move(value);
	}

	std::optional<frame> channel::take(u64 ticket)
	{
		std::lock_guard lock(m_mutex);
		if (!ticket || ticket != m_ticket || !m_result)
			return {};
		auto result = std::move(m_result);
		m_result.reset();
		m_ticket = 0;
		m_pending.store(false, std::memory_order_release);
		return result;
	}

	void channel::cancel(u64 ticket)
	{
		std::lock_guard lock(m_mutex);
		if (ticket && ticket == m_ticket)
		{
			m_ticket = 0;
			m_pending.store(false, std::memory_order_release);
			m_result.reset();
		}
	}

	std::vector<u8> encode_jpeg(const frame& value, u32 side)
	{
		if (!value.valid || !value.width || !value.height || value.width > 320 || value.height > 480 ||
			value.rgba.size() != u64{value.width} * value.height * 4)
			return {};
		std::vector<u8> out;
		const auto append = [](void* context, void* bytes, int count)
		{
			auto& buffer = *static_cast<std::vector<u8>*>(context);
			const auto* first = static_cast<const u8*>(bytes);
			buffer.insert(buffer.end(), first, first + count);
		};
		for (int quality : {75, 65, 55, 45, 35, 25, 15, 5})
		{
			out.clear();
			if (stbi_write_jpg_to_func(append, &out, value.width, value.height, 4, value.rgba.data(), quality) &&
				out.size() + picture_facing::marker_bytes <= 30 * 1024)
			{
				picture_facing::record(out, side);
				return out;
			}
		}
		return {};
	}

	namespace
	{
		struct job
		{
			frame value;
			u32 side;
			std::vector<std::filesystem::path> targets;
		};

		// Writes the picture beside its place and moves it there whole. A picture that is there already stays.
		void write_picture(const std::vector<u8>& jpeg, const std::filesystem::path& target, const frame& source)
		{
			std::error_code error;
			std::filesystem::create_directories(target.parent_path(), error);
			auto temporary = target;
			temporary += "." + std::to_string(source.generation) + ".tmp";
			std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
			file.write(reinterpret_cast<const char*>(jpeg.data()), jpeg.size());
			file.close();
			if (file && !std::filesystem::exists(target, error))
			{
				std::filesystem::rename(temporary, target, error);
				if (!error)
				{
					published_pictures.fetch_add(1, std::memory_order_release);
					pbd_photo_log.notice("Costume picture saved: %s (%u bytes, flip %u).", pbd::env::to_utf8(target), jpeg.size(), source.flip);
				}
			}
			std::filesystem::remove(temporary, error);
		}

		void save(const job& picture)
		{
			const auto jpeg = encode_jpeg(portrait(picture.value, picture.side == 0, picture.side == 1), picture.side);
			if (jpeg.empty())
				return;
			for (const auto& target : picture.targets)
			{
				try
				{
					write_picture(jpeg, target, picture.value);
				}
				catch (...)
				{
					// One target that cannot be written or named in the log does not cost the others their picture.
					pbd_photo_log.error("A costume picture was not saved.");
				}
			}
		}

		// Saves pictures one after another on a thread of its own, so the game never waits for the encoder or the disk.
		class writer
		{
			std::mutex m_mutex;
			std::condition_variable m_ready;
			std::deque<job> m_queue;
			bool m_stopping = false;
			std::thread m_thread{&writer::run, this};

			void run()
			{
				for (;;)
				{
					job next;
					{
						std::unique_lock lock(m_mutex);
						m_ready.wait(lock, [this]
							{
								return m_stopping || !m_queue.empty();
							});
						if (m_queue.empty())
							return;
						next = std::move(m_queue.front());
						m_queue.pop_front();
					}
					try
					{
						save(next);
					}
					catch (...)
					{
						pbd_photo_log.error("A costume picture could not be encoded.");
					}
				}
			}

		public:
			~writer()
			{
				{
					std::lock_guard lock(m_mutex);
					m_stopping = true;
				}
				m_ready.notify_one();
				m_thread.join();
			}
			// False when two pictures wait already.
			bool add(job picture)
			{
				std::lock_guard lock(m_mutex);
				if (m_queue.size() >= 2)
					return false;
				m_queue.push_back(std::move(picture));
				m_ready.notify_one();
				return true;
			}
		};
	} // namespace

	bool save_async(frame value, u32 side, std::vector<std::filesystem::path> targets)
	{
		static writer worker;
		return value.valid && !targets.empty() && worker.add({std::move(value), side, std::move(targets)});
	}

	std::vector<u8> encode_png(const frame& value)
	{
		const u64 raw_size = u64{value.width} * value.height * 4;
		if (!value.valid || !value.width || !value.height || value.width > 4096 || value.height > 4096 || value.rgba.size() != raw_size)
			return {};
		png_image image{};
		image.version = PNG_IMAGE_VERSION;
		image.width = value.width;
		image.height = value.height;
		image.format = PNG_FORMAT_RGBA;
		png_alloc_size_t size = 0;
		if (!png_image_write_to_memory(&image, nullptr, &size, 0, value.rgba.data(), 0, nullptr) || size > raw_size + 1024 * 1024)
		{
			png_image_free(&image);
			return {};
		}
		std::vector<u8> out(size);
		const bool written = png_image_write_to_memory(&image, out.data(), &size, 0, value.rgba.data(), 0, nullptr) != 0;
		png_image_free(&image);
		if (!written)
			return {};
		out.resize(size);
		return out;
	}
} // namespace pbd::custom_photo
