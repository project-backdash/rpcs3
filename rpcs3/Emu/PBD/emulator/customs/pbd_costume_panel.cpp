#include "Emu/PBD/emulator/customs/pbd_costume_panel.h"

#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/emulator/customs/pbd_custom_photo.h"

#include <array>

namespace pbd::costume_panel
{
	std::string_view fighter_name(u32 row)
	{
		constexpr std::array<std::string_view, supported_game::character_count> names{
			"Paul Phoenix", "Marshall Law", "Lei Wulong", "King", "Yoshimitsu", "Nina Williams", "Hwoarang",
			"Ling Xiaoyu", "Christie Monteiro", "Jin Kazama", "Julia Chang", "Kuma", "Bryan Fury", "Heihachi Mishima",
			"Kazuya Mishima", "Lee Chaolan", "Steve Fox", "Craig Marduk", "Mokujin", "JACK-5", "Roger Jr.",
			"Anna Williams", "Wang Jinrei", "Ganryu", "Asuka Kazama", "Bruce Irvin", "Baek Doo San", "Devil Jin",
			"Raven", "Feng Wei", "Armor King", "Lili", "Sergei Dragunov", "Eddy Gordo", "Jinpachi Mishima"};
		const auto* entry = custom_look::catalogue_row(row);
		return row == 31 ? "Panda" : entry && entry->fighter < names.size() ? names[entry->fighter] :
		                                                                      "";
	}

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
					card.picture = label.picture;
				}
	}

	namespace detail
	{
		void picture_cache::decorate(snapshot& value, const std::filesystem::path& file)
		{
			if (!file.is_absolute() || file.filename() != "picture-looks.json")
				return;
			std::vector<custom_wire::drawn> keys;
			for (const auto& card : value.cards)
				keys.push_back({card.slot ? *card.slot + 1 : 0, custom_wire::pack(card.look)});
			const auto saved = custom_photo::published_pictures.load(std::memory_order_acquire);
			// Reload on opening, identity changes or atomic publication, keeping disk reads out of ordinary pad samples.
			if (file != index || generation != value.generation || saved != revision || keys != identities || (value.open && !open))
			{
				custom_files::read_card_pictures(file, value.cards);
				pictures.clear();
				for (const auto& card : value.cards)
					pictures.push_back(card.picture);
				index = file;
				generation = value.generation;
				revision = saved;
				identities = std::move(keys);
			}
			else
				for (std::size_t i = 0; i < value.cards.size(); ++i)
					value.cards[i].picture = pictures[i];
			open = value.open;
		}
	} // namespace detail

	void publish(snapshot value)
	{
		std::lock_guard lock(detail::mutex);
		detail::local_pictures.decorate(value, configuration::current().path("PBD_CUSTOM_PICTURES"));
		if (value == detail::current)
			return;
		detail::current = std::move(value);
		detail::serial.fetch_add(1, std::memory_order_release);
	}

	snapshot load()
	{
		std::lock_guard lock(detail::mutex);
		return detail::current;
	}

	u64 revision()
	{
		return detail::serial.load(std::memory_order_acquire);
	}
} // namespace pbd::costume_panel
