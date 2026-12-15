#include "stdafx.h"
#include "Emu/PBD/emulator/session/pbd_diagnostic_output.h"
#include "pbd_function_hook_state.h"
#include <stdexcept>
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_json.h"

namespace pbd::fn_hook
{
	using namespace detail;
	namespace
	{
		struct hook_report
		{
			config& c;
			const std::filesystem::path& directory;
			bool timeline;
			pbd::json::object_writer summary;
			std::string fences, draws;
			void publish(const std::u8string& path, std::string_view text)
			{
				const std::string name(path.begin(), path.end());
				pbd::diagnostic_output out(name, fs::rewrite);
				if (!out)
					throw std::runtime_error(fmt::format("cannot open %s", name));
				if (out.write(text.data(), text.size()) != text.size())
					throw std::runtime_error(fmt::format("short write to %s", name));
			}

			void events()
			{
				std::string text = timeline ? "address,tick,replay,skipped,ns,reg0,reg1,cyc\n" : "address,tick,replay,skipped,ns,reg0,reg1\n";
				const auto rows = c.probe.rows();
				text.reserve(rows.size() * 64 + 256);
				for (const auto& r : rows)
				{
					fmt::append(text, "0x%x,%u,%u,%u,%u,0x%x,0x%x", r.address, r.tick, r.flags & 1u, (r.flags >> 1) & 1u, r.ns, r.reg0, r.reg1);
					if (timeline)
						fmt::append(text, ",%u", r.cyc);
					text += '\n';
				}
#ifdef PBD_DIAGNOSTIC_BUILD
				// PBD_PPU_JIT_MAP=1 (or the owner timeline): host entry -> guest address map of the recompiled PPU code, so a
				// host sampling profile can be attributed to guest functions.
				if (timeline || parse_number("PBD_PPU_JIT_MAP", 0) == 1)
				{
					const auto jpath = (directory / "ppu-jit-map.csv").u8string();
					::pbd_dump_ppu_jit_map(std::string(jpath.begin(), jpath.end()));
				}
#endif
				const auto path = (directory / "fn-probe.csv").u8string();
				publish(path, text);
#ifdef PBD_DIAGNOSTIC_BUILD
				if (timeline)
				{
					// Owner timeline: ns on the steady clock's epoch; fn-probe ns = ns - origin_steady_ns.
					const auto rows = pbd::owner_timeline::rows();
					std::string tl = "kind,a,ns,b,c\n";
					tl.reserve(rows.size() * 40 + 64);
					for (const auto& e : rows)
						fmt::append(tl, "%u,0x%x,%u,%u,%d\n", e.kind, e.a, e.ns, e.b, static_cast<s64>(e.c));
					const auto tpath = (directory / "owner-timeline.csv").u8string();
					publish(tpath, tl);
				}
#endif
			}

			// A JSON array of guest addresses as "0x..." strings.
			template <typename Addresses>
			static std::string address_list(const Addresses& addresses)
			{
				std::string out = "[";
				for (u32 a : addresses)
					fmt::append(out, "%s\"0x%x\"", out.size() > 1 ? "," : "", a);
				return out + ']';
			}

			static std::string triple(const std::array<u64, 4>& counts)
			{
				return fmt::format("[%u,%u,%u]", counts[1], counts[2], counts[3]);
			}

