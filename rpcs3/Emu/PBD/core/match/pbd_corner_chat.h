#pragma once

#include "Emu/PBD/core/match/pbd_player_name.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"

#include <array>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Chat is a separate host drawing surface. It never owns a pad, parks a guest thread or changes a game clock.
namespace pbd::corner_chat
{
	using u64 = std::uint64_t;
	inline constexpr std::size_t max_lines = 5, max_seen = 256, max_batch = 20;
	// A message's fields in bytes, and the characters of its text that the corner shows.
	inline constexpr std::size_t max_id_bytes = 64, max_author_bytes = pbd::player_name::max_bytes, max_text_bytes = 1120, shown_characters = 120;
	inline constexpr u64 hold_ms = 8000, fade_ms = 2000;
	struct message
	{
		std::string id, author, text;
	};
	// text is the whole line ("author: message"); author and body are its parts, so the overlay can colour the name.
	struct line
	{
		std::string text;
		float opacity = 0;
		std::string author, body;
	};
	struct snapshot
	{
		u64 generation = 0, revision = 0;
		std::size_t count = 0;
		std::array<line, max_lines> lines{};
	};

	// Count complete Unicode scalars so a long message cannot split a UTF-8 codepoint or grow the corner into a menu.
	bool display_text(std::string_view value, std::string& out, std::size_t limit);

	// Whether the corner can show this message: its id, name and text are within their limits and hold only text.
	std::optional<message> displayable(const message& item);

	// The messages of a launcher's "additions" list that the corner can show; `left_out` says that it held another one. None
	// for a value that is no such list. A message may come without its author or text.
	std::optional<std::vector<message>> read_additions(const pbd::json::json_value* list, bool& left_out);

	class state
	{
		struct stored
		{
			std::string text;
			u64 received = 0;
			std::string author, body;
		};
		u64 epoch = 0;
		u64 revision = 0;
		bool visible = false;
		std::deque<std::string> seen;
		std::deque<stored> lines;

	public:
		void clear();
		bool apply(u64 generation, bool show, const std::vector<message>& additions, u64 now);
		snapshot load(u64 now) const;
	};

	inline std::mutex surface_mutex;
	inline state surface;
	bool publish(u64 generation, bool visible, const std::vector<message>& additions);
	snapshot load();
	// The callback runs under the surface lock and must not reenter publication.
	// Keep hide publication ordered against compilation: after a hide is acknowledged, an older copied surface cannot compile.
	template <typename Compile>
	inline auto compile_if_current(const snapshot& expected, Compile&& compile) -> decltype(compile())
	{
		std::lock_guard lock(surface_mutex);
		const auto current = surface.load(steady_ms());
		if (!current.count || current.generation != expected.generation || current.revision != expected.revision)
			return {};
		return compile();
	}
	void clear();
	inline bool requested() noexcept
	{
		return pbd::session_mode::lobby_set();
	}
} // namespace pbd::corner_chat
