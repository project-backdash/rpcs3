#pragma once

#include "pbd_costume_select.h"
#include "Emu/PBD/core/customs/pbd_custom_files.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>

namespace pbd::costume_panel
{
	using u32 = std::uint32_t;
	using u64 = std::uint64_t;
	constexpr bool requested(bool set, bool practice, bool customize, bool offline = false) noexcept
	{
		return set || practice || customize || offline;
	}
	std::string_view fighter_name(u32 row);
	std::string label(const costume_select::card& card);
	struct snapshot
	{
		u64 generation = 0;
		bool visible = false, open = false;
		u32 side = 0, focus = 0;
		std::vector<costume_select::card> cards;
		bool operator==(const snapshot&) const = default;
	};
	snapshot compose(u64 generation, u32 side, const costume_select::row& menu);
	// Puts the names and pictures the launcher saved on the cards they belong to.
	void add_labels(snapshot& view, const std::vector<custom_files::label>& labels);
	namespace detail
	{
		inline std::mutex mutex;
		inline snapshot current;
		inline std::atomic<u64> serial{0};
		struct picture_cache
		{
			std::filesystem::path index;
			u64 generation = 0, revision = 0;
			bool open = false;
			std::vector<custom_wire::drawn> identities;
			std::vector<std::vector<std::uint8_t>> pictures;
			void decorate(snapshot& value, const std::filesystem::path& file);
		};
		inline picture_cache local_pictures;
	} // namespace detail
	void publish(snapshot value);
	snapshot load();
	u64 revision();
} // namespace pbd::costume_panel
