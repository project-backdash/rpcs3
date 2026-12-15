// configure()'s steps for the checkpoint, probe, replay, Practice and correction switches, and the checks of the
// start state.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/Cell/lv2/sys_prx.h"
#include "Emu/IdManager.h"
#include "Emu/PBD/core/util/pbd_env_parse.h"
#include "Emu/PBD/core/session/pbd_emulator_identity.h"
#include "Emu/PBD/emulator/replay/pbd_replay_standby.h"
#include "Emu/PBD/core/replay/pbd_replay_capture.h"
#include "Emu/PBD/emulator/match/pbd_spectator_standby.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"

#if defined(_WIN32) || defined(__linux__)
// The writable segment of a loaded firmware module as whole pages [begin, end). Empty unless exactly one module of that
// name is loaded and it has exactly one such segment.
static std::pair<u64, u64> loaded_module_data_span(std::string_view module_name)
{
	std::pair<u64, u64> span{};
	u32 found = 0;
	idm::select<lv2_obj, lv2_prx>([&](u32, lv2_prx& prx)
		{
			if (module_name != prx.module_info_name)
				return;
			for (const auto& seg : prx.segs)
			{
				// A loaded PT_LOAD segment with PF_W.
				if (seg.type != 0x1 || !(seg.flags & 0x2) || !seg.size)
					continue;
				span = {seg.addr & ~u64{4095}, (u64{seg.addr} + seg.size + 4095) & ~u64{4095}};
				found++;
			}
		});
	return found == 1 ? span : std::pair<u64, u64>{};
}

void pbd::rollback_session::read_checkpoint_pages(const pbd::env::native_char* checkpoint_pages, bool public_capture)
{
	if (public_capture)
	{
		const auto* trace = m_engine->configuration.find_native("PBD_TICK_TRACE");
		require(trace && *trace && std::filesystem::path(trace).is_absolute(), "replay_capture_requires_trace_directory");
		m_engine->checkpoint.checkpoint_pages = pbd::replay_capture::static_checkpoint_pages();
		m_engine->checkpoint.capture_directory = std::filesystem::path(trace).parent_path();
		if (!m_engine->launch.direct())
			m_playback->replay.input_port = 2;
		m_engine->undo.deny.assign(game_address::undo_deny.begin(), game_address::undo_deny.end());
		// Undoing libgcm's data would rewind command-stream state the RSX already consumed; a session that cannot find
		// the segment does not start.
		const auto module_deny = loaded_module_data_span(pbd::replay_capture::undo_deny_module);
		require(module_deny.first < module_deny.second, "undo_deny_module_data_not_found");
		m_engine->undo.deny.push_back(module_deny);
		pbd_session_log.notice("Undo capture never arms %s data at 0x%x-0x%x.", pbd::replay_capture::undo_deny_module.data(),
			module_deny.first, module_deny.second);
		m_engine->undo.armed_io_spans.assign(game_address::checkpoint_io_allowed.begin(), game_address::checkpoint_io_allowed.end());
		// A player run uses the compiled byte policy. Diagnostic overrides require the explicit probe route.
		for (const char* key : {"PBD_TICK_PROBE_OUTPUT", "PBD_TICK_EXCLUSIONS", "PBD_TICK_UNDO_ADMIT_IO_SPANS", "PBD_TICK_UNDO_CAPTURE", "PBD_TICK_UNDO_DENY"})
		{
			const auto* value = m_engine->configuration.find(key);
			require(!(value && *value), "replay_capture_policy_conflict");
		}
		const auto* admit = diagnostic_text(m_engine->configuration, "PBD_TICK_UNDO_ADMIT");
		require(!(admit && *admit), "replay_capture_policy_conflict");
	}
	else
	{
		const auto capture_output = m_engine->configuration.find_native("PBD_TICK_PROBE_OUTPUT");
		require(capture_output && *capture_output && std::filesystem::path(checkpoint_pages).is_absolute() &&
					std::filesystem::path(capture_output).is_absolute(),
			"tick_probe_paths_invalid");
		const auto pages_utf8 = std::filesystem::path(checkpoint_pages).u8string();
		fs::file pages_file(std::string(pages_utf8.begin(), pages_utf8.end()), fs::read + fs::isfile);
		std::array<char, 8> magic{};
		u32 count = 0;
		require(!!pages_file && pages_file.read(magic.data(), 8) == 8 && !std::memcmp(magic.data(), "DRTWS001", 8) &&
					pages_file.read(&count, 4) == 4 && count && count <= 4096 && pages_file.size() == 12 + u64{count} * 4,
			"tick_probe_pages_invalid");
		m_engine->checkpoint.checkpoint_pages.resize(count);
		require(pages_file.read(m_engine->checkpoint.checkpoint_pages.data(), count * 4ull) == count * 4ull, "tick_probe_pages_short");
		for (u32 i = 0; i < count; ++i)
			require(!(m_engine->checkpoint.checkpoint_pages[i] & 4095) && (!i || m_engine->checkpoint.checkpoint_pages[i - 1] < m_engine->checkpoint.checkpoint_pages[i]), "tick_probe_pages_unsorted");
		m_engine->checkpoint.capture_directory = std::filesystem::path(capture_output);
	}
}

