#pragma once

#include "pbd_custom_catalogue_format.h"

#include <algorithm>
#include <bit>
#include <string_view>

namespace pbd::custom_catalogue::builder
{
	using byte = std::uint8_t;
	using word = std::uint32_t;
	using view = std::span<const byte>;
	using result = std::array<byte, file_size>;

	inline bool requested(std::string_view target, std::string_view kind, std::string_view run,
		bool verification, bool output, bool restored) noexcept
	{
		return target == "vs" && kind == "vs" && !run.empty() && verification && output && !restored;
	}

	struct resource
	{
		std::uint64_t offset;
		word stored, expanded, initial;
	};

	inline std::optional<resource> member(view descriptor, std::uint64_t archive_size) noexcept
	{
		if (descriptor.size() != 28)
			return {};
		const auto field = [&](std::size_t i) { return read_word<word>(descriptor.data() + i * 4); };
		const resource entry{std::uint64_t{field(0)} * 2048, field(1), field(2), field(5)};
		if (!entry.stored || !entry.expanded || entry.offset > archive_size || entry.stored > archive_size - entry.offset)
			return {};
		return entry;
	}

	// The reader constructs its header word with lis and ori on the same register.
	inline std::optional<word> header_pattern(word high, word low) noexcept
	{
		const word reg = (high >> 21) & 31;
		if ((high >> 26) != 15 || ((high >> 16) & 31) || (low >> 26) != 24 ||
			((low >> 21) & 31) != reg || ((low >> 16) & 31) != reg)
			return {};
		return (high << 16) | (low & 0xffff);
	}

	inline void transform(std::span<byte> data, word initial) noexcept
	{
		word current = initial;
		for (std::size_t i = 0; i < data.size(); ++i)
		{
			if (i % 2048 == 0)
				current = initial;
			else if (i % 4 == 0)
				current = current * 5 + 3;
			data[i] ^= static_cast<byte>(current >> (8 * (i % 4)));
		}
	}

	struct malformed {};

	inline view slice(view data, std::size_t offset, std::size_t size)
	{
		if (offset > data.size() || size > data.size() - offset)
			throw malformed{};
		return data.subspan(offset, size);
	}

	inline word little(view data, std::size_t at)
	{
		const auto bytes = slice(data, at, 4);
		return word{bytes[0]} | (word{bytes[1]} << 8) | (word{bytes[2]} << 16) | (word{bytes[3]} << 24);
	}

	// Offsets are relative to the enclosing container. Only entry headers use
	// the reader's big-endian pattern. Payloads stay in their original span.
	template <typename Visitor>
	void entries(view data, word pattern, Visitor visit)
	{
		if (data.size() < 16 || data[0] != 'P' || data[1] != 'A' || data[2] != 'C' || data[3] != 1)
			throw malformed{};
		const auto header = slice(data, 0, little(data, 8));
		const auto count = little(data, 12);
		if (header.size() < 16 || count > (header.size() - 16) / 12)
			throw malformed{};
		auto unmask = [pattern](view input, std::size_t at)
		{
			return static_cast<byte>(input[at] ^ (pattern >> (24 - 8 * (at % 4))));
		};
		std::size_t at = 16;
		for (word i = 0; i < count; ++i)
		{
			std::array<byte, 4> length{};
			const auto size_field = slice(header, at, length.size());
			for (std::size_t j = 0; j < length.size(); ++j)
				length[j] = unmask(size_field, j);
			const auto entry = slice(header, at + 4, little(length, 0));
			if (entry.size() < 8 || entry.size() > 264)
				throw malformed{};
			at += 4 + entry.size();
			std::array<char, 256> name{};
			std::size_t used = 0;
			for (; used < entry.size() - 8; ++used)
			{
				const auto ch = unmask(entry, used);
				if (!ch)
					break;
				if (ch >= 128)
					throw malformed{};
				name[used] = static_cast<char>(ch);
			}
			std::array<byte, 8> extent{};
			for (std::size_t j = 0; j < extent.size(); ++j)
				extent[j] = unmask(entry, entry.size() - 8 + j);
			const auto offset = little(extent, 0), size = little(extent, 4);
			if (size && offset < header.size())
				throw malformed{};
			visit(std::string_view(name.data(), used), slice(data, offset, size));
		}
	}

	inline void colours(view data, byte* out)
	{
		if (data.empty())
			return;
		if (data[0] != 3)
			throw malformed{};
		std::size_t at = 4;
		for (unsigned i = 0; i < 3; ++i)
		{
			const word count = little(data, at + 4);
			if (!count || count > 32)
				throw malformed{};
			out[i] = static_cast<byte>(count);
			at += 8 + 36 * count;
		}
		if (at != data.size())
			throw malformed{};
	}

	inline void collect(view data, word pattern, byte* out)
	{
		std::array<bool, 128> seen{};
		bool listed = false;
		entries(data, pattern, [&](std::string_view name, view body)
		{
			if (name.ends_with("_col.sel"))
			{
				if (listed)
					throw malformed{};
				colours(body, out + 64);
				listed = true;
			}
			if (!name.ends_with("_parts.pac") || body.empty())
				return;
			entries(body, pattern, [&](std::string_view folder, view group)
			{
				if (group.empty())
					return;
				entries(group, pattern, [&](std::string_view leaf, view record)
				{
					if (!leaf.ends_with(".iif"))
						return;
					constexpr std::string_view folders[]{"heads.pac", "faces.pac", "uppers.pac", "lowers.pac"};
					constexpr std::string_view signature{"PANTERA\0", 8};
					if (record.size() < 0x98 || !std::equal(signature.begin(), signature.end(), record.begin()))
						throw malformed{};
					const word id = little(record, 8), bit = little(record, 12), costumes = little(record, 16);
					if (!id || id >= seen.size() || seen[id] || !std::has_single_bit(bit) || bit > 8 ||
						!costumes || costumes >= 8 || record.size() != 0x98u + 4u * static_cast<word>(std::popcount(costumes)))
						throw malformed{};
					const auto part = static_cast<word>(std::countr_zero(bit));
					if (folder.substr(folder.rfind('_') + 1) != folders[part])
						throw malformed{};
					seen[id] = true;
					// The file holds two big-endian 64-bit words per part.
					out[16 * part + 8 * (id / 64) + 7 - (id % 64) / 8] |= static_cast<byte>(1u << (id % 8));
				});
			});
		});
		if (!listed || (!out[64] && std::find(seen.begin(), seen.end(), true) != seen.end()))
			throw malformed{};
	}

	inline std::optional<result> build(view packed, word pattern) noexcept
	{
		try
		{
			if (little(packed, 0) != row_count)
				return {};
			result file{};
			std::copy(magic.begin(), magic.end(), file.begin());
			code_digest::put_big_endian(file.data() + magic.size(), row_count);
			for (std::size_t i = 0; i < row_count; ++i)
			{
				const auto offset = little(packed, 4 + 8 * i), size = little(packed, 8 + 8 * i);
				if (offset < 4 + 8 * row_count || !size)
					return {};
				collect(slice(packed, offset, size), pattern, file.data() + header_size + row_size * i);
			}
			return file;
		}
		catch (const malformed&)
		{
			return {};
		}
	}
}
