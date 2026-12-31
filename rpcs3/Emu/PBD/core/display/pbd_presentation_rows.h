#pragma once

#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

// How frames reach the screen and keys reach the game, as rows of game-presentation.jsonl, which the launcher's run
// summary reads.
namespace pbd::presentation
{
	inline constexpr std::string_view file_name = "game-presentation.jsonl";

	// The environment and the path itself can need storage before the first row.
	template <class Folder>
	std::filesystem::path journal_file(Folder folder) noexcept
	{
		std::filesystem::path file;
		try_optional([&]
		{
			const auto root = folder();
			if (!root.empty())
				file = root / file_name;
		});
		return file;
	}

	// Called with the queue locked. A refused launch drops only the pending rows.
	template <class Start>
	void start_writer(bool& writing, std::string& queued, Start start)
	{
		if (writing)
			return;
		writing = true;
		if (!try_optional(start))
		{
			queued.clear();
			writing = false;
		}
	}

	// Drawn in the launcher's window (hosted) or in the game window, through a DXGI flip-model swap chain or Vulkan's own,
	// with the VkPresentModeKHR in use (0 immediate, 1 mailbox, 2 FIFO, 3 FIFO relaxed).
	struct present_path
	{
		bool hosted = false;
		bool flip_model = false;
		std::int32_t present_mode = 0;

		bool operator==(const present_path&) const = default;
	};

	inline std::string present_row(const present_path& path)
	{
		return json::object_writer{}
		    .string("type", "present")
		    .boolean("hosted", path.hosted)
		    .boolean("flip_model", path.flip_model)
		    .integer("present_mode", path.present_mode)
		    .line();
	}

	// Keys came by raw input on a thread of their own (raw) or by the game window's own key messages.
	inline std::string keyboard_row(bool raw)
	{
		return json::object_writer{}.string("type", "keyboard").boolean("raw", raw).line();
	}

	// PBD_TICK_PROBE_OUTPUT, when PBD_TICK_PROBE_PAGES names the page set beside it and both are absolute. The launcher sets
	// them only for Practice, so an online set has no such file.
	inline std::filesystem::path run_folder(const std::filesystem::path& pages, const std::filesystem::path& output)
	{
		return pages.is_absolute() && output.is_absolute() ? output : std::filesystem::path();
	}

	// Turns reports into rows, one per change. Reports come in any order: a present row waits for the first swap chain,
	// since only then is the present mode known, and a report of where the game is drawn before it is only remembered.
	class rows
	{
		present_path m_now;
		bool m_presenting = false;
		std::optional<present_path> m_written;
		std::optional<bool> m_raw;

		std::optional<std::string> present_change()
		{
			if (!m_presenting || m_written == m_now)
				return std::nullopt;
			m_written = m_now;
			return present_row(m_now);
		}

	public:
		std::optional<std::string> hosted(bool value)
		{
			m_now.hosted = value;
			return present_change();
		}

		std::optional<std::string> swapchain(bool flip_model, std::int32_t present_mode)
		{
			m_now.flip_model = flip_model;
			m_now.present_mode = present_mode;
			m_presenting = true;
			return present_change();
		}

		std::optional<std::string> keyboard(bool raw)
		{
			if (m_raw == raw)
				return std::nullopt;
			m_raw = raw;
			return keyboard_row(raw);
		}
	};
} // namespace pbd::presentation
