#include "stdafx.h"
#include "Emu/PBD/emulator/session/pbd_diagnostic_output.h"
#include "pbd_ordinary_metrics.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/core/util/pbd_host.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/session/pbd_session_mode.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/emulator/display/pbd_frame_presentation.h"
#include "Emu/RSX/RSXThread.h"
#include "Emu/CPU/CPUThread.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Cell/lv2/sys_event.h"
#include "Emu/Cell/SPUThread.h"
#include "Emu/PBD/emulator/rollback/pbd_spu_checkpoint.h"
#include "Emu/IdManager.h"
#include "Emu/Memory/vm.h"
#include "Emu/Memory/vm_locking.h"
#include "Emu/System.h"
#include "Emu/system_config.h"
#include <cstring>
#include <algorithm>
#include <mutex>
#include <thread>
#include <vector>

#include "pbd_stall_metrics_impl.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

// Ordinary execution measurement. No replay, instruction interception, state
// mutation, or GPU readback. Per-thread buffers are exported after the window.
namespace pbd::ordinary_metrics
{
#ifdef _WIN32
	namespace
	{
		using timer = std::chrono::steady_clock;
		u64 now() noexcept
		{
			return pbd::host::metrics::counter();
		}
		struct frame
		{
			u64 qpc, kernel, user, cycles;
			u32 counter, pc, p1_health, p2_health, inputs_valid;
			std::array<u32, 4> inputs;
		};
		struct producer_row
		{
			u64 qpc, target, bytes, detail;
			u32 counter, host_tid, source_cpu;
			const char* site;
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
			bool enabled = false, scopes = false, cpu_scopes = false, producers = false;
			std::mutex producer_mutex;
			std::vector<producer_row> producer_rows;
			u64 producer_dropped = 0;
			std::atomic<bool> cycles_valid{true};
			std::atomic<bool> main_done{false}, rsx_done{false};
			std::atomic<u32> counter{0};
			std::atomic<u32> main_tid{0};
			u32 last_counter = 0, target = 721, first_counter = 0;
			u64 frequency = 0, frame_measurement_ticks = 0, hle_measurement_ticks = 0;
			std::filesystem::path directory;
			std::vector<frame> frames;
			std::vector<span> main_spans, rsx_spans;
			measurement() noexcept
			{
				// Continuous sessions use the background trace; startup-buffer export must not block a fighting PPU. A player's
				// game (PBD_MEASUREMENT=0) has neither.
				if (pbd::stall_metrics::requested() || !pbd::session_mode::measured())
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
#ifdef PBD_DIAGNOSTIC_BUILD
					const auto cpu_mode = pbd::configuration::current().find_wide("PBD_ORDINARY_CPU_SCOPES");
					cpu_scopes = scopes && cpu_mode && std::wstring_view(cpu_mode) == L"1";
#endif
					const auto producer_mode = pbd::configuration::current().find_wide("PBD_ORDINARY_PRODUCERS");
					producers = producer_mode && std::wstring_view(producer_mode) == L"1";
					if (producers)
						producer_rows.reserve(32768);
#ifdef PBD_DIAGNOSTIC_BUILD
					if (const auto first = pbd::configuration::current().find_wide("PBD_ORDINARY_FIRST_COUNTER"); first && *first)
					{
						// A generation loaded from an input-entry capture at counter N first
						// observes N+1 and still closes at1968. Any other value disables.
						u32 value = 0;
						for (auto digit = first; *digit; ++digit)
						{
							if (*digit < L'0' || *digit > L'9' || value > 100000)
								return;
							value = value * 10 + (*digit - L'0');
						}
						if (value < 1249 || value > 1968)
							return;
						first_counter = value;
						target = 1969 - value;
					}
#endif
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
				const auto path = (directory / filename).u8string();
				pbd::diagnostic_output out(std::string(path.begin(), path.end()), fs::write_new + fs::isfile);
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
					const auto path = (directory / "ordinary-frames.csv").u8string();
					pbd::diagnostic_output out(std::string(path.begin(), path.end()), fs::write_new + fs::isfile);
					std::string text = "qpc,kernel_100ns,user_100ns,cycles,counter,pc,p1_health,p2_health,inputs_valid,input0,input1,mapped0,mapped1\n";
					for (const auto& row : frames)
						text += fmt::format("%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u\n", row.qpc, row.kernel, row.user, row.cycles, row.counter, row.pc, row.p1_health, row.p2_health, row.inputs_valid, row.inputs[0], row.inputs[1], row.inputs[2], row.inputs[3]);
					if (out)
						out.write(text.data(), text.size());
					out.close();
					write_spans("ordinary-main-spans.csv", main_spans);
					if (producers)
					{
						std::lock_guard lock(producer_mutex);
						const auto path = (directory / "ordinary-producers.csv").u8string();
						pbd::diagnostic_output file(std::string(path.begin(), path.end()), fs::write_new + fs::isfile);
						std::string rows = "qpc,counter,host_tid,source_cpu,site,target,bytes,detail\n";
						for (const auto& r : producer_rows)
							rows += fmt::format("%u,%u,%u,%u,%s,%u,%u,%u\n", r.qpc, r.counter, r.host_tid, r.source_cpu, r.site, r.target, r.bytes, r.detail);
						if (file)
							file.write(rows.data(), rows.size());
					}
					const auto meta = (directory / "ordinary-main.json").u8string();
					pbd::diagnostic_output file(std::string(meta.begin(), meta.end()), fs::write_new + fs::isfile);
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
					           .boolean("producer_mode", producers)
					           .integer("producer_dropped", producer_dropped)
					           .boolean("checkpoint_fail_closed", false)
					           .text();
					if (file)
						file.write(text.data(), text.size());
				}
				catch (...)
				{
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
		struct pending
		{
			u64 begin;
			const char* name;
			u64 cycles;
		};
		thread_local std::vector<pending> hle_stack;
		bool is_main() noexcept
		{
			auto* cpu = get_current_cpu_thread();
			return cpu && cpu->id == pbd::supported_game::main_ppu_id;
		}
		void append(u64 begin, u32 kind, const char* name, u64 cycles) noexcept
		{
			auto& m = get();
			if (!begin)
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
					}
					m.rsx_done.store(true, std::memory_order_release);
				}
			}
			else if (!m.main_done.load(std::memory_order_acquire) && m.main_spans.size() < 1000000)
				m.main_spans.push_back({begin, end, kind, m.counter.load(), name, cycles, end_cycles});
		}
	} // namespace
	void producer(const char* site, u64 target, u64 bytes, u64 detail) noexcept
	{
		auto& m = get();
		if (!m.producers || !m.counter.load(std::memory_order_acquire) || m.main_done.load(std::memory_order_acquire))
			return;
		std::lock_guard lock(m.producer_mutex);
		if (m.main_done.load(std::memory_order_acquire))
			return;
		if (m.producer_rows.size() == 32768)
		{
			++m.producer_dropped;
			return;
		}
		const auto* cpu = get_current_cpu_thread();
		m.producer_rows.push_back({now(), target, bytes, detail, m.counter.load(), pbd::host::metrics::current_thread_id(), cpu ? cpu->id : 0, site});
	}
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
	void hle_begin(cpu_thread& cpu, const char* name) noexcept
	{
		if (cpu.id != pbd::supported_game::main_ppu_id)
			return;
		auto& m = get();
		if (!m.enabled || m.main_done.load(std::memory_order_relaxed))
			return;
		const u64 entered = now();
		if (Emu.GetTitleID() != pbd::supported_game::title_id || !vm::check_addr(game_address::input_counter, vm::page_readable, 4))
			return;
		const u32 counter = vm::read32(game_address::input_counter);
		if (counter < 1248 || counter > 1000000)
			return;
		// Fresh boot may visit menus before this allocation becomes battle state.
		// Accept only the reference fight selectors; this does not prove state equality.
		if (m.frames.empty() && (!vm::check_addr(pbd::supported_game::scene_address, vm::page_readable, 8) ||
									vm::read32(pbd::supported_game::scene_address) != 17 || vm::read32(pbd::supported_game::subscene_address) != 44))
			return;
		m.main_tid.store(pbd::host::metrics::current_thread_id(), std::memory_order_relaxed);
		if (counter != m.last_counter && hle_stack.empty())
		{
			const u64 began = now();
			const auto usage = pbd::host::metrics::thread_times();
			if (!usage.valid)
				return;
			u32 p1_health = 0, p2_health = 0;
			if (m.producers && vm::check_addr(game_address::actor(0) + game_address::actor_health, vm::page_readable, 4) && vm::check_addr(game_address::actor(1) + game_address::actor_health, vm::page_readable, 4))
			{
				p1_health = vm::read32(game_address::actor(0) + game_address::actor_health);
				p2_health = vm::read32(game_address::actor(1) + game_address::actor_health);
			}
			// Observe the settled consumer outputs already checked by the rollback session;
			// do not inject input or infer neutral input from an unreadable address.
			std::array<u32, 4> inputs{};
			u32 inputs_valid = 0;
			if (m.producers && vm::check_addr(game_address::input_masks, vm::page_readable, 16))
			{
				for (u32 i = 0; i < 4; ++i)
					inputs[i] = vm::read32(game_address::input_masks + 4 * i);
				inputs_valid = 1;
			}
			m.frames.push_back({began, usage.kernel, usage.user, usage.cycles, counter, static_cast<ppu_thread&>(cpu).cia, p1_health, p2_health, inputs_valid, inputs});
			m.last_counter = counter;
			m.counter.store(counter, std::memory_order_release);
			pbd::frame_presentation::mark_input(counter);
			m.frame_measurement_ticks += now() - began;
			// A misaligned loaded generation never closes, so no image is published.
			if (m.first_counter && m.frames.size() == 1 && counter != m.first_counter)
				m.target = umax;
			if (m.frames.size() >= m.target)
			{
				m.finish_main();
				return;
			}
		}
		if (m.scopes)
			hle_stack.push_back({now(), name, cycle_sample()});
		m.hle_measurement_ticks += now() - entered;
	}
	void hle_end(cpu_thread& cpu) noexcept
	{
		if (cpu.id != pbd::supported_game::main_ppu_id || hle_stack.empty())
			return;
		const auto value = hle_stack.back();
		hle_stack.pop_back();
		append(value.begin, 1, value.name, value.cycles);
	}
	scope::scope(u32 value, const char* label, bool enabled, u64 continuous_minimum_ns) noexcept
		: continuous(label, 0, value, enabled, continuous_minimum_ns), name(label), kind(value)
	{
		auto& m = get();
		if (enabled && m.enabled && !m.main_done.load(std::memory_order_relaxed) && (value == 4 || (m.scopes && is_main())))
			started = now();
		// Let the first post-window flip export its own buffer, outside measurement.
		else if (enabled && m.enabled && value == 4 && !m.rsx_done.load())
			started = now();
		if (started && value != 4)
			cycles = cycle_sample();
	}
	scope::~scope()
	{
		append(started, kind, name, cycles);
	}
#else
	void producer(const char*, u64, u64, u64) noexcept {}
	void rewind_frames(u32) noexcept {}
	bool requested() noexcept
	{
		return false;
	}
	bool capture_allowed() noexcept
	{
		return true;
	}
	void hle_begin(cpu_thread&, const char*) noexcept {}
	void hle_end(cpu_thread&) noexcept {}
	scope::scope(u32 value, const char* label, bool enabled, u64 continuous_minimum_ns) noexcept
		: continuous(label, 0, value, enabled, continuous_minimum_ns), name(nullptr), kind(0) {}
	scope::~scope() = default;
#endif
} // namespace pbd::ordinary_metrics
