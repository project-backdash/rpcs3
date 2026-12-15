#pragma once

#include "Emu/PBD/core/replay/pbd_replay_carry_types.h"

namespace pbd::replay_carry
{
	enum class background_refusal
	{
		none,
		context,
		count,
		kind,
		access,
		readback
	};
	inline const char* background_refusal_reason(background_refusal reason) noexcept
	{
		switch (reason)
		{
		case background_refusal::none: return "";
		case background_refusal::count: return "native_match_background_count";
		case background_refusal::kind: return "native_match_background_kind";
		case background_refusal::access: return "native_match_background_access";
		case background_refusal::readback: return "native_match_background_readback";
		default: return "native_match_background_context";
		}
	}
	namespace background_memory
	{
		struct placement
		{
			std::uint32_t actor = 0, controller = 0;
		};
		template <typename Read>
		constexpr bool locate(Read& read, std::uint32_t index, placement& out)
		{
			namespace mem = replay_memory;
			return read(mem::background_table + 4 * index, out.actor) && out.actor && !(out.actor & 3) &&
			       out.actor <= UINT32_MAX - mem::background_quiet - 3 &&
			       read(out.actor + mem::background_controller, out.controller) && out.controller && !(out.controller & 3) &&
			       out.controller <= UINT32_MAX - mem::background_words.back() - 3;
		}
	} // namespace background_memory
	// Read at the existing carry boundary, after the stage loader has populated the current game's table.
	template <typename Read>
	constexpr background_refusal capture_background(Read read, background_characters& out)
	{
		namespace mem = replay_memory;
		std::uint32_t count = 0;
		if (!read(mem::background_count, count))
			return background_refusal::access;
		if (count > mem::background_limit)
			return background_refusal::count;
		background_characters sample;
		sample.characters.resize(count);
		for (std::uint32_t i = 0; i < count; ++i)
		{
			background_memory::placement at;
			auto& value = sample.characters[i];
			if (!background_memory::locate(read, i, at) || !read(at.actor + mem::background_kind, value.kind) ||
				!read(at.actor + mem::background_quiet, value.quiet))
				return background_refusal::access;
			for (std::size_t w = 0; w < value.words.size(); ++w)
				if (!read(at.controller + mem::background_words[w], value.words[w]))
					return background_refusal::access;
		}
		out = std::move(sample);
		return background_refusal::none;
	}
	// Resolve every destination and validate the entire population before writing any word. Absent old records do no IO.
	// Only these nine scalar words are written; no guest routine, generator, counter, position or pointer is changed here.
	template <typename Read, typename Write>
	constexpr background_refusal restore_background(const std::optional<background_characters>& saved, Read read, Write write)
	{
		if (!saved)
			return background_refusal::none;
		namespace mem = replay_memory;
		std::uint32_t count = 0;
		if (!read(mem::background_count, count))
			return background_refusal::access;
		if (count != saved->characters.size() || count > mem::background_limit)
			return background_refusal::count;
		std::array<background_memory::placement, mem::background_limit> places{};
		for (std::uint32_t i = 0; i < count; ++i)
		{
			auto& at = places[i];
			std::uint32_t kind = 0, held = 0;
			if (!background_memory::locate(read, i, at) || !read(at.actor + mem::background_kind, kind))
				return background_refusal::access;
			if (kind != saved->characters[i].kind)
				return background_refusal::kind;
			if (!read(at.actor + mem::background_quiet, held))
				return background_refusal::access;
			for (const auto offset : mem::background_words)
				if (!read(at.controller + offset, held))
					return background_refusal::access;
		}
		const auto store = [&](std::uint32_t address, std::uint32_t value)
		{
			std::uint32_t observed = 0;
			return write(address, value) && read(address, observed) && observed == value;
		};
		for (std::uint32_t i = 0; i < count; ++i)
		{
			const auto& value = saved->characters[i];
			for (std::size_t w = 0; w < value.words.size(); ++w)
				if (!store(places[i].controller + mem::background_words[w], value.words[w]))
					return background_refusal::readback;
			if (!store(places[i].actor + mem::background_quiet, value.quiet))
				return background_refusal::readback;
		}
		return background_refusal::none;
	}
} // namespace pbd::replay_carry
