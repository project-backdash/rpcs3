#include "stdafx.h"
#include "pbd_ordinary_metrics.h"

#if defined(PBD_DIAGNOSTIC_BUILD) && defined(_WIN32)
#include "Emu/PBD/emulator/session/pbd_diagnostic_output.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/core/util/pbd_env_parse.h"
#include "Emu/PBD/core/util/pbd_host.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/emulator/display/pbd_frame_presentation.h"
#include "Emu/RSX/RSXThread.h"
#include "Emu/CPU/CPUThread.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Memory/vm.h"
#include "Emu/System.h"
#include "Emu/system_config.h"
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/session/pbd_supported_title.h"

// Ordinary execution measurement. No replay, instruction interception, state
// mutation, or GPU readback. Per-thread buffers are exported after the window.
namespace pbd::ordinary_metrics
{
	namespace
	{
		// The stretch of play a measurement covers, in the game's input counter. It is that of one scripted fight: the script
		// begins at 1248 and holds 720 updates, and the counter after the last one closes the measurement. Another fight can
		// be measured too, but only runs of the same script compare frame by frame.
		constexpr u32 first_measured = 1248, last_measured = 1968;
		u64 now() noexcept
		{
			return pbd::host::metrics::counter();
		}
		struct frame
		{
			u64 qpc, kernel, user, cycles;
			u32 counter, pc;
		};
		struct span
		{
			u64 begin, end;
			u32 kind, counter;
			const char* name;
			u64 begin_cycles, end_cycles;
		};
		struct measurement
		{
			bool enabled = false, scopes = false, cpu_scopes = false;
			std::atomic<bool> cycles_valid{true}, abandoned{false};
			std::atomic<bool> main_done{false}, rsx_done{false};
			std::atomic<u32> counter{0};
			std::atomic<u32> main_tid{0};
			u32 last_counter = 0, target = last_measured - first_measured + 1, first_counter = 0;
			u64 frequency = 0, frame_measurement_ticks = 0, hle_measurement_ticks = 0;
			std::filesystem::path directory;
			std::vector<frame> frames;
			std::vector<span> main_spans, rsx_spans;
			measurement() noexcept
			{
				// Continuous sessions use the background trace; startup-buffer export must not block a fighting PPU. A player's
				// game (PBD_MEASUREMENT=0) has neither.
				if (pbd::session_mode::session_requested() || !pbd::session_mode::measured())
					return;
				const auto path = pbd::configuration::current().find_wide("PBD_ORDINARY_OUTPUT");
				if (!path || !*path)
					return;
				try
				{
					directory = std::filesystem::path(path);
					if (!directory.is_absolute() || !std::filesystem::is_directory(directory))
						return;
					const auto mode = pbd::configuration::current().find_wide("PBD_ORDINARY_SCOPES");
					scopes = mode && std::wstring_view(mode) == L"1";
					const auto cpu_mode = pbd::configuration::current().find_wide("PBD_ORDINARY_CPU_SCOPES");
					cpu_scopes = scopes && cpu_mode && std::wstring_view(cpu_mode) == L"1";
					if (const auto first = pbd::configuration::current().find_wide("PBD_ORDINARY_FIRST_COUNTER"); first && *first)
					{
						// A generation loaded from an input-entry capture at counter N first
						// observes N+1 and still closes at the last measured frame. Any other value disables.
						u32 value = 0;
						if (!pbd::env::parse_u32_decimal(first, value) || value <= first_measured || value > last_measured)
							return;
						first_counter = value;
						target = last_measured - value + 1;
					}
					frames.reserve(target);
					main_spans.reserve(1000000);
					rsx_spans.reserve(3000);
					frequency = pbd::host::metrics::frequency();
					enabled = true;
				}
				catch (...)
				{
					enabled = false;
				}
			}
			void write_spans(const char* filename, const std::vector<span>& rows)
			{
				const auto path = pbd::env::to_utf8(directory / filename);
				pbd::diagnostic_output out(path, fs::write_new + fs::isfile);
				if (!out)
					return;
				std::string text = "begin_qpc,end_qpc,kind,counter,name,begin_cycles,end_cycles\n";
				for (const auto& row : rows)
					text += fmt::format("%u,%u,%u,%u,%s,%u,%u\n", row.begin, row.end, row.kind, row.counter, row.name, row.begin_cycles, row.end_cycles);
				out.write(text.data(), text.size());
			}
			void finish_main() noexcept
			{
				main_done.store(true, std::memory_order_release);
				const u64 export_start = now();
				try
				{
					const auto path = pbd::env::to_utf8(directory / "ordinary-frames.csv");
					pbd::diagnostic_output out(path, fs::write_new + fs::isfile);
					std::string text = "qpc,kernel_100ns,user_100ns,cycles,counter,pc\n";
					for (const auto& row : frames)
						text += fmt::format("%u,%u,%u,%u,%u,%u\n", row.qpc, row.kernel, row.user, row.cycles, row.counter, row.pc);
					if (out)
						out.write(text.data(), text.size());
					out.close();
					write_spans("ordinary-main-spans.csv", main_spans);
					const auto meta = pbd::env::to_utf8(directory / "ordinary-main.json");
					pbd::diagnostic_output file(meta, fs::write_new + fs::isfile);
					text = pbd::json::object_writer{}
					           .integer("schema", 1)
					           .integer("qpc_frequency", frequency)
					           .integer("main_tid", main_tid.load())
					           .integer("frames", frames.size())
					           .integer("spans", main_spans.size())
					           .boolean("scope_mode", scopes)
					           .integer("frame_probe_ticks", frame_measurement_ticks)
					           .integer("hle_probe_ticks", hle_measurement_ticks)
					           .integer("export_ticks", now() - export_start)
					           .string("decoder", g_cfg.core.ppu_decoder.to_string())
					           .string("boundary", "first_main_HLE_after_input_counter_change")
					           .boolean("cpu_scope_mode", cpu_scopes)
					           .boolean("cpu_cycles_valid", cycles_valid.load())
					           .boolean("checkpoint_fail_closed", false)
					           .text();
					if (file)
						file.write(text.data(), text.size());
				}
				catch (...)
				{
					// A measurement file that cannot be written is missing from the capture; the game is unaffected.
				}
			}
		};
		measurement& get() noexcept
		{
			static measurement value;
			return value;
		}
		u64 cycle_sample() noexcept
		{
			auto& m = get();
			if (!m.cpu_scopes)
				return 0;
			u64 value = 0;
			if (!pbd::host::metrics::thread_cycles(value))
				m.cycles_valid.store(false);
			return value;
		}
		thread_local u32 hle_depth = 0;
		void append(u64 begin, u32 kind, const char* name, u64 cycles) noexcept
		{
			auto& m = get();
			if (!begin || m.abandoned.load(std::memory_order_acquire))
				return;
			const auto end_cycles = kind == 4 ? 0 : cycle_sample();
			const auto end = now();
			if (kind == 4)
			{
				if (m.rsx_done.load(std::memory_order_acquire))
					return;
				if (m.rsx_spans.size() < 3000)
					m.rsx_spans.push_back({begin, end, kind, m.counter.load(), name, cycles, end_cycles});
				if (m.main_done.load(std::memory_order_acquire))
				{
					try
					{
						m.write_spans("ordinary-presentation.csv", m.rsx_spans);
					}
					catch (...)
					{
						// A measurement file that cannot be written is missing from the capture; the game is unaffected.
					}
					m.rsx_done.store(true, std::memory_order_release);
				}
			}
			else if (!m.main_done.load(std::memory_order_acquire) && m.main_spans.size() < 1000000)
				m.main_spans.push_back({begin, end, kind, m.counter.load(), name, cycles, end_cycles});
		}
	} // namespace
	void rewind_frames(u32 counter) noexcept
	{
		auto& m = get();
		if (!m.enabled || m.main_done.load())
			return;
		while (!m.frames.empty() && m.frames.back().counter > counter)
			m.frames.pop_back();
		m.last_counter = counter;
		m.counter.store(counter, std::memory_order_release);
	}
	bool requested() noexcept
	{
		return get().enabled;
	}
	bool capture_allowed() noexcept
	{
		auto& m = get();
		return !m.enabled || (m.main_done.load() && m.rsx_done.load());
	}
	hle_scope::hle_scope(cpu_thread& cpu, const char* process_lifetime_function) noexcept
	{
		if (cpu.id != pbd::supported_game::main_ppu_id)
			return;
		auto& m = get();
		if (!m.enabled || m.main_done.load(std::memory_order_relaxed) || m.abandoned.load(std::memory_order_relaxed))
			return;
		const u64 entered = now();
		if (!pbd::supported_title::running() || !vm::check_addr(game_address::input_counter, vm::page_readable, 4))
			return;
		const u32 counter = vm::read32(game_address::input_counter);
		if (counter < first_measured || counter > 1000000)
			return;
		// Fresh boot may visit menus before this allocation becomes battle state.
		// Accept only the reference fight selectors; this does not prove state equality.
		if (m.frames.empty() && (!vm::check_addr(pbd::supported_game::scene_address, vm::page_readable, 8) ||
									vm::read32(pbd::supported_game::scene_address) != pbd::supported_game::scene::round_play ||
									vm::read32(pbd::supported_game::subscene_address) != pbd::supported_game::scene::nothing_pending))
			return;
		m.main_tid.store(pbd::host::metrics::current_thread_id(), std::memory_order_relaxed);
		if (counter != m.last_counter && !hle_depth)
		{
			// A misaligned loaded generation cannot publish a capture.
			if (m.frames.empty() && m.first_counter && counter != m.first_counter)
			{
				m.abandoned.store(true, std::memory_order_release);
				return;
			}
			const u64 began = now();
			const auto usage = pbd::host::metrics::thread_times();
			if (!usage.valid)
				return;
			m.frames.push_back({began, usage.kernel, usage.user, usage.cycles, counter, static_cast<ppu_thread&>(cpu).cia});
			m.last_counter = counter;
			m.counter.store(counter, std::memory_order_release);
			pbd::frame_presentation::mark_input(counter);
			m.frame_measurement_ticks += now() - began;
			if (m.frames.size() >= m.target)
			{
				m.finish_main();
				return;
			}
		}
		if (m.scopes && process_lifetime_function)
		{
			begin = now();
			name = process_lifetime_function;
			cycles = cycle_sample();
			++hle_depth;
		}
		m.hle_measurement_ticks += now() - entered;
	}
	hle_scope::~hle_scope()
	{
		if (!name)
			return;
		--hle_depth;
		append(begin, 1, name, cycles);
	}
	scope::scope(u32 value, const char* label, bool enabled) noexcept
		: continuous(label, 0, value, enabled), name(label), kind(value)
	{
		// The first flip after the measured fight exports the presentations.
		auto& m = get();
		if (enabled && m.enabled && !m.rsx_done.load() && !m.abandoned.load())
			started = now();
	}
	scope::~scope()
	{
		append(started, kind, name, 0);
	}
} // namespace pbd::ordinary_metrics
#endif
