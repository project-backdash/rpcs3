#include "Emu/PBD/core/input/pbd_controller_settings.h"

#include <algorithm>

namespace pbd::controllers::settings
{
	namespace
	{
		std::uint16_t attack_mask(std::string_view assignment)
		{
			constexpr std::array<std::uint16_t, 4> bits{pad_bits::square, pad_bits::triangle, pad_bits::cross, pad_bits::circle};
			std::uint16_t result = 0;
			for (const char c : assignment)
				if (c >= '1' && c <= '4')
					result |= bits[static_cast<unsigned>(c - '1')];
			return result;
		}

		void apply_mapping(const values& value)
		{
			std::uint64_t packed = 0;
			for (unsigned i = 0; i < value.mapping.size(); ++i)
				packed |= static_cast<std::uint64_t>(attack_mask(value.mapping[i]) >> 4) << (4 * i);
			detail::shared.attack_masks.store(packed, std::memory_order_release);
			detail::shared.mapping_changed.store(true, std::memory_order_release);
		}
	} // namespace

	const layout& layouts::for_player(std::string_view id, unsigned player) const
	{
		if (const auto own = saved.find(id); own != saved.end())
			return own->second;
		static const layout defaults = values{}.mapping;
		return player == 0 ? first : defaults;
	}

	snapshot layouts::presentation(std::string_view selected, std::vector<device> devices, std::string_view player1) const
	{
		values current;
		current.device = selected;
		current.mapping = for_player(selected, selected == player1 ? 0 : 1);
		for (auto& entry : devices)
		{
			entry.mapped = true;
			entry.mapping = for_player(entry.id, entry.id == player1 ? 0 : 1);
			entry.first_default = saved.contains(entry.id) ? std::nullopt : std::optional{first};
		}
		return {true, std::move(current), std::move(devices)};
	}

	std::atomic<std::uint16_t>& menu_word() noexcept
	{
		return detail::shared.menu_word;
	}

	std::atomic<std::uint16_t>& dpad_word() noexcept
	{
		return detail::shared.dpad_word;
	}

	std::atomic<bool>& active() noexcept
	{
		return detail::shared.active;
	}

	std::atomic<bool>& mapping_changed() noexcept
	{
		return detail::shared.mapping_changed;
	}

	std::atomic<std::uint64_t>& attack_masks() noexcept
	{
		return detail::shared.attack_masks;
	}

	std::uint16_t slot_attacks(std::uint64_t packed, unsigned slot) noexcept
	{
		return static_cast<std::uint16_t>(((packed >> (4 * slot)) & 0xf) << 4);
	}

	snapshot read()
	{
		std::lock_guard lock(detail::shared.mutex);
		return detail::shared.current;
	}

	std::uint16_t clicks_with_actions(std::uint64_t packed) noexcept
	{
		std::uint16_t result = 0;
		for (unsigned i = 0; i < slot_bits.size(); ++i)
			if ((slot_bits[i] & stick_clicks) && slot_attacks(packed, i))
				result |= slot_bits[i];
		return result;
	}

	std::uint16_t clicks_with_actions() noexcept
	{
		return detail::shared.mapping_changed.load(std::memory_order_acquire) ?
		           clicks_with_actions(detail::shared.attack_masks.load(std::memory_order_acquire)) :
		           0;
	}

	std::uint16_t remap_attacks(std::uint16_t raw)
	{
		if (!detail::shared.mapping_changed.load(std::memory_order_acquire))
			return raw;
		const auto packed = detail::shared.attack_masks.load(std::memory_order_acquire);
		std::uint16_t result = static_cast<std::uint16_t>(raw & pad_bits::digital1 & ~clicks_with_actions(packed));
		for (unsigned i = 0; i < slot_bits.size(); ++i)
			if (raw & slot_bits[i])
				result |= slot_attacks(packed, i);
		return result;
	}

	layout seated_layout(std::string_view id, unsigned side)
	{
		std::lock_guard lock(detail::shared.mutex);
		for (const auto& entry : detail::shared.current.devices)
			if (entry.id == id && entry.mapped)
				return entry.seated(side);
		return values{}.mapping;
	}

	std::uint64_t current_revision()
	{
		std::lock_guard lock(detail::shared.mutex);
		return detail::shared.revision;
	}

	// An edited controller shows its new layout at once; the backend may publish its own list a moment later.
	void show_edit(std::vector<device>& devices, const values& edit)
	{
		for (auto& entry : devices)
			if (entry.id == edit.device && entry.mapped)
			{
				entry.mapping = edit.mapping;
				entry.first_default.reset();
			}
	}

	void publish(values value, std::vector<device> devices, std::uint64_t seen)
	{
		std::lock_guard lock(detail::shared.mutex);
		// A poll that predates the menu's latest change cannot replace it.
		if (detail::shared.revision == seen)
		{
			apply_mapping(value);
			detail::shared.current.current = std::move(value);
		}
		for (const auto& pending : detail::shared.requested)
			if (pending.revision > seen)
				show_edit(devices, pending.value);
		detail::shared.current.available = true;
		detail::shared.current.devices = std::move(devices);
	}

	bool submit(const values& value)
	{
		for (const auto& assignment : value.mapping)
			if (std::find(assignments.begin(), assignments.end(), assignment) == assignments.end())
				return false;
		std::lock_guard lock(detail::shared.mutex);
		if (!detail::shared.current.available || std::none_of(detail::shared.current.devices.begin(), detail::shared.current.devices.end(), [&](const auto& d)
													 {
														 return d.id == value.device;
													 }))
			return false;
		// Keep only each device's latest layout, in submission order for the single-controller menu.
		std::erase_if(detail::shared.requested, [&](const auto& pending)
			{
				return pending.value.device == value.device;
			});
		detail::shared.requested.push_back({value, ++detail::shared.revision});
		detail::shared.current.current = value;
		show_edit(detail::shared.current.devices, value);
		apply_mapping(value);
		return true;
	}

	std::vector<values> take(std::uint64_t& seen)
	{
		std::lock_guard lock(detail::shared.mutex);
		std::vector<values> result;
		for (auto& pending : detail::shared.requested)
			if (pending.revision > seen)
				result.push_back(std::move(pending.value));
		detail::shared.requested.clear();
		seen = detail::shared.revision;
		return result;
	}
} // namespace pbd::controllers::settings
