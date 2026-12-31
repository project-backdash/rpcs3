#pragma once

// Named recording positions share the autosave input-sequence format. The catalog is read at launch; menu operations use
// these host copies and the store's background writer, never filesystem reads or waits on an emulation boundary.

#include "Emu/PBD/core/practice/pbd_practice_store.h"

namespace pbd::practice_store
{
	inline constexpr u32 recording_set_count = 10;
	inline constexpr std::size_t max_set_name_bytes = 32;
	inline constexpr std::size_t max_set_bytes = 65536;

	struct set_content
	{
		recordings actions;
		defense_rows playback;
		bool operator==(const set_content&) const = default;
	};
	struct recording_set
	{
		set_content content;
		std::string saved_at;
		std::string name;
	};
	bool valid_set_name(std::string_view text);
	std::string set_name(const recording_set* value, u32 position);
	bool valid_set_position(u32 character, u32 position);
	std::filesystem::path set_path(const std::filesystem::path& root, u32 character, u32 position);
	u32 action_count(const set_content& value);
	// A UTC time to the second or the millisecond, such as 2000-01-02T03:04:05Z or 2000-01-02T03:04:05.006Z.
	bool valid_saved_at(std::string_view text);
	std::string serialize_set(const recording_set& value);
	pbd::json::result<recording_set> parse_set(std::string_view text, u32 character);
	bool valid_content(const set_content& value);
	loaded<recording_set> load_set(const std::filesystem::path& root, u32 character, u32 position, const aside_function& aside = set_aside);

	class recording_sets
	{
	public:
		std::vector<refused_file> refused;

		void read(const std::filesystem::path& root, const aside_function& aside = set_aside);
		const recording_set* find(u32 character, u32 position) const;
		bool pending(u32 character) const;
		bool changed(const set_content& live) const;
		void begin_character(const set_content& live);
		std::optional<set_content> select(u32 character, u32 position);
		bool submit(writer& files, const std::filesystem::path& root, u32 position, set_content content, std::string saved_at, std::string name = {});
		struct completion
		{
			u32 character, position;
			bool saved;
		};
		std::vector<completion> poll();
		bool take_failure(u32 character) noexcept
		{
			if (character >= m_failed.size() || !m_failed[character])
				return false;
			m_failed[character] = false;
			return true;
		}

	private:
		struct checkpoint
		{
			set_content content;
			bool saved;
		};
		struct save
		{
			u32 position;
			recording_set value;
			std::future<bool> done;
		};
		std::map<std::pair<u32, u32>, recording_set> m_saved;
		std::map<u32, checkpoint> m_kept;
		std::vector<save> m_pending;
		std::array<bool, character_count> m_failed{};
	};
} // namespace pbd::practice_store
