#pragma once

#include "Emu/PBD/core/input/pbd_controller_mapper.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"

#include <atomic>
#include <map>
#include <mutex>
#include <optional>
#include <vector>

namespace pbd::controllers::settings
{
	// The buttons an action can be given to, by their names in the file PBD_CONTROLLER_CONFIG names: the face buttons, the
	// shoulders, then the two stick clicks, which are off unless the player gives them an action.
	inline constexpr std::array<std::string_view, 10> button_slots{"square", "triangle", "cross", "circle", "l1", "r1", "l2", "r2", "l3", "r3"};
	// Each slot's bit in the controller word.
	inline constexpr std::array<std::uint16_t, 10> slot_bits{pad_bits::square, pad_bits::triangle, pad_bits::cross, pad_bits::circle,
		pad_bits::l1, pad_bits::r1, pad_bits::l2, pad_bits::r2, pad_bits::l3, pad_bits::r3};
	inline constexpr std::uint16_t stick_clicks = pad_bits::l3 | pad_bits::r3;
	inline constexpr std::array<std::string_view, 16> assignments{"off", "1", "2", "3", "4", "1+2", "3+4", "1+3", "2+4", "1+4", "2+3",
		"1+2+3", "1+2+4", "1+3+4", "2+3+4", "1+2+3+4"};
	using layout = std::array<std::string, button_slots.size()>;
	struct values
	{
		std::string device;
		layout mapping{"1", "2", "3", "4", "off", "off", "off", "off", "off", "off"};
		bool operator==(const values&) const = default;
	};
	struct device
	{
		std::string id, label;
		// Offline play keeps a layout per controller: the Controls page shows this one when it switches to
		// the controller. Without it (`mapped` false) the page keeps the layout it shows.
		bool mapped = false;
		std::array<std::string, button_slots.size()> mapping{};
		// An unedited pad can take either seat before the next device list arrives.
		std::optional<layout> first_default{};
		layout seated(unsigned side) const
		{
			if (!first_default)
				return mapping;
			return side ? values{}.mapping : *first_default;
		}
		bool operator==(const device&) const = default;
	};
	constexpr bool publish_due(bool seats_changed, std::uint64_t now, std::uint64_t last)
	{
		return seats_changed || now - last >= 250000;
	}

	struct snapshot
	{
		bool available = false;
		values current;
		std::vector<device> devices;
	};

	// Offline edits belong to a device. Before its first edit, Player 1 uses the launcher's layout and Player 2 the default.
	struct layouts
	{
		layout first = values{}.mapping;
		std::map<std::string, layout, std::less<>> saved;

		const layout& for_player(std::string_view id, unsigned player) const;
		snapshot presentation(std::string_view selected, std::vector<device> devices, std::string_view player1) const;
	};
	// The controller backend publishes devices and menu buttons from its polling thread; the settings menu on the Qt main
	// thread submits layouts; Practice and a taken fighter read the attack masks at the game's pad reads.
	struct exchange
	{
		std::mutex mutex;
		snapshot current;
		struct change
		{
			values value;
			std::uint64_t revision;
		};
		std::vector<change> requested;
		std::uint64_t revision = 0;
		std::atomic<std::uint16_t> menu_word{0};
		// The same controllers' word before the left stick joins the directions, published whole once both are read: the HUD
		// button of replays and spectating is D-pad Up alone, never the stick.
		std::atomic<std::uint16_t> dpad_word{0};
		std::atomic<bool> active{false}, mapping_changed{false};
		// Each slot's attacks in four bits (attack_mask >> 4), slot i at bit 4 * i, so all ten fit one atomic word.
		std::atomic<std::uint64_t> attack_masks{0};
	};
	namespace detail
	{
		inline exchange shared;
	}

	std::atomic<std::uint16_t>& menu_word() noexcept;
	// The first report may be cached across polls. The second is sampled afresh only with a second port.
	struct menu_sample
	{
		std::uint16_t first = 0, second = 0;

		void publish() noexcept
		{
			menu_word().store(first | second, std::memory_order_release);
			second = 0;
		}
	};

	std::atomic<std::uint16_t>& dpad_word() noexcept;
	std::atomic<bool>& active() noexcept;
	std::atomic<bool>& mapping_changed() noexcept;
	std::atomic<std::uint64_t>& attack_masks() noexcept;

	// Slot `slot`'s attack bits in a packed attack_masks value.
	std::uint16_t slot_attacks(std::uint64_t packed, unsigned slot) noexcept;
	snapshot read();
	layout seated_layout(std::string_view id, unsigned side);
	// The stick clicks in `packed` that have an action: in a fight such a click is its action's attacks, not a click.
	std::uint16_t clicks_with_actions(std::uint64_t packed) noexcept;
	// The same for the live mapping; none before the controller's first poll.
	std::uint16_t clicks_with_actions() noexcept;
	// A taken fighter's word (a replay's Take Control): each slot's attacks in place of the slot, and a stick click with an action
	// is that action alone. Directions, Start, Select and a stick click with none stay as they are.
	std::uint16_t remap_attacks(std::uint16_t raw);
	std::uint64_t current_revision();
	void publish(values value, std::vector<device> devices, std::uint64_t seen = 0);
	void show_edit(std::vector<device>& devices, const values& edit);
	bool submit(const values& value);
	std::vector<values> take(std::uint64_t& seen);
} // namespace pbd::controllers::settings
