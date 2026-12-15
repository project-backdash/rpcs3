#pragma once

#include "Emu/PBD/core/util/pbd_bytes.h"
#include "Emu/PBD/core/util/pbd_json.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include "Emu/PBD/core/game/pbd_game_addresses.h"

// The freeze probe's view of the geometry request manager: a busy count above zero with an empty pending list and the
// worker asleep is a freeze in the present's spin.
namespace pbd::freeze_probe
{
	inline constexpr bool due(bool dumped, bool held, std::uint64_t quiet_from, std::uint64_t now) noexcept
	{
		return !dumped && !held && now > quiet_from && now - quiet_from > 4'000'000'000ull;
	}

	// One record per stall. A stall is the quiet stretch that began at quiet_from; a later boundary or the end of a hold
	// begins the next, so a held game that stalls again late in a long session still records that stall.
	class stall_records
	{
		std::uint64_t recorded_from = 0;
		bool recorded = false;

	public:
		bool take(bool held, std::uint64_t quiet_from, std::uint64_t now) noexcept
		{
			if (!due(recorded && recorded_from == quiet_from, held, quiet_from, now))
				return false;
			recorded = true;
			recorded_from = quiet_from;
			return true;
		}
	};

	inline constexpr std::uint32_t manager_address = game_address::geometry_manager, manager_bytes = 0xa0;
	// Each list block holds two lists, free link nodes and queued nodes. The pending block queues requests for the worker;
	// the request block holds the request pool's free requests. The semaphore id varies with creation order.
	inline constexpr std::uint32_t pending_address = game_address::geometry_pending, request_address = game_address::geometry_requests, list_bytes = 0x34;
	inline constexpr std::uint32_t semaphore_offset = 0x50;
	// The manager's stopping flag, busy count and completed frame, and each list block's two counts.
	inline constexpr std::uint32_t stopping_offset = 4, busy_offset = 8, completed_offset = 0x10;
	inline constexpr std::uint32_t free_links_offset = 0xc, queued_offset = 0x24;
	// The draw request manager has the same shape, but its present-side wait (a drain of its jobs) sleeps on a 64-bit
	// event (draw_event_offset) instead of spinning.
	inline constexpr std::uint32_t draw_address = game_address::draw_manager, draw_bytes = 0xb0, draw_event_offset = 0xa8;

	using manager_image = std::array<std::uint8_t, manager_bytes>;
	using draw_image = std::array<std::uint8_t, draw_bytes>;
	using list_image = std::array<std::uint8_t, list_bytes>;

	struct semaphore_facts
	{
		std::int32_t value = 0; // lv2 value: each sleeping waiter takes it one below zero
		std::uint32_t waiters = 0, first_waiter = 0;
	};

	using pbd::bytes::be32;

	inline void append_hex(std::string& text, const std::uint8_t* bytes, std::size_t count)
	{
		text += pbd::json::lower_hex({bytes, count});
	}

	inline std::string word(std::uint32_t value)
	{
		const std::array<std::uint8_t, 4> bytes{static_cast<std::uint8_t>(value >> 24), static_cast<std::uint8_t>(value >> 16),
			static_cast<std::uint8_t>(value >> 8), static_cast<std::uint8_t>(value)};
		std::string text;
		append_hex(text, bytes.data(), bytes.size());
		return text;
	}

	inline std::string list_text(const char* name, std::uint32_t address, const char* queued, const std::optional<list_image>& list)
	{
		std::string text = std::string("geometry ") + name + " " + word(address) + ": ";
		if (!list)
			return text + "unreadable\n";
		text += "free_links " + std::to_string(be32(list->data() + free_links_offset)) + " " + queued + " " +
		        std::to_string(be32(list->data() + queued_offset)) + " bytes ";
		append_hex(text, list->data(), list->size());
		return text + "\n";
	}

	// The worker's semaphore id, read from the manager; without the manager there is no semaphore to look up.
	inline std::optional<std::uint32_t> semaphore_id(const std::optional<manager_image>& manager)
	{
		if (!manager)
			return std::nullopt;
		return be32(manager->data() + semaphore_offset);
	}

	// Lines for freeze-probe.txt. Each source is absent when it could not be read at once.
	inline std::string geometry_text(const std::optional<manager_image>& manager, const std::optional<list_image>& pending,
		const std::optional<list_image>& requests, const std::optional<semaphore_facts>& semaphore)
	{
		std::string text = "geometry manager " + word(manager_address) + ": ";
		if (manager)
		{
			const auto* bytes = manager->data();
			const std::uint64_t completed = std::uint64_t{be32(bytes + completed_offset)} << 32 | be32(bytes + completed_offset + 4);
			text += "busy " + std::to_string(static_cast<std::int32_t>(be32(bytes + busy_offset))) + " stopping " +
			        std::to_string(be32(bytes + stopping_offset)) +
			        " completed_frame " + std::to_string(completed) + " semaphore " + word(be32(bytes + semaphore_offset)) + " bytes ";
			append_hex(text, bytes, manager->size());
			text += "\n";
		}
		else
			text += "unreadable\n";
		text += list_text("pending", pending_address, "pending", pending);
		text += list_text("requests", request_address, "free_requests", requests);
		const auto id = semaphore_id(manager);
		text += id ? "geometry semaphore " + word(*id) + ": " : std::string("geometry semaphore: ");
		if (semaphore)
			text += "value " + std::to_string(semaphore->value) + " waiters " + std::to_string(semaphore->waiters) + " first_waiter " +
			        word(semaphore->first_waiter) + "\n";
		else
			text += "unreadable\n";
		return text;
	}

	// The drain waits for the event to be zero, so a drain that waits forever shows here as a nonzero event.
	inline std::string draw_text(const std::optional<draw_image>& draw)
	{
		std::string text = "draw manager " + word(draw_address) + ": ";
		if (!draw)
			return text + "unreadable\n";
		const auto* bytes = draw->data();
		const std::uint64_t event = std::uint64_t{be32(bytes + draw_event_offset)} << 32 | be32(bytes + draw_event_offset + 4);
		text += "event " + std::to_string(event) + " bytes ";
		append_hex(text, bytes, draw->size());
		return text + "\n";
	}
} // namespace pbd::freeze_probe
