#pragma once

#include "Emu/PBD/core/util/pbd_bytes.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>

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
		bool take(bool held, std::uint64_t quiet_from, std::uint64_t now) noexcept;
	};

	inline constexpr std::uint32_t manager_address = game_address::geometry_manager, manager_bytes = 0xa0;
	// Each list block holds two lists, free link nodes and queued nodes. The pending block queues requests for the worker;
	// the request block holds the request pool's free requests. The semaphore id varies with creation order.
	inline constexpr std::uint32_t pending_address = game_address::geometry_pending, request_address = game_address::geometry_requests, list_bytes = 0x34;
	inline constexpr std::uint32_t semaphore_offset = 0x50;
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

	std::string word(std::uint32_t value);

	// The worker's semaphore id, read from the manager; without the manager there is no semaphore to look up.
	std::optional<std::uint32_t> semaphore_id(const std::optional<manager_image>& manager);

	// Lines for freeze-probe.txt. Each source is absent when it could not be read at once.
	std::string geometry_text(const std::optional<manager_image>& manager, const std::optional<list_image>& pending,
		const std::optional<list_image>& requests, const std::optional<semaphore_facts>& semaphore);

	// The drain waits for the event to be zero, so a drain that waits forever shows here as a nonzero event.
	std::string draw_text(const std::optional<draw_image>& draw);
} // namespace pbd::freeze_probe
