// The stall trace: any thread records points and scopes, and the session writer drains them into stall-metrics.csv.
#include "stdafx.h"
#include "Emu/PBD/core/session/pbd_stall_metrics.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/core/util/pbd_host.h"
#include "Emu/PBD/emulator/session/pbd_diagnostic_output.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Emu/System.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <new>
#include <string>

namespace pbd::stall_metrics
{
	namespace
	{
		// Several megabytes, made by the first measured session that asks for the trace. requested() makes it before it answers
		// yes, so whoever got that answer may use it.
		std::unique_ptr<queue<>> records;
		struct cost
		{
			std::atomic<u64> calls{0}, elapsed_ns{0}, maximum_ns{0};
			void add(u64 elapsed) noexcept
			{
				calls.fetch_add(1, std::memory_order_relaxed);
				elapsed_ns.fetch_add(elapsed, std::memory_order_relaxed);
				auto previous = maximum_ns.load(std::memory_order_relaxed);
				while (previous < elapsed && !maximum_ns.compare_exchange_weak(previous, elapsed, std::memory_order_relaxed))
				{
				}
			}
			void clear() noexcept
			{
				calls = 0;
				elapsed_ns = 0;
				maximum_ns = 0;
			}
			void append(std::string& text, const char* name, u64 at)
			{
				fmt::append(text, "%u,%u,0,0,%s_cost,%u,%u,0,0,0,0,0,0,0\n", at, at, name,
					elapsed_ns.exchange(0, std::memory_order_relaxed), calls.exchange(0, std::memory_order_relaxed));
				fmt::append(text, "%u,%u,0,0,%s_max,%u,0,0,0,0,0,0,0,0\n", at, at, name,
					maximum_ns.exchange(0, std::memory_order_relaxed));
			}
		} producer_cost, writer_cost;
		cpu_sample sample() noexcept
		{
			cpu_sample out;
#ifdef _WIN32
			const auto usage = pbd::host::metrics::thread_times();
			out = {usage.kernel, usage.user, usage.cycles, usage.valid};
#endif
			return out;
		}
	} // namespace
	host_counter& host_counts() noexcept
	{
		static host_counter value(pbd::host::wine());
		return value;
	}
	bool requested() noexcept
	{
		static generation_flag enabled;
		return enabled.get(static_cast<u64>(Emu.GetEmulationIdentifier()), []
			{
				const auto* path = pbd::configuration::current().find("PBD_ORDINARY_OUTPUT");
				const bool on = path && *path && pbd::session_mode::session_requested() && pbd::session_mode::measured();
				producer_cost.clear();
				if (on && records)
					records->restart();
				else if (on)
					records.reset(new (std::nothrow) queue<>);
				// Without the memory this game plays on unmeasured.
				return on && records;
			});
	}
	void boundary(std::uint32_t index) noexcept
	{
		if (requested())
			records->boundary(index);
	}
	void point(const char* site, std::uint32_t represented_boundary, std::uint64_t bytes, std::uint64_t detail) noexcept
	{
		if (!requested() || host_counts().counted_point())
			return;
		record value;
		value.site = site;
		value.begin_ns = value.end_ns = steady_ns();
		value.boundary = represented_boundary;
		value.bytes = bytes;
		value.detail = detail;
#ifdef _WIN32
		value.thread = pbd::host::metrics::current_thread_id();
#endif
		records->push(value);
		producer_cost.add(steady_ns() - value.begin_ns);
	}
	scope::scope(const char* site, std::uint64_t bytes, std::uint64_t detail, bool enabled, std::uint64_t minimum, sampling samples) noexcept
		: minimum_ns(minimum), sample_cpu(samples == sampling::cpu)
	{
		if (!enabled || !requested() || host_counts().counted(samples))
			return;
		const auto cost_begin = steady_ns();
		value.site = site;
		value.bytes = bytes;
		value.detail = detail;
		value.boundary = records->boundary();
#ifdef _WIN32
		value.thread = pbd::host::metrics::current_thread_id();
#endif
		if (sample_cpu)
			value.before = sample();
		value.begin_ns = steady_ns();
		construction_ns = value.begin_ns - cost_begin;
	}
	void scope::finish() noexcept
	{
		if (!value.site)
			return;
		value.end_ns = steady_ns();
		if (value.end_ns - value.begin_ns >= minimum_ns)
		{
			if (sample_cpu)
				value.after = sample();
			records->push(value);
		}
		producer_cost.add(construction_ns + steady_ns() - value.end_ns);
		value.site = nullptr;
	}
	scope::~scope()
	{
		finish();
	}
	void drain(bool ending) noexcept
	{
		if (!requested())
			return;
		const auto drain_begin = steady_ns();
		// Only the existing session writer opens or writes this file.
		static std::unique_ptr<pbd::diagnostic_output> output;
		static generation_flag opened;
		static u64 next_cost_ns = 0;
		[[maybe_unused]] static u64 next_resources_ns = 0;
		try
		{
			opened.get(static_cast<u64>(Emu.GetEmulationIdentifier()), [&]
				{
					output.reset();
					next_cost_ns = next_resources_ns = 0;
					writer_cost.clear();
					const auto directory = pbd::configuration::current().path("PBD_ORDINARY_OUTPUT");
					const auto path = pbd::env::to_utf8(directory / "stall-metrics.csv");
					output = std::make_unique<pbd::diagnostic_output>(path, fs::write_new + fs::isfile);
					if (*output)
					{
						const std::string header = "begin_ns,end_ns,thread,boundary,site,bytes,detail,kernel_begin_100ns,kernel_end_100ns,user_begin_100ns,"
					                               "user_end_100ns,cycles_begin,cycles_end,cpu_valid\n";
						if (output->write(header.data(), header.size()) != header.size())
							output.reset();
					}
					else
						output.reset();
					return static_cast<bool>(output);
				});
			std::string text;
#ifdef _WIN32
			const auto at = steady_ns();
			// The process snapshot is several requests to Wine's server process; under Wine only the clock anchor is written.
			const bool process_facts = !pbd::host::wine();
			if (output && at >= next_resources_ns)
			{
				next_resources_ns = at + 5'000'000'000ull;
				// Bracket the wall-clock observation: consumers can map steady events to launcher UTC and bound sampling error.
				const auto utc_begin = steady_ns();
				const auto utc_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
				const auto utc_end = steady_ns();
				fmt::append(text, "%u,%u,0,0,clock_anchor,%u,0,0,0,0,0,0,0,0\n", utc_begin, utc_end, static_cast<u64>(utc_ns));
				const auto memory = process_facts ? pbd::host::metrics::process_memory() : pbd::host::metrics::memory_usage{};
				if (memory.valid)
				{
					fmt::append(text, "%u,%u,0,0,process_memory,%u,%u,0,0,0,0,0,0,0\n", at, at, memory.private_bytes, memory.working_bytes);
					fmt::append(text, "%u,%u,0,0,process_page_faults,%u,%u,0,0,0,0,0,0,0\n", at, at, memory.page_faults, memory.peak_working_bytes);
				}
				u32 handles = 0;
				if (process_facts && pbd::host::metrics::process_handles(handles))
					fmt::append(text, "%u,%u,0,0,process_handles,%u,0,0,0,0,0,0,0,0\n", at, at, handles);
				u32 threads = 0;
				if (process_facts && pbd::host::metrics::process_threads(threads))
					fmt::append(text, "%u,%u,0,0,process_threads,%u,0,0,0,0,0,0,0,0\n", at, at, threads);
			}
#endif
			// The last pass takes the whole ring, however much is left in it.
			if (ending)
				records->close();
			records->consume([&](const record& r)
				{
					if (!output)
						return;
					fmt::append(text, "%u,%u,%u,%u,%s,%u,%u,%u,%u,%u,%u,%u,%u,%u\n", r.begin_ns, r.end_ns, r.thread, r.boundary,
						r.site, r.bytes, r.detail, r.before.kernel, r.after.kernel, r.before.user, r.after.user,
						r.before.cycles, r.after.cycles, r.before.valid && r.after.valid ? 1u : 0u);
				},
				ending ? records->capacity : 8192);
			const auto cost_at = steady_ns();
			if (ending || cost_at >= next_cost_ns)
			{
				next_cost_ns = cost_at + 5'000'000'000ull;
				producer_cost.append(text, "trace_producer", cost_at);
				writer_cost.append(text, "trace_writer", cost_at);
			}
			if (ending)
				fmt::append(text, "0,0,0,0,trace_end,0,%u,0,0,0,0,0,0,0\n", records->dropped());
			if (output && output->write(text.data(), text.size()) != text.size())
				output.reset();
			if (ending)
				output.reset();
		}
		catch (...)
		{
			output.reset();
		}
		writer_cost.add(steady_ns() - drain_begin);
	}
} // namespace pbd::stall_metrics
