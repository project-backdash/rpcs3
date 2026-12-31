#include "Emu/PBD/core/match/pbd_notice_art.h"
#include "Emu/PBD/core/display/pbd_game_overlay.h"
#include "Emu/PBD/core/util/pbd_bytes.h"
#include "Emu/PBD/core/util/pbd_small_file.h"
#include "Emu/PBD/core/game/pbd_game_profile.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>
#include <system_error>

namespace pbd::notice_art
{
	namespace
	{
		constexpr std::size_t max_picture_bytes = 4 * 1024 * 1024, max_version_bytes = 256;
		constexpr std::chrono::seconds retry_every{10};

		cache shared;

		// The folder's recipe: version.txt holds recipe_version, with or without a line end.
		bool version_matches(const std::filesystem::path& directory)
		{
			std::error_code ec;
			const auto path = directory / "version.txt";
			if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(path, ec)))
				return false;
			auto text = pbd::small_file::read(path, max_version_bytes).value;
			while (text && !text->empty() && (text->back() == '\n' || text->back() == '\r'))
				text->pop_back();
			return text == recipe_version;
		}

		// A PNG's 8-bit colour type and size from its header: signature, then IHDR's width, height, bit depth and colour type.
		bool header_matches(const std::vector<std::uint8_t>& data, const entry& expected) noexcept
		{
			static constexpr std::array<std::uint8_t, 16> start{0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n', 0, 0, 0, 13, 'I', 'H', 'D', 'R'};
			if (data.size() < 33 || !std::equal(start.begin(), start.end(), data.begin()))
				return false;
			const auto word = [&](std::size_t at)
			{
				return pbd::bytes::be32(data.data() + at);
			};
			const std::uint8_t depth = data[24], colour = data[25];
			const bool type = colour == 6 || (expected.rgb && colour == 2);
			return word(16) == expected.width && word(20) == expected.height && depth == 8 && type;
		}

	} // namespace

	const std::array<entry, picture_count>& entries()
	{
		static const auto list = []
		{
			std::array<entry, picture_count> out{};
			out[static_cast<u32>(picture::placement_stone)] = {"placement-stone.png", 492, 192, false};
			out[static_cast<u32>(picture::placement_match)] = {"placement-match.png", 1000, 400, false};
			out[static_cast<u32>(picture::new_challenger)] = {"new-challenger.png", 1240, 168, false};
			out[static_cast<u32>(picture::select_flames)] = {"select-flames.png", 1280, 720, true};
			out[static_cast<u32>(picture::match_font)] = {"match-font3-v1.png", 1024, 256};
			for (const u32 total : {5u, 4u})
				for (u32 lit = 0; lit <= total; ++lit)
					for (const bool flash : {false, true})
						if (const auto id = lamps(total, lit, flash))
							out[*id] = {"lamps-" + std::to_string(total) + "-" + std::to_string(lit) + (flash ? "-flash" : "") + ".png", 696, 320, false};
			return out;
		}();
		return list;
	}

	static bytes read_entry(const std::filesystem::path& directory, const entry& expected)
	{
		std::error_code ec;
		const auto path = directory / expected.name;
		if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(path, ec)) || ec)
			return {};
		const auto folder = std::filesystem::canonical(directory, ec);
		const auto file_path = ec ? std::filesystem::path{} : std::filesystem::canonical(path, ec);
		if (ec || file_path.parent_path() != folder)
			return {};
		const auto file = pbd::small_file::read(file_path, max_picture_bytes);
		if (!file.value)
			return {};
		auto data = std::make_shared<const std::vector<std::uint8_t>>(file.value->begin(), file.value->end());
		return header_matches(*data, expected) ? data : nullptr;
	}

	bytes read_picture(const std::filesystem::path& directory, u32 id)
	{
		if (id >= picture_count || directory.empty() || !directory.is_absolute())
			return {};
		return read_entry(directory, entries()[id]);
	}

	template <typename Load>
	static void read_missing(folder& out, const std::filesystem::path& directory, Load load)
	{
		if (out.found == picture_count || directory.empty() || !directory.is_absolute() || !version_matches(directory))
			return;
		out.recipe = true;
		for (u32 id = 0; id < picture_count; ++id)
			if (!out.pictures[id] && load(out.pictures[id], id))
				out.found++;
	}

	folder read_folder(const std::filesystem::path& directory, folder held)
	{
		read_missing(held, directory, [&](bytes& slot, u32 id)
			{
				slot = read_picture(directory, id);
				return static_cast<bool>(slot);
			});
		return held;
	}

	struct cache::state
	{
		std::mutex mutex;
		std::condition_variable changed;
		folder pictures;
		std::shared_ptr<search_badge::reader> search;
		// Every rank's plate from the launcher's rank badges (PBD_RANK_BADGES), for the plates beside the players' names.
		std::array<bytes, pbd::game_profile::top_rank + 1> rank_badges{};
		enum class availability
		{
			missing_by_design,
			expected_but_unread,
			loaded
		};
		static availability status(const std::filesystem::path& folder, bool complete)
		{
			if (folder.empty())
				return availability::missing_by_design;
			return complete ? availability::loaded : availability::expected_but_unread;
		}
		availability notices = availability::expected_but_unread, badges_state = availability::expected_but_unread;
		bool started = false, requested = false, busy = false, stopping = false;
		std::chrono::steady_clock::time_point next_retry{};
		std::atomic<std::uint64_t> revision{0};

		void run(const std::filesystem::path& directory, const std::filesystem::path& badges, const reader& read)
		{
			std::unique_lock lock(mutex);
			for (;;)
			{
				changed.wait(lock, [&]
					{
						return stopping || requested || search;
					});
				if (stopping)
					return;
				if (search)
				{
					// The pending pointer stays set until all access outside the lock has ended.
					lock.unlock();
					try
					{
						search->refusal = search_badge::poll(*search, std::chrono::steady_clock::now());
					}
					catch (...)
					{
						// Keep the last valid badge until the next poll.
					}
					lock.lock();
					search.reset();
					changed.notify_all();
					continue;
				}
				requested = false;
				busy = true;
				lock.unlock();
				try
				{
					// Only this worker fills empty slots. Publish each one before starting the next read.
					const auto publish = [&](bytes& slot, bytes value)
					{
						if (!value)
							return false;
						std::lock_guard guard(mutex);
						slot = std::move(value);
						revision.fetch_add(1, std::memory_order_release);
						return true;
					};
					read_missing(pictures, directory, [&](bytes& slot, u32 id)
						{
							return publish(slot, read(id));
						});
					for (u32 rank = 0; rank < rank_badges.size(); ++rank)
						if (!rank_badges[rank])
							publish(rank_badges[rank], pbd::game_overlay::read_rank_badge(badges, rank));
				}
				catch (...)
				{
					// Leave any missing images for the next request.
				}
				lock.lock();
				notices = status(directory, pictures.found == picture_count);
				badges_state = status(badges, std::ranges::find(rank_badges, bytes{}) == rank_badges.end());
				busy = false;
				changed.notify_all();
			}
		}
	};

	cache::cache() : data(std::make_shared<state>()) {}

	cache::~cache()
	{
		std::lock_guard lock(data->mutex);
		data->stopping = true;
		data->requested = false;
		data->changed.notify_all();
	}

	void cache::start(std::filesystem::path pictures, std::filesystem::path badges, reader source, bool search)
	{
		std::lock_guard lock(data->mutex);
		if (data->started || (pictures.empty() && badges.empty() && !source && !search))
			return;
		// A slow filesystem can outlive even the static list of picture names.
		if (!source)
			source = [pictures, list = entries()](u32 id)
			{
				return read_entry(pictures, list[id]);
			};
		std::thread(&state::run, data, std::move(pictures), std::move(badges), std::move(source)).detach();
		data->started = data->requested = true;
	}

	bool cache::retry(std::chrono::steady_clock::time_point now)
	{
		std::lock_guard lock(data->mutex);
		if (!data->started || now < data->next_retry ||
			(data->notices != state::availability::expected_but_unread && data->badges_state != state::availability::expected_but_unread))
			return false;
		data->next_retry = now + retry_every;
		data->requested = true;
		data->changed.notify_all();
		return true;
	}

	std::function<void()> cache::idle_wait() const
	{
		return [held = data]
		{
			std::unique_lock lock(held->mutex);
			held->changed.wait(lock, [&]
				{
					return !held->busy && !held->requested && (!held->search || held->stopping);
				});
		};
	}

	bytes cache::get(u32 id) const
	{
		std::lock_guard lock(data->mutex);
		return id < picture_count ? data->pictures.pictures[id] : bytes{};
	}

	bytes cache::rank_badge(u32 rank) const
	{
		std::lock_guard lock(data->mutex);
		return rank < data->rank_badges.size() ? data->rank_badges[rank] : bytes{};
	}

	std::uint64_t cache::revision() const noexcept
	{
		return data->revision.load(std::memory_order_acquire);
	}

	std::string cache::poll_search(const std::shared_ptr<search_badge::reader>& from, std::chrono::steady_clock::time_point now)
	{
		if (!from)
			return {};
		std::lock_guard lock(data->mutex);
		if (!data->started || data->search || data->stopping)
			return {};
		if (from->shown.generation > search_badge::load().generation)
			search_badge::publish(from->shown);
		if (now >= from->next)
		{
			data->search = from;
			data->changed.notify_all();
		}
		return std::exchange(from->refusal, {});
	}

	std::string poll_search(const std::shared_ptr<search_badge::reader>& from, std::chrono::steady_clock::time_point now)
	{
		return shared.poll_search(from, now);
	}

	void load(bool search) noexcept
	{
		try
		{
			shared.start(pbd::configuration::current().path("PBD_NOTICE_ART"), pbd::game_overlay::rank_badge_directory(), {}, search);
		}
		catch (...)
		{
			// Lettering remains available when a picture reader cannot start.
		}
	}

	void retry(std::chrono::steady_clock::time_point now)
	{
		shared.retry(now);
	}

	std::uint64_t revision() noexcept
	{
		return shared.revision();
	}

	bytes get(u32 id)
	{
		return shared.get(id);
	}

	bytes get(picture id)
	{
		return get(static_cast<u32>(id));
	}

	bytes rank_badge(u32 rank)
	{
		return shared.rank_badge(rank);
	}
} // namespace pbd::notice_art
