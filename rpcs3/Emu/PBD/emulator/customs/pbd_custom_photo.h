#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <vector>

namespace pbd::custom_photo
{
	using u8 = std::uint8_t;
	using u32 = std::uint32_t;
	using u64 = std::uint64_t;
	inline std::atomic<u64> input_serial{0};
	inline std::atomic<u64> published_pictures{0};
	void observe_input(u32 word, bool fighting) noexcept;
	// A picture observes a neutral opening and abandons it as soon as either player's input changes it.
	class entry_pose
	{
		bool m_practice = false;
		u32 m_frames = 0;
		u64 m_input = 0;

	public:
		static constexpr u32 maximum_opening_boundaries = 600;
		void arm_practice() noexcept;
		void finish() noexcept
		{
			m_practice = false;
		}
		bool observe(u32 mode, u32 scene, u32 phase, bool visible = true) noexcept;
	};
	struct frame
	{
		u64 ticket = 0, generation = 0, flip = 0;
		u32 width = 0, height = 0;
		bool valid = false;
		std::vector<u8> rgba;
	};
	// Keep a fixed portrait size across output resolutions; fighter openings use the player's side of the frame.
	frame portrait(const frame& source, bool player_one = false, bool player_two = false);

	// One explicit capture crosses from the editor's owner thread to the renderer. No guest memory or file path crosses it.
	class channel
	{
		std::mutex m_mutex;
		std::atomic<bool> m_pending{false};
		std::atomic<u64> m_latest_flip{0};
		u64 m_serial = 0, m_ticket = 0, m_generation = 0, m_after = 0;
		bool m_copied = false;
		std::optional<frame> m_result;

	public:
		u64 request(u64 generation, u64 after_flip);
		u64 wants_frame(u64 generation, u64 flip);
		u64 latest_flip() const noexcept
		{
			return m_latest_flip.load(std::memory_order_acquire);
		}
		void deliver(u64 ticket, u64 generation, u64 flip, std::span<const u8> pixels, u32 width, u32 height, bool bgra, bool fence_ok);
		std::optional<frame> take(u64 ticket);
		void cancel(u64 ticket);
	};
	inline channel pending;
	std::vector<u8> encode_png(const frame& value);
	std::vector<u8> encode_jpeg(const frame& value, u32 side = 0);
	// Publish only a complete picture, without replacing an existing one.
	bool save_picture(const std::filesystem::path& target, std::span<const u8> bytes);
	namespace detail
	{
		struct job
		{
			frame value;
			u32 side;
			std::vector<std::filesystem::path> targets;
		};

		class writer
		{
			struct state;
			std::shared_ptr<state> data;
			std::chrono::milliseconds drain;

		public:
			explicit writer(std::function<void(const job&)> save, std::chrono::milliseconds grace = std::chrono::milliseconds(100));
			writer(const writer&) = delete;
			~writer();
			bool add(job picture);
		};
	} // namespace detail
	bool save_async(frame value, u32 side, std::vector<std::filesystem::path> targets);
} // namespace pbd::custom_photo
