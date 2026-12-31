// Modified by Project Backdash, 2026-12-10 to 2026-12-28.
#pragma once

#include "util/endian.hpp"
#include "util/serialization_ext.hpp"
#include "hle_locks.hpp"

#include <map>
#include <mutex>
#include <thread>
#include <string>
#include <vector>

struct version_entry
{
	u16 type;
	u16 version;

	ENABLE_BITWISE_SERIALIZATION;
};

struct savestate_header
{
	ENABLE_BITWISE_SERIALIZATION;

	nse_t<u64, 1> magic;
	bool LE_format;
	bool state_inspection_support;
	nse_t<u64, 1> offset;
	b8 flag_versions_is_following_data;
};

bool valid_savestate_game_directory(const std::string& name);
std::string used_savestate_path(const std::string& path);
std::shared_ptr<utils::serial> make_savestate_reader(const std::string& path);
std::shared_ptr<utils::serial> make_savestate_reader(const std::string& path, fs::file&& save);
bool load_and_check_reserved(utils::serial& ar, usz size);
bool is_savestate_version_compatible(const std::vector<version_entry>& data, bool is_boot_check);
std::vector<version_entry> get_savestate_versioning_data(fs::file&& file, std::string_view filepath);
bool is_savestate_compatible(fs::file&& file, std::string_view filepath);
bool is_savestate_compatible(const std::string& filepath);
std::vector<version_entry> read_used_savestate_versions();
std::string get_savestate_file(std::string_view title_id, std::string_view boot_path, s64 rel_id, u64 aggregate_file_size = umax);
bool boot_current_game_savestate(bool testing, u32 index);
void clean_savestates(std::string_view title_id, std::string_view boot_path, usz max_files, usz max_files_size);

// Ordinary saves for an ELF use the boot filename as their directory until cleanup is complete.
inline void finish_savestate(std::string& boot, const std::string& saved, bool suspend, bool ordinary, auto cleanup)
{
	if (ordinary)
		cleanup(boot);
	if (!suspend)
		boot = saved;
}
