#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <utility>

// The host system. Under Wine some calls go through its server and cost far more; Wine is detected by ntdll's
// wine_get_version export.
namespace pbd::host
{
	void normal_priority() noexcept;

	// Optional measurements. Callers retain admission and sampling cadence; unavailable hosts return empty observations.
	namespace metrics
	{
		struct thread_usage
		{
			std::uint64_t kernel = 0, user = 0, cycles = 0;
			bool valid = false;
		};
		struct memory_usage
		{
			std::uint64_t private_bytes = 0, working_bytes = 0, page_faults = 0, peak_working_bytes = 0;
			bool valid = false;
		};
		std::uint64_t counter() noexcept;
		std::uint64_t frequency() noexcept;
		std::uint32_t current_thread_id() noexcept;
		bool thread_cycles(std::uint64_t& value) noexcept;
		thread_usage thread_times() noexcept;
		memory_usage process_memory() noexcept;
		bool process_handles(std::uint32_t& value) noexcept;
		bool process_threads(std::uint32_t& value) noexcept;
	} // namespace metrics
	enum class kind
	{
		windows,
		wine,
		other, // not a Windows build
	};
	// How a Wine host was recognised.
	enum class wine_sign
	{
		none,
		exported, // ntdll exports wine_get_version
		install,  // the export is hidden, but HKCU\Software\Wine and system32\winecfg.exe exist
		forced,   // PBD_HOST_FORCE=wine, read only by diagnostic builds, for test runs on Windows
	};
	// What detection finds; the decision is classify().
	struct signs
	{
		bool windows_build = false, wine_export = false, wine_install = false;
		std::string_view force; // PBD_HOST_FORCE
	};
	struct facts
	{
		kind host = kind::other;
		wine_sign seen = wine_sign::none;
		// Wine's version, build and host system (wine_get_build_id, wine_get_host_version) as printable(); empty when Wine
		// hides them or on Windows.
		std::string version, build, system, release;
	};

	constexpr std::pair<kind, wine_sign> classify(const signs& found) noexcept
	{
		if (!found.windows_build)
			return {kind::other, wine_sign::none};
		if (found.wine_export)
			return {kind::wine, wine_sign::exported};
		if (found.wine_install)
			return {kind::wine, wine_sign::install};
		if (found.force == "wine")
			return {kind::wine, wine_sign::forced};
		return {kind::windows, wine_sign::none};
	}

	constexpr const char* name(kind value) noexcept
	{
		return value == kind::windows ? "windows" : value == kind::wine ? "wine" :
		                                                                  "other";
	}

	constexpr const char* name(wine_sign value) noexcept
	{
		return value == wine_sign::exported ? "export" : value == wine_sign::install ? "install" :
		                                             value == wine_sign::forced      ? "forced" :
		                                                                               "none";
	}

	// Text from the host, safe inside a JSON string and a problem report: printable ASCII only, without quotes or backslashes,
	// and with each slash made a space so no part of it reads as a path. At most `limit` characters.
	inline std::string printable(std::string_view text, std::size_t limit = 64)
	{
		std::string out;
		for (const char c : text)
		{
			if (out.size() == limit)
				break;
			if (c == '/')
				out += ' ';
			else if (c >= 0x20 && c <= 0x7e && c != '"' && c != '\\')
				out += c;
		}
		return out;
	}

	// This process's host, worked out once.
	const facts& current() noexcept;

	inline bool wine() noexcept
	{
		return current().host == kind::wine;
	}

	// The --pbd-host-info probe: what the calls the game makes often cost on this host. A value that was not measured is
	// negative.
	struct probe_counts
	{
		std::uint32_t thread_times = 1000, protect = 1000, faults = 200, clock = 10000;
	};
	struct call_timings
	{
		double thread_times_us = -1; // one GetThreadTimes call
		double protect_us = -1;      // one VirtualProtect call on a 4 KiB private page
		double write_fault_us = -1;  // one write to a read-only private page, through a vectored handler that unprotects it
		double clock_ns = -1;        // one steady_clock read
		bool cycle_time = false;     // QueryThreadCycleTime succeeds
	};
	// Runs in its own short process (rpcs3.cpp), never inside a game: it adds a vectored handler for the time it measures.
	call_timings probe(const probe_counts& counts = {}) noexcept;

	// The answer to --pbd-host-info, one line of JSON.
	inline std::string info_json(const facts& found, const call_timings& measured)
	{
		const auto number = [](double value, const char* format)
		{
			char text[32];
			if (value < 0)
				return std::string("null");
			std::snprintf(text, sizeof(text), format, value);
			return std::string(text);
		};
		return std::string("{\"schema\":\"pbd-host-info-1\",\"host\":\"") + name(found.host) + "\",\"seen\":\"" + name(found.seen) +
		       "\",\"wine\":\"" + found.version + "\",\"build\":\"" + found.build + "\",\"system\":\"" + found.system +
		       "\",\"release\":\"" + found.release + "\",\"probe\":{\"thread_times_us\":" + number(measured.thread_times_us, "%.3f") +
		       ",\"cycle_time\":" + (measured.cycle_time ? "true" : "false") + ",\"protect_us\":" + number(measured.protect_us, "%.3f") +
		       ",\"write_fault_us\":" + number(measured.write_fault_us, "%.3f") + ",\"clock_ns\":" + number(measured.clock_ns, "%.1f") + "}}";
	}
} // namespace pbd::host