			void base_summary()
			{
				const auto& sites = c.tasks.sites();
				std::string dispatch = "[";
				for (const auto& d : sites)
					fmt::append(dispatch, "%s\"0x%x:%x\"", dispatch.size() > 1 ? "," : "", d.first, d.second);
				dispatch += ']';
				summary.integer("origin_steady_ns", c.probe.origin_steady_ns())
					.integer("tsc_freq", utils::get_tsc_freq())
					.boolean("owner_timeline", timeline)
					.integer("owner_timeline_used", pbd::owner_timeline::recorded())
					.integer("owner_timeline_dropped", pbd::owner_timeline::dropped())
					.integer("calls", c.probe.calls())
					.integer("skips", c.probe.skips())
					.integer("skip_ignored", c.probe.ignored_skips())
					.integer("skip_vetoed", c.skip_vetoed)
					.integer("gate_player_skipped", c.gate_player_skipped)
					.integer("gate_player_vetoed", c.gate_player_vetoed)
					.integer("gate_player_live_calls", c.gate_player_live_calls)
					.value("gate_player_live_would_veto", triple(c.gate_player_live_would_veto))
					.value("gate_player_veto_reason", triple(c.gate_player_veto_reason))
					.integer("gate_player_first_live_veto_tick", static_cast<s32>(c.gate_player_first_live_veto_tick))
					.integer("gate_stage_skipped", c.gate_stage_skipped)
					.integer("gate_stage_vetoed", c.gate_stage_vetoed)
					.integer("gate_stage_live_mode2", c.gate_stage_live_mode2)
					.integer("test_stage_camera_forced", test_counts().stage_camera_forced)
					.integer("gate_stage_first_mode2_tick", static_cast<s32>(c.gate_stage_first_mode2_tick))
					.integer("gate_effects_skipped", c.gate_effects_skipped)
					.integer("gate_effects_vetoed", c.gate_effects_vetoed)
					.integer("gate_effects_live_calls", c.gate_effects_live_calls)
					.value("gate_effects_live_would_veto", triple(c.gate_effects_live_would_veto))
					.value("gate_effects_veto_reason", triple(c.gate_effects_veto_reason))
					.integer("foreign", c.probe.foreign_calls())
					.integer("events", c.probe.size())
					.boolean("overflow", c.probe.overflowed())
					.value("probes", address_list(c.observed_sites))
					.value("skippable", address_list(c.skippable))
					.value("skip", address_list(c.skip))
					.value("skip_tasks", address_list(c.tasks.skippable_tasks()))
					.value("dispatch", dispatch)
					.string("task_dispatch", fmt::format("0x%x", sites.empty() ? 0u : sites[0].first))
					.value("regs", fmt::format("[%d,%d]", c.probe.register0(), c.probe.register1()))
					.string("rng_repair", fmt::format("0x%x", random_runtime().rng_repair))
					.integer("rng_recorded", random_runtime().rng_recorded)
					.integer("rng_applied", random_runtime().rng_applied)
					.integer("rng_missing", random_runtime().rng_missing)
					.string("variant", c.tag);
			}

			void fence_summary()
			{
				for (const auto& f : random_runtime().fence)
					fmt::append(fences, "%s\"0x%x:0x%x\"", fences.empty() ? "" : ",", f.first, f.second);
				for (u32 n = 0; n < 66; n++)
					if (random_runtime().fence_draws[n])
						fmt::append(draws, "%s\"%u\":%u", draws.empty() ? "" : ",", n, random_runtime().fence_draws[n]);
				summary.integer("keyed_in_replay", keyed_in_replay.load()).integer("thread_detaches", thread_detaches.load());
			}

