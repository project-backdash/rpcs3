#pragma once

#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Utilities/File.h"
#include "Utilities/StrFmt.h"
#include "util/logs.hpp"

#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <string_view>

namespace pbd
{
	// An observation of an HLE pad poll, not a simulation frame or a savestate.
	struct input_observation
	{
		u32 port = 0;
		u32 data_address = 0;
		bool has_ppu = false;
		u32 ppu_id = 0;
		u32 ppu_pc = 0;
		u64 ppu_lr = 0;
		bool has_vblank = false;
		u64 vblank = 0;
		bool has_script_poll = false;
		u64 script_poll = 0;
		bool has_length = false;
		s32 length = 0;
		u32 button_count = 0;
		std::array<u16, 64> button_words{};
	};
} // namespace pbd

// PBD_INPUT_TRACE=<absolute new file> records every pad poll in a diagnostic build.
#ifdef PBD_DIAGNOSTIC_BUILD
LOG_CHANNEL(pbd_input_trace, "PBD input trace");

namespace pbd
{
	class input_trace_writer
	{
		static constexpr u64 max_bytes = 32 * 1024 * 1024;
		fs::file m_file;
		std::mutex m_mutex;
		std::atomic<bool> m_enabled{false};
		u64 m_sequence = 0;
		u64 m_bytes = 0;
		u64 m_event_limit = 100'000;
		const std::chrono::steady_clock::time_point m_origin = std::chrono::steady_clock::now();

		bool write_line(const std::string& line)
		{
			if (line.size() > max_bytes - m_bytes)
			{
				m_enabled.store(false, std::memory_order_relaxed);
				m_file.close();
				pbd_input_trace.notice("Input probe stopped at its 32 MiB byte limit.");
				return false;
			}
			if (m_file.write_checked(line.data(), line.size()) != line.size())
			{
				m_enabled.store(false, std::memory_order_relaxed);
				m_file.close();
				pbd_input_trace.error("Input probe disabled after a trace write failure.");
				return false;
			}
			m_bytes += line.size();
			return true;
		}

		input_trace_writer() noexcept
		{
			try
			{
				const auto* requested_path = pbd::configuration::current().find_native("PBD_INPUT_TRACE");
				if (!requested_path || !*requested_path)
				{
					return;
				}
				const std::filesystem::path path(requested_path);
				if (!path.is_absolute())
				{
					pbd_input_trace.error("Input probe disabled: PBD_INPUT_TRACE must be an absolute path.");
					return;
				}
				if (const char* limit = pbd::configuration::current().find("PBD_INPUT_TRACE_MAX_EVENTS"))
				{
					const std::string_view text(limit);
					const auto parsed = std::from_chars(text.data(), text.data() + text.size(), m_event_limit);
					if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || !m_event_limit || m_event_limit > 1'000'000)
					{
						pbd_input_trace.error("Input probe disabled: PBD_INPUT_TRACE_MAX_EVENTS must be 1 through 1000000.");
						return;
					}
				}
				if (!m_file.open(pbd::env::to_utf8(path), fs::write_new + fs::isfile))
				{
					pbd_input_trace.error("Input probe disabled: could not create a new trace file. Existing files are never overwritten; the parent directory must exist.");
					return;
				}
				const auto header = pbd::json::object_writer{}
				                        .string("type", "header")
				                        .integer("schema", 1)
				                        .string("source", "cellPadGetData")
				                        .string("clock", "host_steady_ns_since_probe_init")
				                        .integer("max_events", m_event_limit)
				                        .integer("max_bytes", max_bytes)
				                        .boolean("flip_count_available", false)
				                        .line();
				if (write_line(header))
				{
					m_enabled.store(true, std::memory_order_relaxed);
					pbd_input_trace.notice("Input probe enabled, capped at %u observations and 32 MiB.", m_event_limit);
				}
			}
			catch (...)
			{
				m_enabled.store(false, std::memory_order_relaxed);
				m_file.close();
				pbd_input_trace.error("Input probe disabled after a trace initialization failure.");
			}
		}

	public:
		static input_trace_writer& get()
		{
			static input_trace_writer instance;
			return instance;
		}

		bool enabled() const noexcept
		{
			return m_enabled.load(std::memory_order_relaxed);
		}

		// Call after releasing g_pad_mutex; trace disk I/O must not hold the pad lock.
		void append(const input_observation& value, s32 result) noexcept
		{
			try
			{
				std::lock_guard lock(m_mutex);
				if (!enabled())
				{
					return;
				}
				const auto host_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - m_origin).count();
				const auto optional_number = [](bool present, u64 number)
				{
					return present ? fmt::format("%u", number) : std::string("null");
				};
				const bool has_digital = value.button_count >= 4;
				const std::string line = pbd::json::object_writer{}
				                             .string("type", "pad_poll")
				                             .integer("sequence", m_sequence)
				                             .integer("host_ns", static_cast<u64>(host_ns))
				                             .value("ppu_thread", optional_number(value.has_ppu, value.ppu_id))
				                             .value("ppu_pc", optional_number(value.has_ppu, value.ppu_pc))
				                             .value("ppu_lr", optional_number(value.has_ppu, value.ppu_lr))
				                             .integer("port", value.port)
				                             .integer("data_address", value.data_address)
				                             .integer("result", static_cast<u32>(result))
				                             .value("length", value.has_length ? fmt::format("%d", value.length) : std::string("null"))
				                             .value("digital1", optional_number(has_digital, value.button_words[2]))
				                             .value("digital2", optional_number(has_digital, value.button_words[3]))
				                             .integer_array("button_words", std::span(value.button_words).first(value.button_count))
				                             .value("vblank_count", optional_number(value.has_vblank, value.vblank))
				                             .value("flip_count", "null")
				                             .value("diagnostic_tape_poll", optional_number(value.has_script_poll, value.script_poll))
				                             .line();
				if (!write_line(line))
				{
					return;
				}
				if (++m_sequence >= m_event_limit)
				{
					m_enabled.store(false, std::memory_order_relaxed);
					m_file.close();
					pbd_input_trace.notice("Input probe stopped at its %u observation limit.", m_event_limit);
				}
			}
			catch (...)
			{
				// A probe failure must not become an emulated game error.
				m_enabled.store(false, std::memory_order_relaxed);
				pbd_input_trace.error("Input probe disabled after a trace serialization or I/O failure.");
			}
		}
	};
} // namespace pbd
#endif