void pbd::rollback_session::configure_capture_runs()
{
	const auto count = m_engine->checkpoint.checkpoint_pages.size();
	m_engine->checkpoint.capture_tick_state = true;
	for (u32 i = 0; i < count; ++i)
	{
		if (!m_engine->checkpoint.checkpoint_runs.empty())
		{
			auto& last = m_engine->checkpoint.checkpoint_runs.back();
			if (m_engine->checkpoint.checkpoint_pages[i] == m_engine->checkpoint.checkpoint_pages[last.first] + 4096u * last.second)
			{
				last.second++;
				continue;
			}
		}
		m_engine->checkpoint.checkpoint_runs.emplace_back(i, 1u);
	}
	if (const auto helpers = m_engine->configuration.find_native("PBD_TICK_CAPTURE_THREADS"); helpers && *helpers)
	{
		u32 parsed = 0;
		require(pbd::env::parse_u32_decimal(helpers, parsed), "tick_capture_threads_invalid");
		const u32 n = std::min<u32>(parsed, 3u);
		if (n && !m_engine->checkpoint.checkpoint_pages.empty())
		{
			std::vector<copy_pool::job> jobs;
			if (!m_engine->checkpoint.checkpoint_runs.empty())
				for (const auto& run : m_engine->checkpoint.checkpoint_runs)
					jobs.push_back({m_engine->checkpoint.checkpoint_pages[run.first], u64{run.first} * 4096, run.second * 4096u});
			else
				for (usz i = 0; i < m_engine->checkpoint.checkpoint_pages.size(); i++)
					jobs.push_back({m_engine->checkpoint.checkpoint_pages[i], i * 4096ull, 4096u});
			m_engine->checkpoint.capture_pool = std::make_unique<copy_pool>();
			m_engine->checkpoint.capture_pool->start(jobs, n);
		}
	}
}

void pbd::rollback_session::configure_checkpoint_exclusions(bool public_capture)
{
	m_engine->checkpoint.memory.reset(m_engine->checkpoint.checkpoint_pages);
	for (const auto& [begin, end] : game_address::write_exclusions)
		m_engine->checkpoint.memory.exclude(begin, end, m_engine->checkpoint.checkpoint_pages);
	if (public_capture)
		for (const auto& [begin, end] : game_address::checkpoint_exclusions)
			m_engine->checkpoint.memory.exclude(begin, end, m_engine->checkpoint.checkpoint_pages);
	if (const auto extra = m_engine->configuration.find_native("PBD_TICK_EXCLUSIONS"); extra && *extra)
	{
		// Additional never-restored spans, one "hex-hex" (end exclusive) per line; '#' starts a comment.
		require(std::filesystem::path(extra).is_absolute(), "tick_exclusions_path_invalid");
		const auto extra_utf8 = std::filesystem::path(extra).u8string();
		fs::file list(std::string(extra_utf8.begin(), extra_utf8.end()), fs::read + fs::isfile);
		require(!!list && list.size() <= 65536, "tick_exclusions_unreadable");
		std::string text(static_cast<usz>(list.size()), '\0');
		require(list.read(text.data(), text.size()) == text.size(), "tick_exclusions_short_read");
		std::istringstream lines(text);
		std::string line;
		while (std::getline(lines, line))
		{
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			if (line.empty() || line[0] == '#')
				continue;
			u64 begin = 0, end = 0;
			require(pbd::env::parse_memory_range(std::string_view(line), begin, end), "tick_exclusions_range");
			m_engine->checkpoint.memory.exclude(begin, end, m_engine->checkpoint.checkpoint_pages);
			m_engine->checkpoint.exclusion_file_ranges++;
		}
	}
}

