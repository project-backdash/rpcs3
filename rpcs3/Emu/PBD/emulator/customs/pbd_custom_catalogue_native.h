#pragma once

#include "Loader/ELF.h"
#include <string_view>

namespace pbd::custom_catalogue
{
	void load_at_boot(const ppu_exec_object& elf, std::string_view boot);
	void prepare_at_setup(const ppu_exec_object& elf, std::string_view path, bool restored) noexcept;
	[[noreturn]] void reject_missing();
} // namespace pbd::custom_catalogue
