#pragma once

#include "pbd_costume_select.h"
#include "Emu/PBD/core/customs/pbd_custom_files.h"

#include <functional>
#include <memory>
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
	// Puts the names and picture paths the launcher saved on the cards they belong to.
	void add_labels(snapshot& view, const std::vector<custom_files::label>& labels);
	namespace detail
	{
		using cards = std::vector<costume_select::card>;
		using reader = std::function<void(const std::filesystem::path&, cards&)>;

		// Only the latest row matters. The reader owns its copy while the pad and renderer share the published row.
		class picture_cache
		{
			struct state;
			std::shared_ptr<state> data;

		public:
			picture_cache(const picture_cache&) = delete;
			u64 revision() const;
			explicit picture_cache(reader source = custom_files::read_card_pictures<cards>);
			~picture_cache();
			void publish(snapshot value, const std::filesystem::path& file, const cards* borrowed = nullptr);
			snapshot load();
			// False if the request finished without entering the reader.
			bool wait_for_read();
			void wait();
		};
	} // namespace detail
	void publish(snapshot value);
	void publish_row(u64 generation, u32 side, const costume_select::row& menu) noexcept;
	snapshot load();
	u64 revision();
} // namespace pbd::costume_panel
