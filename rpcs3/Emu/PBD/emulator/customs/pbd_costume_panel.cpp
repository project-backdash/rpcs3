#include "Emu/PBD/emulator/customs/pbd_costume_panel.h"

#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/emulator/customs/pbd_custom_photo.h"

#include "Emu/PBD/core/util/pbd_exception_text.h"

#include <algorithm>
#include <condition_variable>
#include <thread>

namespace pbd::costume_panel
{
	std::string label(const costume_select::card& card)
	{
		const auto* row = custom_look::catalogue_row(card.look.row);
		const u32 number = card.slot ? *card.slot + 1 : row ? row->costume + 1 :
		                                                      1;
		if (!card.display_name.empty())
			return card.display_name;
		return std::string(card.slot ? "CUSTOM " : "DEFAULT ") + (number < 10 ? "0" : "") + std::to_string(number);
	}

	snapshot compose(u64 generation, u32 side, const costume_select::row& menu)
	{
		return {generation, side < 2 && !menu.choices().empty(), menu.open(), side, menu.focus(), menu.choices()};
	}

	void add_labels(snapshot& view, const std::vector<custom_files::label>& labels)
	{
		for (auto& card : view.cards)
			for (const auto& label : labels)
				if (label.row == card.look.row && label.slot == (card.slot ? *card.slot + 1 : 0))
				{
					card.display_name = label.name;
					card.picture_path = label.picture_path;
				}
	}

	namespace detail
	{
		struct picture_cache::state
		{
			std::mutex mutex;
			std::condition_variable changed;
			snapshot current;
			cards pictures;
			std::filesystem::path index;
			u64 saved = 0, requested = 0, finished = 0;
			bool stopping = false, started = false, reading = false;
			reader read;
			std::atomic<u64> serial{0};

			void run();
		};

		picture_cache::picture_cache(reader source) : data(std::make_shared<state>())
		{
			data->read = std::move(source);
		}

		picture_cache::~picture_cache()
		{
			// A blocked file read owns the row and the signal until it returns.
			std::lock_guard lock(data->mutex);
			data->stopping = true;
			data->changed.notify_all();
		}

		u64 picture_cache::revision() const
		{
			return data->serial.load(std::memory_order_acquire);
		}

		void picture_cache::state::run()
		{
			std::unique_lock lock(mutex);
			for (;;)
			{
				changed.wait(lock, [this]
					{
						return stopping || finished != requested;
					});
				if (stopping)
					return;
				const auto ticket = requested;
				try
				{
					auto row = current.cards;
					const auto file = index;
					reading = true;
					changed.notify_all();
					lock.unlock();
					read(file, row);
					lock.lock();
					if (ticket == requested && std::equal(row.begin(), row.end(), current.cards.begin(), current.cards.end(),
												   [](const auto& a, const auto& b)
												   {
													   return a.look == b.look && a.slot == b.slot && a.picture_path == b.picture_path;
												   }))
					{
						pictures = std::move(row);
						serial.fetch_add(1, std::memory_order_release);
					}
				}
				catch (...)
				{
					// The cards and their controls still work without portraits.
					if (!lock.owns_lock())
						lock.lock();
				}
				reading = false;
				if (ticket == requested)
					finished = ticket;
				changed.notify_all();
			}
		}

		void picture_cache::publish(snapshot value, const std::filesystem::path& file, const cards* borrowed)
		{
			const auto published = custom_photo::published_pictures.load(std::memory_order_acquire);
			std::lock_guard lock(data->mutex);
			const auto& current = data->current;
			const bool different = file != data->index || value.generation != current.generation ||
			                       (borrowed ? *borrowed : value.cards) != current.cards;
			if (!different && data->saved == published && value.visible == current.visible && value.open == current.open &&
				value.side == current.side && value.focus == current.focus)
				return;
			if (borrowed)
				value.cards = *borrowed;
			const bool reload = different || data->saved != published || (value.open && !data->current.open);
			if (different)
				data->pictures.clear();
			data->current = std::move(value);
			data->serial.fetch_add(1, std::memory_order_release);
			if (!reload)
				return;

			data->saved = published;
			data->index = file;
			++data->requested;
			if (data->current.cards.empty() || (data->index.empty() && std::none_of(data->current.cards.begin(), data->current.cards.end(),
																		   [](const auto& card)
																		   {
																			   return card.picture_path != nullptr;
																		   })))
			{
				data->finished = data->requested;
				return;
			}
			if (!data->started)
			{
				try
				{
					std::thread(&state::run, data).detach();
					data->started = true;
				}
				catch (...)
				{
					data->finished = data->requested;
					return;
				}
			}
			data->changed.notify_all();
		}

		snapshot picture_cache::load()
		{
			std::lock_guard lock(data->mutex);
			auto view = data->current;
			for (std::size_t i = 0; i < data->pictures.size(); ++i)
				view.cards[i].picture = data->pictures[i].picture;
			return view;
		}

		bool picture_cache::wait_for_read()
		{
			std::unique_lock lock(data->mutex);
			data->changed.wait(lock, [this]
				{
					return data->reading || data->finished == data->requested;
				});
			return data->reading;
		}

		void picture_cache::wait()
		{
			std::unique_lock lock(data->mutex);
			data->changed.wait(lock, [this]
				{
					return data->finished == data->requested;
				});
		}

		picture_cache& panel()
		{
			static picture_cache value;
			return value;
		}
	} // namespace detail

	void publish_row(u64 generation, u32 side, const costume_select::row& menu) noexcept
	{
		pbd::try_optional([&]
			{
				detail::panel().publish({generation, side < 2 && !menu.choices().empty(), menu.open(), side, menu.focus(), {}},
					configuration::current().path("PBD_CUSTOM_PICTURES"), &menu.choices());
			});
	}

	void publish(snapshot value)
	{
		detail::panel().publish(std::move(value), configuration::current().path("PBD_CUSTOM_PICTURES"));
	}

	snapshot load()
	{
		return detail::panel().load();
	}

	u64 revision()
	{
		return detail::panel().revision();
	}
} // namespace pbd::costume_panel
