#include "Emu/PBD/core/display/pbd_shader_build.h"

#include "Emu/PBD/core/util/pbd_fnv1a.h"

#include <bit>
#include <array>
#include <cstdio>

namespace pbd::shader_build
{
	namespace
	{
		const char* kind_text(kind what) noexcept
		{
			switch (what)
			{
			case kind::variant: return "interpreter variant build";
			case kind::wait: return "wait for a program building elsewhere";
			default: return "none";
			}
		}

		// 16 option bits, of which at most one alpha test comparison.
		bool options_valid(std::uint64_t options) noexcept
		{
			return options <= 0xffff && std::popcount(options & 0xfc00) <= 1;
		}

		// The checks that need no renderer: size, magic, version, the same GPU, options, and a name matching the contents.
		bool header_valid(const record_header& header, std::uint64_t file_bytes, std::uint32_t vendor_id, std::uint32_t device_id,
			std::uint32_t state_bytes) noexcept
		{
			return file_bytes == sizeof(record_header) + state_bytes && header.magic == record_magic && header.version == record_version &&
			       header.vendor_id == vendor_id && header.device_id == device_id && header.state_bytes == state_bytes && options_valid(header.options);
		}
	} // namespace

	void live::begin(kind what, std::uint64_t options, std::uint64_t state_hash, std::uint32_t vertex_id, std::uint32_t fragment_id, std::uint64_t now) noexcept
	{
		m_kind.store(static_cast<std::uint32_t>(what), std::memory_order_relaxed);
		m_options.store(options, std::memory_order_relaxed);
		m_state.store(state_hash, std::memory_order_relaxed);
		m_vertex.store(vertex_id, std::memory_order_relaxed);
		m_fragment.store(fragment_id, std::memory_order_relaxed);
		m_started.store(std::max<std::uint64_t>(now, 1), std::memory_order_release);
	}

	void live::end(std::uint64_t now) noexcept
	{
		const std::uint64_t started = m_started.load(std::memory_order_relaxed);
		if (!started)
			return;
		const std::uint64_t took = now > started ? now - started : 0;
		if (took > m_longest.load(std::memory_order_relaxed))
			m_longest.store(took, std::memory_order_relaxed);
		m_builds.fetch_add(1, std::memory_order_relaxed);
		m_ended.store(std::max<std::uint64_t>(now, 1), std::memory_order_release);
		m_started.store(0, std::memory_order_release);
	}

	facts live::read() const noexcept
	{
		facts result;
		result.started_ns = m_started.load(std::memory_order_acquire);
		result.ended_ns = m_ended.load(std::memory_order_acquire);
		result.current = result.started_ns ? static_cast<kind>(m_kind.load(std::memory_order_relaxed)) : kind::none;
		result.options = m_options.load(std::memory_order_relaxed);
		result.state_hash = m_state.load(std::memory_order_relaxed);
		result.vertex_id = m_vertex.load(std::memory_order_relaxed);
		result.fragment_id = m_fragment.load(std::memory_order_relaxed);
		result.builds = m_builds.load(std::memory_order_relaxed);
		result.longest_ns = m_longest.load(std::memory_order_relaxed);
		result.prebuild_queued = m_prebuild_queued.load(std::memory_order_relaxed);
		result.prebuild_built = m_prebuild_built.load(std::memory_order_relaxed);
		return result;
	}

	live& renderer() noexcept
	{
		static live state;
		return state;
	}

	std::string prebuild_text(const facts& value)
	{
		return "interpreter variants prebuilt " + std::to_string(value.prebuild_built) + " of " + std::to_string(value.prebuild_queued);
	}

	std::string describe(const facts& value, std::uint64_t now_ns)
	{
		const auto ms = [](std::uint64_t ns)
		{
			return std::to_string(ns / 1'000'000);
		};
		std::string text = "RSX shader build: ";
		if (value.current != kind::none)
		{
			char ids[96];
			std::snprintf(ids, sizeof(ids), "options 0x%04llx, state %016llx", static_cast<unsigned long long>(value.options),
				static_cast<unsigned long long>(value.state_hash));
			text += "inside " + std::string(kind_text(value.current)) + " for " + ms(now_ns > value.started_ns ? now_ns - value.started_ns : 0) + " ms (" + ids;
			if (value.current == kind::wait)
				text += ", vp " + std::to_string(value.vertex_id) + " fp " + std::to_string(value.fragment_id);
			text += ")";
		}
		else
		{
			text += "none";
			if (value.ended_ns)
				text += " (last ended " + ms(now_ns > value.ended_ns ? now_ns - value.ended_ns : 0) + " ms ago)";
		}
		text += ", builds " + std::to_string(value.builds) + ", longest " + ms(value.longest_ns) + " ms, " + prebuild_text(value);
		return text;
	}

	std::uint64_t hash_state(const void* state, std::size_t size) noexcept
	{
		fnv1a64 hash;
		hash.add_bytes({static_cast<const std::uint8_t*>(state), size});
		return hash.value();
	}

	static std::array<char, 48> name_bytes(std::uint64_t options, std::uint64_t state_hash) noexcept
	{
		std::array<char, 48> name{};
		std::snprintf(name.data(), name.size(), "%04llx-%016llx.bin", static_cast<unsigned long long>(options), static_cast<unsigned long long>(state_hash));
		return name;
	}

	std::string record_name(std::uint64_t options, std::uint64_t state_hash)
	{
		return name_bytes(options, state_hash).data();
	}

	bool record_valid(const std::string& name, const record_header& header, std::uint64_t file_bytes, std::uint32_t vendor_id,
		std::uint32_t device_id, const void* state, std::uint32_t state_bytes) noexcept
	{
		return header_valid(header, file_bytes, vendor_id, device_id, state_bytes) && name == name_bytes(header.options, hash_state(state, state_bytes)).data();
	}
} // namespace pbd::shader_build
