// configure()'s steps for what a checkpoint holds: the static pages and how they are copied, the spans never restored,
// and what the undo journal takes in or leaves out.
#include "stdafx.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/Cell/lv2/sys_prx.h"
#include "Emu/IdManager.h"
#include "Emu/PBD/core/util/pbd_env_parse.h"
#include "Emu/PBD/core/session/pbd_emulator_identity.h"
#include "Emu/PBD/core/replay/pbd_replay_capture.h"
#include "Emu/PBD/core/game/pbd_game_addresses.h"
#include "Emu/PBD/core/rollback/pbd_rewind_ranges.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"
#include "Emu/PBD/emulator/session/pbd_setup_checks.h"

#include <sstream>

using namespace pbd::session_runtime;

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

// What the session ends with when a file of spans cannot be used.
struct span_file_errors
{
	const char *path, *unreadable, *short_read, *range;
};

// The spans that a diagnostic file lists, one "hex-hex" (end exclusive) per line; '#' starts a comment.
static std::vector<std::pair<u64, u64>> read_span_file(const pbd::env::native_char* path, const span_file_errors& errors)
{
	require(std::filesystem::path(path).is_absolute(), errors.path);
	fs::file list(pbd::env::to_utf8(path), fs::read + fs::isfile);
	require(!!list && list.size() <= 65536, errors.unreadable);
	std::string text(static_cast<usz>(list.size()), '\0');
	require(list.read(text.data(), text.size()) == text.size(), errors.short_read);
	std::vector<std::pair<u64, u64>> spans;
	std::istringstream lines(text);
	std::string line;
	while (std::getline(lines, line))
	{
		if (!line.empty() && line.back() == '\r')
			line.pop_back();
		if (line.empty() || line[0] == '#')
			continue;
		u64 begin = 0, end = 0;
		require(pbd::env::parse_memory_range(std::string_view(line), begin, end), errors.range);
		spans.emplace_back(begin, end);
	}
	return spans;
}

// The pages, the byte rules and the capture rules that a player's session uses.
void pbd::rollback_session::configure_compiled_pages()
{
	const auto& configuration = m_engine->configuration;
	const auto* trace = configuration.find_native("PBD_TICK_TRACE");
	require(trace && *trace && std::filesystem::path(trace).is_absolute(), "replay_capture_requires_trace_directory");
	m_engine->checkpoint.capture_directory = std::filesystem::path(trace).parent_path();
	if (!m_engine->launch.direct())
		m_playback->replay.input_port = 2;
	auto& rules = m_engine->writes.rules;
	rules.deny.assign(game_address::undo_deny.begin(), game_address::undo_deny.end());
	// Undoing libgcm's data would rewind command-stream state the RSX already consumed; a session that cannot find
	// the segment does not start.
	const auto module_deny = loaded_module_data_span(pbd::replay_capture::undo_deny_module);
	require(module_deny.first < module_deny.second, "undo_deny_module_data_not_found");
	rules.deny.push_back(module_deny);
	pbd_session_log.notice("Undo capture never arms %s data at 0x%x-0x%x.", pbd::replay_capture::undo_deny_module.data(),
		module_deny.first, module_deny.second);
	rules.armed_io_spans.assign(game_address::checkpoint_io_allowed.begin(), game_address::checkpoint_io_allowed.end());
	// A player run uses the compiled byte policy. Diagnostic overrides require the explicit probe route.
	for (const char* key : {"PBD_TICK_PROBE_OUTPUT", "PBD_TICK_EXCLUSIONS", "PBD_TICK_UNDO_ADMIT_IO_SPANS", "PBD_TICK_UNDO_CAPTURE", "PBD_TICK_UNDO_DENY"})
	{
		const auto* value = configuration.find(key);
		require(!(value && *value), "replay_capture_policy_conflict");
	}
	const auto* admit = diagnostic_text(configuration, "PBD_TICK_UNDO_ADMIT");
	require(!(admit && *admit), "replay_capture_policy_conflict");
	start_checkpoint_pages(pbd::replay_capture::static_checkpoint_pages());
}