			void voice_summary()
			{
				const auto test = test_counts();
				const auto& voice = voice_runtime();
				summary.integer("voice_test_delay_us", test.voice_delay_us)
					.integer("voice_test_delays", test.voice_delays)
					.integer("voice_test_stale", test.voice_stale)
					.integer("voice_test_rendezvous_us", test.rendezvous_us)
					.integer("voice_test_rendezvous_tick", test.rendezvous_tick)
					.integer("voice_test_rendezvous_entered", test.rendezvous_entered)
					.integer("voice_test_rendezvous_released", test.rendezvous_released)
					.boolean("voice_lock", voice.lock)
					.integer("voice_claims", voice.claims.load())
					.integer("voice_contentions", voice.contentions.load())
					.integer("voice_timeouts", voice.timeouts.load())
					.integer("voice_faults", voice.faults.load())
					.integer("voice_fail_stops", voice.fail_stops.load())
					.integer("voice_restores", voice.restores.load())
					.integer("voice_restore_refused", voice.restore_refused.load())
					.integer("voice_activity", voice.activity.load())
					.boolean("voice_fatal_timeout", voice.fatal_timeout)
					.integer("voice_fatal_deadline_ms", voice.fatal_deadline_ms)
					.boolean("voice_fatal_armed", voice.fatal_armed.load())
					.integer("voice_fatal_thread", voice.fatal_thread.load())
					.string("voice_fatal_instruction", fmt::format("0x%x", voice.fatal_instruction.load()))
					.integer("voice_fatal_outcomes", voice.fatal_outcomes.load())
					.integer("voice_fatal_late_events", voice.fatal_late_events.load())
					.integer("voice_fatal_watchdog_exits", voice.fatal_watchdog_exits.load())
					.boolean("voice_test_drop_main_stop", test.drop_main_stop)
					.integer("voice_main_stop_dropped", test.main_stops_dropped)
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
						.boolean("voice_foreign_events_overflow", voice.foreign_sequence > voice.foreign_events.size());
					std::string events = "{\"schema\":1,\"events\":[";
					for (const auto& e : voice.foreign_events)
						fmt::append(events, "%s{\"sequence\":%u,\"thread\":%u,\"tick\":%u,\"replay\":%u,\"kind\":\"%s\",\"slot\":%u}", e.sequence == 1 ? "" : ",", e.sequence, e.thread, e.tick, e.replay, e.kind ? "leave" : "enter", e.slot);
					events += "]}\n";
					const auto marker_path = (directory / "voice-foreign-claims.json").u8string();
					publish(marker_path, events);
				}
			}

			void render_summary()
			{
				const auto frame_tags = pbd::frame_presentation::frame_tags.snapshot();
				summary.boolean("skip_guard", c.skip_guard)
					.boolean("skip_guard_record", c.skip_guard_record)
					.boolean("frame_tags_enabled", pbd::frame_presentation::queue_tags_enabled())
					.integer("frame_tags_produced", frame_tags.produced)
					.integer("frame_tags_consumed", frame_tags.consumed)
					.integer("frame_tags_faults", frame_tags.faults)
					.integer("frame_tags_pending", frame_tags.pending)
					.integer("frame_tags_unaligned", frame_tags.unaligned)
					.integer("frame_tags_overwrites", frame_tags.overwrites)
					.boolean("frame_tags_aligned", frame_tags.aligned)
					.string("frame_tags_identity", "fifo_command_address")
					.boolean("skip_guard_subset", c.skip_guard_subset)
					.value("skip_guard_entries", address_list(c.guard_entries))
					.value("fence", '[' + fences + ']')
					.integer("fence_opened", random_runtime().fence_opened)
					.integer("fence_restored", random_runtime().fence_restored)
					.integer("fence_idle", random_runtime().fence_idle)
					.integer("fence_faults", random_runtime().fence_faults)
					.value("fence_draws", '{' + draws + '}')
					.integer("test_early_flushes", c.early_flushes)
					.integer("test_early_flush_refused", c.early_flush_refused);
			}

			void write_summary()
			{
				const auto spath = (directory / "fn-probe-summary.json").u8string();
				publish(spath, summary.line());
			}

			void skip_guard()
			{
				if (c.skip_guard_record)
				{
					pbd::json::object_writer decisions, entries;
					for (u32 i = 0; i < skip_guard_history::count; i++)
						decisions.integer(skip_guard_history::names[i], c.guard_history.decisions[i]);
					for (const auto& [entry, n] : c.guard_history.skipped_entries)
						entries.integer(fmt::format("0x%x", entry), n);
					const auto text = pbd::json::object_writer{}
					                      .integer("schema", 1)
					                      .boolean("enabled", c.skip_guard)
					                      .string("key", "tick,entry,LR,task_or_object_r3")
					                      .integer("history_ticks", 256)
					                      .value("eligible", address_list(c.guard_entries))
					                      .value("decisions", decisions.text())
					                      .value("skipped_entries", entries.text())
					                      .integer("live_calls", c.guard_history.live_calls)
					                      .integer("overflows", c.guard_history.overflows)
					                      .integer("abandoned", c.guard_history.abandoned)
					                      .boolean("test_taint", test_counts().skip_guard_taint)
					                      .boolean("test_missing", test_counts().skip_guard_missing)
					                      .line();
					const auto path = (directory / "fn-skip-guard.json").u8string();
					publish(path, text);
				}
			}

