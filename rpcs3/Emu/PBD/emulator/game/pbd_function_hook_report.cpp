#include "stdafx.h"
#include "Emu/PBD/emulator/session/pbd_diagnostic_output.h"
#include "Emu/PBD/emulator/diagnostics/pbd_function_hook_experiments.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/session/pbd_supported_title.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Emu/PBD/emulator/display/pbd_frame_presentation.h"
#include "util/sysinfo.hpp"

#include <stdexcept>

namespace pbd::fn_hook
{
	using namespace detail;
	namespace
	{
		struct hook_report
		{
			const config& c;
			const std::filesystem::path& directory;
			pbd::json::object_writer summary;

			void publish(const char* file, std::string_view text)
			{
				const auto name = pbd::env::to_utf8(directory / file);
				pbd::diagnostic_output out(name, fs::rewrite);
				if (!out)
					throw std::runtime_error(fmt::format("cannot open %s", name));
				if (out.write(text.data(), text.size()) != text.size())
					throw std::runtime_error(fmt::format("short write to %s", name));
			}

			void events()
			{
				std::string text = "address,tick,replay,skipped,ns,reg0,reg1\n";
				const auto rows = recorded.probe.rows();
				text.reserve(rows.size() * 64 + 256);
				for (const auto& r : rows)
					fmt::append(text, "0x%x,%u,%u,%u,%u,0x%x,0x%x\n", r.address, r.tick, r.flags & 1u, (r.flags >> 1) & 1u, r.ns, r.reg0, r.reg1);
				publish("fn-probe.csv", text);
			}

			void base_summary()
			{
				summary.integer("origin_steady_ns", recorded.probe.origin_steady_ns())
					.integer("tsc_freq", utils::get_tsc_freq())
					.integer("calls", recorded.probe.calls())
					.integer("skips", recorded.probe.skips())
					.integer("skip_vetoed", recorded.skip_vetoed)
					.integer("gate_player_skipped", recorded.gate_player_skipped)
					.integer("gate_player_vetoed", recorded.gate_player_vetoed)
					.value("gate_player_veto_reason", verdict_counts(recorded.gate_player_veto_reason))
					.integer("gate_stage_skipped", recorded.gate_stage_skipped)
					.integer("gate_stage_vetoed", recorded.gate_stage_vetoed)
					.integer("foreign", recorded.probe.foreign_calls())
					.integer("events", recorded.probe.size())
					.boolean("overflow", recorded.probe.overflowed())
					.value("probes", address_list(c.observed_sites))
					.value("skippable", address_list(c.skippable))
					.value("skip", address_list(c.skip))
					.string("variant", c.tag)
					.integer("thread_detaches", thread_detaches.load())
					.integer("replayed_mob_seeds", random_runtime().replayed_mob_seeds)
					.integer("replayed_stage_seeds", random_runtime().replayed_stage_seeds)
					.integer("replayed_match_seeds", random_runtime().replayed_match_seeds);
			}

			void voice_summary()
			{
				const auto& voice = voice_runtime();
				summary.boolean("voice_lock", voice.lock)
					.integer("voice_claims", voice.claims.load())
					.integer("voice_contentions", voice.contentions.load())
					.integer("voice_timeouts", voice.timeouts.load())
					.integer("voice_faults", voice.faults.load())
					.integer("voice_fail_stops", voice.fail_stops.load())
					.integer("voice_restores", voice.restores.load())
					.integer("voice_restore_refused", voice.restore_refused.load())
					.integer("voice_activity", voice.activity.load())
					.integer("voice_restore_waits", voice.restore_waits.load())
					.integer("voice_foreign_claim_rewound", voice.foreign_claim_rewound.load())
					.integer("voice_balance_errors", voice.balance_errors.load());
				{
					std::lock_guard lock(voice_runtime().lease_mutex);
					const auto& health = voice.health;
					summary.boolean("voice_allocation_monitor", true)
						.integer("voice_allocation_successes", health.successes)
						.integer("voice_allocation_failures", health.failures)
						.integer("voice_allocation_max_failure_streak", health.max_streak)
						.integer("voice_pool_exhaustions", health.exhausted)
						.integer("voice_foreign_active", voice.foreign_active)
						.integer("voice_foreign_sequence", voice.foreign_sequence)
						.integer("voice_foreign_last_tick", voice.foreign_last.tick);
				}
			}

			void render_summary()
			{
				const auto frame_tags = pbd::frame_presentation::frame_tags.snapshot();
				summary.boolean("frame_tags_enabled", pbd::frame_presentation::queue_tags_enabled())
					.integer("frame_tags_produced", frame_tags.produced)
					.integer("frame_tags_consumed", frame_tags.consumed)
					.integer("frame_tags_faults", frame_tags.faults)
					.integer("frame_tags_pending", frame_tags.pending)
					.integer("frame_tags_unaligned", frame_tags.unaligned)
					.integer("frame_tags_overwrites", frame_tags.overwrites)
					.boolean("frame_tags_aligned", frame_tags.aligned)
					.string("frame_tags_identity", "fifo_command_address")
					.integer("test_early_flushes", recorded.early_flushes)
					.integer("test_early_flush_refused", recorded.early_flush_refused);
			}
		};
	} // namespace

	std::string detail::address_list(std::span<const u32> addresses)
	{
		std::string out = "[";
		for (u32 a : addresses)
			fmt::append(out, "%s\"0x%x\"", out.size() > 1 ? "," : "", a);
		return out + ']';
	}

	std::string detail::verdict_counts(const std::array<u64, 4>& counts)
	{
		return fmt::format("[%u,%u,%u]", counts[1], counts[2], counts[3]);
	}

	void write_report(const std::filesystem::path& given) noexcept
	{
		const auto* settings = recorded.settings.load(std::memory_order_acquire);
		if (!settings || !supported_title::running() || !settings->configured().requested())
			return;
		auto& probe = recorded.probe;
		if (!probe.begin_report())
			return;
		// Reports are attempted once after execution. Failure is retained and logged, without retrying guest work.
		try
		{
			const auto directory = given.empty() ? pbd::configuration::current().path("PBD_ORDINARY_OUTPUT") : given;
			if (!directory.is_absolute())
				throw std::runtime_error("probe report requires an absolute output directory");
			hook_report report{*settings, directory};
			report.events();
			report.base_summary();
			report.voice_summary();
			report.render_summary();
			hook_experiments::write_summary(*settings, report.summary);
			report.publish("fn-probe-summary.json", report.summary.line());
			for (const auto& [file, text] : hook_experiments::reports(*settings))
				report.publish(file, text);
			probe.finish_report(true);
		}
		catch (const std::exception& error)
		{
			probe.finish_report(false);
			pbd_fn_log.error("Requested probe report failed: %s", error.what());
		}
		catch (...)
		{
			probe.finish_report(false);
			pbd_fn_log.error("Requested probe report failed during publication.");
		}
	}
} // namespace pbd::fn_hook
