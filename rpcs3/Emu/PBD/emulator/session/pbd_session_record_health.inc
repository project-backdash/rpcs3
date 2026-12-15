// Private health observation and freeze evidence for record_writer.
	void observe_health()
	{
		if (const u64 now = data.now_ns(); now >= diagnostic_next_ns)
		{
			diagnostic_next_ns = now + 1'000'000'000ull;
			refresh_diagnostic();
		}
		// Freeze probe (diagnostic, once per run): records what reads without blocking after 4 s
		// without a boundary. in_callback is read first, so the stamp is never a hold's entry.
		const bool idle = !data.in_callback.load();
		const u64 menu_poll = data.overlay_poll_ns.load();
		freeze_quiet.observe(Emu.IsPaused(), pbd::held_presentation::output().parked(),
			!idle && pbd::game_overlay::hold_live(data.now_ns(), menu_poll), data.now_ns());
		const bool battle = data.published_battle();
		if (battle)
			pbd::shader_build::renderer().mark_fight();
		const auto traffic = data.network.try_traffic();
		health_network_lock_busy = !traffic;
		const auto network_sequence = traffic ? traffic->sequence : health_network_sequence;
		if (const u64 now = data.now_ns(); traffic && (health || health_snapshot) && (now >= health_next_ns || network_sequence != health_network_sequence))
		{
			const auto captured = data.network.try_get();
			health_network_lock_busy = !captured;
			if (captured)
			{
				const auto& network = *captured;
				health_network_sequence = network.sequence;
				health_next_ns = now + 1'000'000'000ull;
				const u64 last = freeze_quiet.since(data.last_callback_ns.load());
				const auto at_us = static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(session_clock::now().time_since_epoch()).count());
				const auto details = network.enabled ? ",\"network\":" + pbd::peer_recovery::status_json(network, at_us) +
				                                           pbd::session_health::progress_json(network.progress) :
				                                       std::string{};
				const auto line = fmt::format("{\"type\":\"health\",\"schema\":1,\"sequence\":%u,\"state\":\"%s\",\"idle_ms\":%u%s}\n",
					++health_sequence, health_activity.observe(data.published.load(std::memory_order_acquire), now, battle, freeze_quiet.held(), network.recovering),
					last && now > last ? (now - last) / 1000000 : 0, details);
				if (health && health.write(line.data(), line.size()) != line.size())
					health.close();
				if (health_snapshot)
				{
					const auto page = pbd::session_health::snapshot(line);
					if (!page || health_snapshot.seek(0) != 0 || health_snapshot.write(page->data(), page->size()) != page->size())
						health_snapshot.close(); // No stale-file/PID fallback: the launcher still requires a fresh valid sequence.
				}
			}
		}
		if (const u64 last = data.last_callback_ns.load(); idle && last)
		{
			const u64 now_ns = data.now_ns();
			const u64 quiet_from = freeze_quiet.since(last);
			if (freeze_stalls.take(freeze_quiet.held(), quiet_from, now_ns))
				dump_freeze(now_ns, last);
			// The stall watch acts where the probe only records: 10 s without a boundary in battle
			// while the other PC is still heard ends the game as frozen.
			const auto now_us = static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(session_clock::now().time_since_epoch()).count());
			const auto build = pbd::shader_build::renderer().read();
			const u64 built_ns = session_ns(build.ended_ns);
			if (!stall_stopped && pbd::session_health::stalled({.idle = true, .battle = battle, .held = freeze_quiet.held(), .boundary_seen = true, .quiet_from_ns = quiet_from, .now_ns = now_ns, .peer_heard_us = data.peer_heard_us.load(std::memory_order_acquire), .now_us = now_us, .renderer_building = build.current != pbd::shader_build::kind::none, .renderer_built_ns = built_ns}))
				stall_stopped = stall_stop((now_ns - quiet_from) / 1'000'000);
		}
	}

	// A steady clock stamp on the session's axis (data.now_ns); 0 for none or before the session began.
	u64 session_ns(u64 steady_ns) const
	{
		const auto origin = static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(data.origin.time_since_epoch()).count());
		return steady_ns > origin ? steady_ns - origin : 0;
	}

	void dump_freeze(u64 now_ns, u64 last)
	{
		std::string text = fmt::format("PBD freeze probe: no tick boundary for %u ms\nfreeze_schema 4 capture read_from_outside consistency best_effort_saved_fields\n", (now_ns - last) / 1000000);
		text += fmt::format("foreign_first_writes %u source current_game_fault_counter\n", data.foreign_writes.total());
		if (health_network_lock_busy) text += "network health unavailable: lock busy\n";
		// Slot ownership transfers only complete records, even if the owner stops midway through its next publication.
		refresh_diagnostic();
		const auto& snapshot = last_diagnostic;
		text += fmt::format("Last published boundary: generation %u sequence %u next_index %u repeat_active %u correct_at %u depth %u\n",
			snapshot.generation, snapshot.sequence, snapshot.next_index, u32{snapshot.reexecution_active}, snapshot.correction_at, snapshot.correction_depth);
		if (const auto render = rsx::get_current_renderer())
		{
			text += render->pbd_freeze_state();
			text += fmt::format("progress_evidence no_session_boundary_since_ns %u observed_ns %u clock session_relative driver_call unavailable\n", last, now_ns);
			text += fmt::format("RSX %s\npacing: marker_write %u markers_missed %u frames_ended %u credits %u granted %u posted %u skip_draws %u exact %u\n",
				render->pbd_debug_state(),
				data.pacing.marker_write.load(), data.pacing.markers_missed.load(), static_cast<u32>(data.pacing.frames_ended.load()),
				static_cast<u32>(data.pacing.credits.load()), static_cast<u32>(data.pacing.granted.load()), static_cast<u32>(data.pacing.posted.load()),
				static_cast<u32>(data.pacing.skip_draws.load()), static_cast<u32>(data.pacing.exact.load()));
		}
		text += pbd::shader_build::describe(pbd::shader_build::renderer().read(), pbd::shader_build::steady_ns()) + "\n";
		text += fmt::format("load_progress source last_boundary segment %u segment_index %u matches %u in_match %u gate_segment %u ready_index_plus_one %u tested_through %u gate_open %u boundary_age_ms %u\n",
			snapshot.segment, snapshot.segment_index, snapshot.matches, u32{snapshot.in_match}, snapshot.gate_segment,
			snapshot.ready, snapshot.through, u32{snapshot.gate_open}, (now_ns - last) / 1000000);
		text += scene_records();
		text += pbd::freeze_probe::thread_records();
		text += geometry_probe();
		if (!freeze_file && !freeze_file.stopped())
		{
			const auto path = (data.directory / "freeze-probe.txt").u8string();
			freeze_file.open(std::string(path.begin(), path.end()), fs::rewrite);
		}
		const bool saved = freeze_file && freeze_file.write(text.data(), text.size()) == text.size();
		pbd_session_log.error("Freeze probe: no tick boundary for 4 s; freeze-probe.txt status %s bytes %u.", saved ? "written" : "write_failed", text.size());
		// A missing boundary establishes no cause. Keep this diagnostic observational; peer/session liveness owns failure policy.
	}

	// These adjacent scene words are read only after the freeze trigger, without a per-frame memory probe.
	static std::string scene_records()
	{
		std::array<u8, 8> words{};
		const auto read = vm::try_read_nonblocking(pbd::supported_game::scene_address, words.data(), u32{words.size()});
		if (read == vm::read_result::lock_busy)
			return std::string("scene/subscene ") + pbd::freeze_probe::lock_busy;
		if (read != vm::read_result::ok)
			return "scene unavailable subscene unavailable\n";
		return fmt::format("scene %u subscene %u source freeze_guest_read\n",
			pbd::freeze_probe::be32(words.data()), pbd::freeze_probe::be32(words.data() + 4));
	}

	// A busy registry or guest object is marked unavailable rather than blocking the freeze writer.
	static std::string geometry_probe()
	{
		namespace probe = pbd::freeze_probe;
		std::string unavailable;
		const auto read = [&]<typename Image>(u32 address, std::optional<Image>& image)
		{
			image.emplace();
			const auto status = vm::try_read_nonblocking(address, image->data(), static_cast<u32>(image->size()));
			if (status == vm::read_result::lock_busy)
				unavailable += "geometry memory 0x" + probe::word(address) + " " + probe::lock_busy;
			if (status != vm::read_result::ok)
				image.reset();
		};
		std::optional<probe::manager_image> manager;
		std::optional<probe::list_image> pending, requests;
		std::optional<probe::draw_image> draw;
		read(probe::manager_address, manager);
		read(probe::pending_address, pending);
		read(probe::request_address, requests);
		read(probe::draw_address, draw);
		std::optional<probe::semaphore_facts> semaphore;
		// This thread is not joined at abort; the id manager's shared lock keeps the semaphore
		// alive while it is walked.
		auto registry = probe::try_reader(id_manager::g_mutex);
		if (!registry) unavailable += std::string("geometry registry ") + probe::lock_busy;
		if (const auto semaphore_id = probe::semaphore_id(manager); registry && semaphore_id && !Emu.IsStopped())
			if (auto ptr = idm::check_unlocked<lv2_obj, lv2_sema>(*semaphore_id))
				[&](lv2_sema& sema)
				{
					auto object_lock = probe::try_reader(sema.mutex);
					if (!object_lock)
					{
						unavailable += std::string("geometry semaphore ") + probe::lock_busy;
						return;
					}
					probe::semaphore_facts facts{.value = sema.val.load()};
					const ppu_thread* waiter = sema.sq;
					for (; waiter && facts.waiters < 256; waiter = atomic_storage<ppu_thread*>::load(waiter->next_cpu))
						if (!facts.waiters++)
							facts.first_waiter = waiter->id;
					if (waiter) unavailable += "geometry semaphore waiters truncated at 256\n";
					semaphore = facts;
				}(*ptr);
		if (registry) registry.unlock();
		return unavailable + probe::geometry_text(manager, pending, requests, semaphore) + probe::draw_text(draw);
	}