			void random_audit()
			{
				if (!random_runtime().rng_audit.empty())
				{
					std::string rows;
					for (const auto& [key, s] : random_runtime().audit_stats)
						fmt::append(rows, "%s{\"entry\":\"0x%x\",\"match\":%u,\"calls\":%u,\"matched\":%u,\"unmatched\":%u,\"advanced\":%u,\"steps\":%u,\"max_steps\":%u,\"drew_rand\":%u,\"drew_lcg\":%u,\"drew_mt\":%u,\"first_advanced_tick\":%d}",
							rows.empty() ? "" : ",\n", key.first, key.second, s.calls, s.matched, s.unmatched, s.advanced, s.steps, s.max_steps, s.drew_rand, s.drew_lcg, s.drew_mt,
							s.first_advanced_tick == ~0u ? -1 : static_cast<s32>(s.first_advanced_tick));
					std::string returns;
					for (const auto& [entry, set] : random_runtime().audit_returns)
					{
						std::string list;
						for (u32 a : set)
							fmt::append(list, "%s\"0x%x\"", list.empty() ? "" : ",", a);
						fmt::append(returns, "%s\"0x%x\":[%s]", returns.empty() ? "" : ",", entry, list);
					}
					pbd::json::object_writer mt;
					for (const auto& [caller, n] : random_runtime().mt_in_fight)
						mt.integer(fmt::format("0x%x", caller), n);
					const auto text = pbd::json::object_writer{}
					                      .value("audit", "[\n" + rows + "\n]")
					                      .value("returns", '{' + returns + '}')
					                      .integer("overflow", random_runtime().audit_overflow)
					                      .integer("unreadable", random_runtime().audit_unreadable)
					                      .integer("open_at_end", random_runtime().audit_stack.size())
					                      .value("mt_in_fight", mt.text())
					                      .line();
					const auto apath = (directory / "fn-rng-audit.json").u8string();
					publish(apath, text);
				}
			}
		};
	} // namespace

#ifdef PBD_DIAGNOSTIC_BUILD
	detail::hook_test_counts detail::test_counts() noexcept
	{
		const auto& t = cfg().test;
		return {t.voice_delay_us, t.voice_delays.load(), t.voice_stale.load(), t.rendezvous_us, t.rendezvous_entered.load(),
			t.rendezvous_released.load(), t.rendezvous_tick, t.drop_main_stop, t.main_stops_dropped.load(), t.stage_camera_forced,
			t.skip_guard_taint, t.skip_guard_missing};
	}
#endif

	void write_report(const std::filesystem::path& given) noexcept
	{
		auto& c = cfg();
		if (!requested())
			return;
		if (!c.probe.begin_report())
			return;
		// Reports are attempted once after execution. Failure is retained and logged, without retrying guest work.
		try
		{
			const auto directory = given.empty() ? pbd::configuration::current().path("PBD_ORDINARY_OUTPUT") : given;
			if (!directory.is_absolute())
				throw std::runtime_error("probe report requires an absolute output directory");
			hook_report report{c, directory, pbd::owner_timeline::enabled};
			report.events();
			report.base_summary();
			report.fence_summary();
			report.voice_summary();
			report.render_summary();
			report.write_summary();
			report.skip_guard();
			report.random_audit();
			c.probe.finish_report(true);
		}
		catch (const std::exception& error)
		{
			c.probe.finish_report(false);
			pbd_fn_log.error("Requested probe report failed: %s", error.what());
		}
		catch (...)
		{
			c.probe.finish_report(false);
			pbd_fn_log.error("Requested probe report failed during publication.");
		}
	}
} // namespace pbd::fn_hook