// The pages that the file PBD_TICK_PROBE_PAGES lists.
void pbd::rollback_session::configure_probe_pages(const pbd::env::native_char* path)
{
	const auto capture_output = m_engine->configuration.find_native("PBD_TICK_PROBE_OUTPUT");
	require(capture_output && *capture_output && std::filesystem::path(path).is_absolute() &&
				std::filesystem::path(capture_output).is_absolute(),
		"tick_probe_paths_invalid");
	const auto pages_utf8 = pbd::env::to_utf8(path);
	fs::file pages_file(pages_utf8, fs::read + fs::isfile);
	std::array<char, 8> magic{};
	u32 count = 0;
	require(!!pages_file && pages_file.read(magic.data(), 8) == 8 && !std::memcmp(magic.data(), "DRTWS001", 8) &&
				pages_file.read(&count, 4) == 4 && count && count <= 4096 && pages_file.size() == 12 + u64{count} * 4,
		"tick_probe_pages_invalid");
	std::vector<u32> pages(count);
	require(pages_file.read(pages.data(), count * 4ull) == count * 4ull, "tick_probe_pages_short");
	for (u32 i = 0; i < count; ++i)
		require(!(pages[i] & 4095) && (!i || pages[i - 1] < pages[i]), "tick_probe_pages_unsorted");
	m_engine->checkpoint.capture_directory = std::filesystem::path(capture_output);
	start_checkpoint_pages(std::move(pages));
}

void pbd::rollback_session::start_checkpoint_pages(std::vector<u32> pages)
{
	u32 helpers = 0;
	if (const auto count = m_engine->configuration.find_native("PBD_TICK_CAPTURE_THREADS"); count && *count)
		require(pbd::env::parse_u32_decimal(count, helpers), "tick_capture_threads_invalid");
	m_engine->checkpoint.pages.start(std::move(pages), std::min<u32>(helpers, 3u));
}

void pbd::rollback_session::configure_checkpoint_exclusions(bool public_capture)
{
	std::vector<std::pair<u64, u64>> exclusions;
	if (public_capture)
		for (const auto& [begin, end] : game_address::checkpoint_exclusions)
			exclusions.emplace_back(begin, end);
	if (const auto extra = m_engine->configuration.find_native("PBD_TICK_EXCLUSIONS"); extra && *extra)
	{
		// Additional never-restored spans.
		const auto listed =
			read_span_file(extra, {"tick_exclusions_path_invalid", "tick_exclusions_unreadable", "tick_exclusions_short_read", "tick_exclusions_range"});
		exclusions.insert(exclusions.end(), listed.begin(), listed.end());
		m_engine->checkpoint.exclusion_file_ranges = static_cast<u32>(listed.size());
	}
	m_engine->checkpoint.memory.build(m_engine->checkpoint.pages.addresses(), std::move(exclusions));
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
				m_engine->writes.rules.admit_rsx_io = true;
			else if (pbd::env::is(item, "foreign"))
				m_engine->writes.rules.capture_foreign = true;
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
			require(
				pbd::env::parse_memory_range(pbd::env::native_string_view(item), lo, hi) && !(lo & 4095) && !(hi & 4095), "tick_undo_admit_io_spans_invalid");
			m_engine->writes.rules.armed_io_spans.emplace_back(lo, hi);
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
		auto& spans = m_engine->writes.rules.deny;
		const auto listed =
			read_span_file(deny, {"tick_undo_deny_path_invalid", "tick_undo_deny_unreadable", "tick_undo_deny_short_read", "tick_undo_deny_range"});
		spans.insert(spans.end(), listed.begin(), listed.end());
		require(!spans.empty(), "tick_undo_deny_empty");
	}
}

void pbd::rollback_session::configure_page_set()
{
	const auto* probe_pages = m_engine->configuration.find_native("PBD_TICK_PROBE_PAGES");
	const bool probe = probe_pages && *probe_pages;
	require(!m_engine->launch.direct() || !probe, "session_policy_memory_conflict");
	const auto setting = [this](const char* key)
	{
		return m_engine->configuration.find(key);
	};
	const bool compiled = !probe && (m_engine->launch.direct() || pbd::replay_capture::requested(setting));
	if (!probe && !compiled)
		return;
	if (probe)
		configure_probe_pages(probe_pages);
	else
		configure_compiled_pages();
	configure_checkpoint_exclusions(compiled);
	configure_undo_checks();
	configure_undo_denials();
}

#endif
