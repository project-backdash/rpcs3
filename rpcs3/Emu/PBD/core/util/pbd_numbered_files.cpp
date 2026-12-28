#include "Emu/PBD/core/util/pbd_numbered_files.h"

#include "Emu/PBD/core/util/pbd_file_host.h"

namespace pbd::numbered_files
{
	void background_reader::run() noexcept
	{
		std::uint64_t completed = 0;
		while (!stopping.load(std::memory_order_acquire))
		{
			const auto next = requested.load(std::memory_order_acquire);
			if (next != completed)
			{
				result<std::string> value;
				try
				{
					value = read(next);
				}
				catch (...)
				{
					value = {{}, "read_failed"};
				}
				if (value.value || (value.error != "unavailable" && value.error != "read_failed"))
					completed = next;
				std::lock_guard lock(mutex);
				serial = next;
				text = std::move(value);
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(8));
		}
	}

	result<std::string> series::read(std::uint64_t serial, std::size_t limit) const
	{
		return pbd::json::read_text(m_folder / (m_name + '-' + std::to_string(serial) + m_extension), limit);
	}

	publication_result series::publish(std::uint64_t serial, const std::string& text) const
	{
		const auto numbered = m_name + '-' + std::to_string(serial);
		// The clock keeps the name apart from what a game that crashed here left behind.
		const auto attempt = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
		return pbd::file_host::publish_once(m_folder / (numbered + m_extension), m_folder / ('.' + numbered + '-' + attempt + ".tmp"), text);
	}

	incoming_series::incoming_series(series files, bool background, std::size_t limit)
		: m_files(std::move(files)), m_limit(limit)
	{
		if (background)
			m_background = std::make_unique<background_reader>([source = m_files, limit](std::uint64_t serial)
				{
					return source.read(serial, limit);
				});
	}

	result<std::string> incoming_series::next(std::chrono::steady_clock::time_point now)
	{
		auto text = m_background ? m_background->poll(m_taken + 1) : m_files.read(m_taken + 1, m_limit);
		if (text.value)
			m_denied.clear();
		else if (text.error == "read_failed" && !m_denied.lasts(now))
			text.error = "unavailable";
		return text;
	}

	outgoing_series::outgoing_series(series files, bool background, std::chrono::milliseconds patience)
		: m_files(std::move(files))
	{
		if (background)
			m_background = std::make_unique<background_writer<queued_files>>([destination = m_files](std::uint64_t serial, const std::string& text)
				{
					return destination.publish(serial, text);
				},
				patience);
	}

	const char* outgoing_series::send(std::string text, std::size_t reserve, std::optional<std::string> stand_in)
	{
		if (m_background)
		{
			if (!m_background->submit(m_sent + 1, std::move(text), reserve, std::move(stand_in)))
				return "event_queue_full";
		}
		else if (const auto result = m_files.publish(m_sent + 1, text); !result.published)
			return result.error;
		++m_sent;
		return nullptr;
	}
} // namespace pbd::numbered_files
