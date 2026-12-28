#include "Emu/PBD/core/session/pbd_freeze_probe.h"

#include "Emu/PBD/core/util/pbd_json.h"

namespace pbd::freeze_probe
{
	namespace
	{
		// The manager's stopping flag, busy count and completed frame, and each list block's two counts.
		constexpr std::uint32_t stopping_offset = 4, busy_offset = 8, completed_offset = 0x10;

		constexpr std::uint32_t free_links_offset = 0xc, queued_offset = 0x24;

		void append_hex(std::string& text, const std::uint8_t* bytes, std::size_t count)
		{
			text += pbd::json::lower_hex({bytes, count});
		}

		std::string list_text(const char* name, std::uint32_t address, const char* queued, const std::optional<list_image>& list)
		{
			std::string text = std::string("geometry ") + name + " " + word(address) + ": ";
			if (!list)
				return text + "unreadable\n";
			text += "free_links " + std::to_string(be32(list->data() + free_links_offset)) + " " + queued + " " +
			        std::to_string(be32(list->data() + queued_offset)) + " bytes ";
			append_hex(text, list->data(), list->size());
			return text + "\n";
		}
	} // namespace

	bool stall_records::take(bool held, std::uint64_t quiet_from, std::uint64_t now) noexcept
	{
		if (!due(recorded && recorded_from == quiet_from, held, quiet_from, now))
			return false;
		recorded = true;
		recorded_from = quiet_from;
		return true;
	}

	std::string word(std::uint32_t value)
	{
		std::array<std::uint8_t, 4> bytes{};
		pbd::bytes::put_be32(bytes.data(), value);
		std::string text;
		append_hex(text, bytes.data(), bytes.size());
		return text;
	}

	std::optional<std::uint32_t> semaphore_id(const std::optional<manager_image>& manager)
	{
		if (!manager)
			return std::nullopt;
		return be32(manager->data() + semaphore_offset);
	}

	std::string geometry_text(const std::optional<manager_image>& manager, const std::optional<list_image>& pending,
		const std::optional<list_image>& requests, const std::optional<semaphore_facts>& semaphore)
	{
		std::string text = "geometry manager " + word(manager_address) + ": ";
		if (manager)
		{
			const auto* bytes = manager->data();
			const std::uint64_t completed = pbd::bytes::be64(bytes + completed_offset);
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

	std::string draw_text(const std::optional<draw_image>& draw)
	{
		std::string text = "draw manager " + word(draw_address) + ": ";
		if (!draw)
			return text + "unreadable\n";
		const auto* bytes = draw->data();
		const std::uint64_t event = pbd::bytes::be64(bytes + draw_event_offset);
		text += "event " + std::to_string(event) + " bytes ";
		append_hex(text, bytes, draw->size());
		return text + "\n";
	}
} // namespace pbd::freeze_probe
