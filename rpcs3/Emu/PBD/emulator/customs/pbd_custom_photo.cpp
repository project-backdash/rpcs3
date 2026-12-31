#include "stdafx.h"
#include "pbd_custom_photo.h"
#include "Emu/PBD/core/customs/pbd_picture_facing.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "Emu/PBD/core/util/pbd_file_host.h"
#include "png.h"

#include <algorithm>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#define STBI_WRITE_NO_STDIO
#include "stb_image_write.h"
#include <condition_variable>
#include <deque>
#include <thread>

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
		// The picture on screen matters more than the portrait: without room for the copy the portrait is taken again later.
		value.valid = value.valid && pbd::try_optional([&]
		{
			value.rgba.assign(pixels.begin(), pixels.end());
		});
		if (value.valid)
		{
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

	bool save_picture(const std::filesystem::path& target, std::span<const u8> bytes)
	{
		if (bytes.empty() || bytes.size() > 1024 * 1024)
			return false;
		const std::string_view data(reinterpret_cast<const char*>(bytes.data()), bytes.size());
		return file_host::publish_serial(target, data) == file_host::serial_publication::published;
	}

	namespace detail
	{
		// Writes the picture beside its place and moves it there whole. A picture that is there already stays.
		void write_picture(const std::vector<u8>& jpeg, const std::filesystem::path& target)
		{
			std::error_code error;
			std::filesystem::create_directories(target.parent_path(), error);
			if (error || !save_picture(target, jpeg))
				return;
			published_pictures.fetch_add(1, std::memory_order_release);
		}

		void save(const job& picture)
		{
			const auto jpeg = encode_jpeg(portrait(picture.value, picture.side == 0, picture.side == 1), picture.side);
			if (jpeg.empty())
				return;
			for (const auto& target : picture.targets)
			{
				// A target that cannot be written does not cost the others their picture.
				try_optional([&]
					{
						write_picture(jpeg, target);
					});
			}
		}

		// Saves pictures one after another on a thread of its own, so the game never waits for the encoder or the disk.
		struct writer::state
		{
			std::mutex mutex;
			std::condition_variable ready;
			std::deque<job> queue;
			bool stopping = false, done = false;

			void run(const std::function<void(const job&)>& publish)
			{
				std::unique_lock lock(mutex);
				for (;;)
				{
					ready.wait(lock, [&]
						{
							return stopping || !queue.empty();
						});
					if (queue.empty())
						break;
					auto next = std::move(queue.front());
					queue.pop_front();
					lock.unlock();
					try_optional([&]
						{
							publish(next);
						});
					lock.lock();
				}
				done = true;
				ready.notify_one();
			}
		};

		writer::writer(std::function<void(const job&)> publish, std::chrono::milliseconds grace) : data(std::make_shared<state>()), drain(grace)
		{
			std::thread(&state::run, data, std::move(publish)).detach();
		}

		writer::~writer()
		{
			// Let ordinary saves finish. A blocked save owns its frame and paths and never calls the logger at exit.
			std::unique_lock lock(data->mutex);
			data->stopping = true;
			data->ready.notify_one();
			if (!data->ready.wait_for(lock, drain, [&]
					{
						return data->done;
					}))
				data->queue.clear();
		}

		// False when two pictures wait already.
		bool writer::add(job picture)
		{
			std::lock_guard lock(data->mutex);
			if (data->queue.size() >= 2)
				return false;
			data->queue.push_back(std::move(picture));
			data->ready.notify_one();
			return true;
		}
	} // namespace detail

	bool save_async(frame value, u32 side, std::vector<std::filesystem::path> targets)
	{
		if (!value.valid || targets.empty())
			return false;
		try
		{
			static detail::writer worker(detail::save);
			return worker.add({std::move(value), side, std::move(targets)});
		}
		catch (...)
		{
			return false;
		}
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
