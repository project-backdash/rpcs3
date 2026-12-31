#include "stdafx.h"
#include "pbd_custom_catalogue_native.h"
#include "pbd_catalogue_profile.h"

#include "Emu/PBD/core/customs/pbd_catalogue_builder.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/emulator/game/pbd_fn_hook.h"
#include "Emu/PBD/emulator/game/pbd_guest_memory.h"
#include "Utilities/File.h"

#include <algorithm>
#include <chrono>
#include <fstream>

LOG_CHANNEL(pbd_catalogue_log, "PBD-CATALOGUE");

namespace pbd::custom_catalogue
{
	namespace
	{
		struct declined
		{
			const char* reason;
		};

		[[noreturn]] void invalid(const char* reason)
		{
			throw declined{reason};
		}

		// The loaded executable stores one big-endian item number per fighter.
		void load_aura_items(const ppu_exec_object& elf, table& rows)
		{
			constexpr std::uint32_t address = game_address::aura_items;
			constexpr std::size_t count = supported_game::character_count, stride = sizeof(std::uint32_t), extent = count * stride;
			constexpr auto digest = code_digest::parse("77c9849e9353b2de111b939048c48057bdd7595f1d9095a267118151470d62a4");
			for (const auto& prog : elf.progs)
			{
				if (prog.p_type != 1u || prog.p_vaddr > address)
					continue;
				const auto offset = address - prog.p_vaddr;
				if (offset > prog.bin.size() || extent > prog.bin.size() - offset)
					continue;
				const std::span<const std::uint8_t> words{prog.bin.data() + offset, extent};
				if (!code_digest::matches(words, digest))
					invalid("executable aura checksum differs");
				for (auto& entry : rows)
				{
					if (entry.fighter >= count)
						invalid("catalogue fighter is out of range");
					const auto item = bytes::be32(words.data() + entry.fighter * stride);
					if (item >= 128)
						invalid("executable aura item is out of range");
					entry.aura_item = static_cast<std::uint8_t>(item);
				}
				return;
			}
			invalid("executable aura table is missing");
		}

		std::array<std::uint8_t, pairs_size> executable_pairs(const ppu_exec_object& elf)
		{
			constexpr std::size_t extent = (row_count - 1) * pairs_stride + pair_size;
			for (const auto& prog : elf.progs)
			{
				if (prog.p_type != 1u || prog.p_vaddr > pairs_address)
					continue;
				const auto offset = pairs_address - prog.p_vaddr;
				if (offset > prog.bin.size() || extent > prog.bin.size() - offset)
					continue;
				std::array<std::uint8_t, pairs_size> pairs{};
				for (std::size_t i = 0; i < row_count; ++i)
					std::copy_n(prog.bin.data() + offset + i * pairs_stride, pair_size, pairs.data() + i * pair_size);
				return pairs;
			}
			invalid("executable row table is missing");
		}

		table verified(const ppu_exec_object& elf, std::span<const std::uint8_t> bytes)
		{
			if (!code_digest::matches(bytes, file_digest))
				invalid("catalogue file checksum differs");
			const auto pairs = executable_pairs(elf);
			if (!code_digest::matches(pairs, pairs_digest))
				invalid("executable row checksums differ");
			auto catalogue = parse(bytes, pairs);
			if (!catalogue)
				invalid("catalogue row data is invalid");
			load_aura_items(elf, *catalogue);
			return *catalogue;
		}

		// The catalogue file, built from the costume pack in the game's memory.
		builder::result read_from_game()
		{
			const auto pack = builder::loaded_pack([](u32 address, std::span<u8> out)
				{
					return pbd::guest_memory::access(address, out.data(), ::size32(out), false);
				});
			const auto file = builder::build(pack);
			if (!file)
				invalid("the game's costume pack is missing or incomplete");
			if (!code_digest::matches(*file, file_digest))
				invalid("the game's costume pack differs from the supported release");
			return *file;
		}
	} // namespace

	void write_at_setup() noexcept
	{
		if (!configuration::current().find_native("PBD_SETUP_CATALOGUE_OUTPUT"))
			return;
		try
		{
			const auto output = configuration::current().path("PBD_SETUP_CATALOGUE_OUTPUT");
			const auto folder = output.parent_path();
			if (!output.is_absolute() || output.filename() != "catalogue.bin" || !env::to_utf8(folder.filename()).starts_with(".vs-looks-") ||
				std::filesystem::canonical(folder) != folder)
				invalid("invalid temporary catalogue directory");
			const auto start = std::chrono::steady_clock::now();
			const auto file = read_from_game();
			fs::file staged(env::to_utf8(output), fs::write_new);
			if (!staged || staged.write_checked(file.data(), file.size()) != file.size())
				invalid("temporary catalogue unavailable");
			const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start);
			pbd_catalogue_log.notice("Verified %u costume rows in %lld us.", row_count, elapsed.count());
		}
		catch (const declined& refusal)
		{
			pbd_catalogue_log.warning("Custom costumes unavailable during setup: %s.", refusal.reason);
		}
		catch (...)
		{
			pbd_catalogue_log.warning("Custom costumes unavailable during setup. Stock play remains available.");
		}
	}

	[[noreturn]] void reject_missing()
	{
		pbd_catalogue_log.error("This operation requires a verified custom costume catalogue.");
		fn_hook::reject_boot_launch("custom_catalogue_rejected", 80, "a verified custom costume catalogue is required");
	}

	void load_at_boot(const ppu_exec_object& elf)
	{
		const auto& config = configuration::current();
		clear();
		if (!config.find_native("PBD_CUSTOM_CATALOGUE"))
			return;
		try
		{
			const auto path = config.path("PBD_CUSTOM_CATALOGUE");
			const auto load = [&]
			{
				std::error_code ec;
				if (!path.is_absolute() || !std::filesystem::is_regular_file(std::filesystem::symlink_status(path, ec)) || ec)
					invalid("catalogue path is not a regular file");
				if (std::filesystem::file_size(path, ec) != file_size || ec)
					invalid("catalogue file size differs");
				builder::result bytes{};
				std::ifstream file(path, std::ios::binary);
				if (!file.read(reinterpret_cast<char*>(bytes.data()), bytes.size()) || file.peek() != std::char_traits<char>::eof())
					invalid("catalogue file could not be read");
				return verified(elf, bytes);
			};
			const auto catalogue = [&]
			{
				try
				{
					return load();
				}
				catch (const declined&)
				{
					// Setup owns its temporary output until checkpoint verification. A ready profile
					// may reuse an older checkpoint indefinitely, so repair it from that checkpoint's memory.
					if (config.find_native("PBD_FIRST_RUN_RUN_ID") || config.find_native("PBD_SETUP_CATALOGUE_OUTPUT") ||
						config.local_path("PBD_CUSTOM_CATALOGUE").empty() ||
						!repair_profile(path, read_from_game))
						throw;
					pbd_catalogue_log.notice("Rebuilt the profile costume catalogue.");
					return load();
				}
			}();
			static const table owned = catalogue;
			install(owned);
		}
		catch (const declined& refusal)
		{
			pbd_catalogue_log.warning("Custom costumes unavailable: %s. Stock play remains available.", refusal.reason);
		}
		catch (...)
		{
			pbd_catalogue_log.warning("Custom costumes unavailable: catalogue could not be opened. Stock play remains available.");
		}
	}
} // namespace pbd::custom_catalogue