void pbd::rollback_session::configure_undo_checks()
{
	if (const auto admit = diagnostic_switch(m_engine->configuration, "PBD_TICK_UNDO_ADMIT"); admit && *admit)
	{
		// Allow undo classes refused by default ("rsx_io", "foreign"; comma separated).
		const pbd::env::native_string text(admit);
		for (usz start = 0; start <= text.size();)
		{
			const usz comma = std::min(text.find(L',', start), text.size());
			const pbd::env::native_string item = text.substr(start, comma - start);
			if (pbd::env::is(item, "rsx_io"))
				m_engine->undo.admit_rsx_io = true;
			else if (pbd::env::is(item, "foreign"))
				m_engine->fault.capture_foreign = true; // write-fault capture: also save pages first written by other threads
			else
				require(false, "tick_undo_admit_invalid");
			start = comma + 1;
		}
	}
	if (const auto spans = m_engine->configuration.find_native("PBD_TICK_UNDO_ADMIT_IO_SPANS"); spans && *spans)
	{
		const pbd::env::native_string text(spans);
		for (usz start = 0; start < text.size();)
		{
			const usz comma = std::min(text.find(L',', start), text.size());
			const pbd::env::native_string item = text.substr(start, comma - start);
			u64 lo = 0, hi = 0;
			require(pbd::env::parse_memory_range(pbd::env::native_string_view(item), lo, hi) && !(lo & 4095) && !(hi & 4095), "tick_undo_admit_io_spans_invalid");
			m_engine->undo.armed_io_spans.emplace_back(lo, hi);
			start = comma + 1;
		}
	}
	// A page set always means write-fault capture; the switch Practice sets names it.
	if (const auto capture = m_engine->configuration.find_native("PBD_TICK_UNDO_CAPTURE"); capture && *capture)
		require(switch_is(capture, "fault"), "tick_undo_capture_invalid");
}

void pbd::rollback_session::configure_undo_denials()
{
	if (const auto deny = m_engine->configuration.find_native("PBD_TICK_UNDO_DENY"); deny && *deny)
	{
		// Diagnostic undo deny spans, same "hex-hex" format as PBD_TICK_EXCLUSIONS.
		require(std::filesystem::path(deny).is_absolute(), "tick_undo_deny_path_invalid");
		const auto deny_utf8 = std::filesystem::path(deny).u8string();
		fs::file list(std::string(deny_utf8.begin(), deny_utf8.end()), fs::read + fs::isfile);
		require(!!list && list.size() <= 65536, "tick_undo_deny_unreadable");
		std::string text(static_cast<usz>(list.size()), '\0');
		require(list.read(text.data(), text.size()) == text.size(), "tick_undo_deny_short_read");
		std::istringstream lines(text);
		std::string line;
		while (std::getline(lines, line))
		{
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			if (line.empty() || line[0] == '#')
				continue;
			u64 begin = 0, end = 0;
			require(pbd::env::parse_memory_range(std::string_view(line), begin, end), "tick_undo_deny_range");
			m_engine->undo.deny.emplace_back(begin, end);
		}
		require(!m_engine->undo.deny.empty(), "tick_undo_deny_empty");
	}
}

void pbd::rollback_session::configure_page_set()
{
	const auto* checkpoint_pages = m_engine->configuration.find_native("PBD_TICK_PROBE_PAGES");
	require(!m_engine->launch.direct() || !(checkpoint_pages && *checkpoint_pages), "session_policy_memory_conflict");
	const bool public_capture = !(checkpoint_pages && *checkpoint_pages) &&
	                            (m_engine->launch.direct() || pbd::replay_capture::requested([this](const char* key)
																  {
																	  return m_engine->configuration.find(key);
																  }));
	if ((checkpoint_pages && *checkpoint_pages) || public_capture)
	{
		read_checkpoint_pages(checkpoint_pages, public_capture);
		configure_capture_runs();
		configure_checkpoint_exclusions(public_capture);
		m_engine->checkpoint.memory.prepare(m_engine->checkpoint.checkpoint_pages);
		configure_undo_checks();
		configure_undo_denials();
	}
}

#endif
