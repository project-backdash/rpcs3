#pragma once

#include "Emu/PBD/core/util/pbd_env_parse.h"
#include "Emu/PBD/core/session/pbd_stop_request.h"
#include "Emu/PBD/core/util/pbd_json.h"

namespace pbd::session_runtime
{
	struct peer_configuration
	{
		rollback_engine& engine;
		peer_match& match;
		replay_playback& playback;
		practice_state& practice;
		const match_bind::configuration* bound;

		void run()
		{
			// Nothing of a previous set's delay stays in the menu or the status line, in this run or a held game's next.
			pbd::set_delay::reset();
			if (configure_standby())
				return;

			if (const auto role = engine.configuration.find_native("PBD_PEER_ROLE"); bound || (role && *role))
			{
				// Two-peer mode: owned port from the local input script or device, the other over UDP.

				configure_history();
				// PBD_PEER_ADDRESS: the other peer's IPv4 address or bare IPv6 literal; loopback when absent.
				configure_identity();
				configure_route();
				configure_delay();
				configure_delay_rules();
				configure_input_policy();
				configure_throw_break();
				refresh_delay_floor(match.peer, engine.throw_break);
				publish_delay_board(match);
				configure_socket();
				open_transport_records();
				engine.correction.active = true;
				match.peer.enabled = true;
			}
		}

		// The throw break rule needs the phase delay and needs a received word to count once it arrives
		// (PBD_PEER_USE_ARRIVED), or a lockstep boundary would wait for itself.
		void configure_throw_break()
		{
			const auto value = bound ? pbd::throw_break::setting::off : pbd::throw_break::read_setting(engine.configuration.find("PBD_THROW_BREAK"));
			require(value != pbd::throw_break::setting::invalid, "throw_break_switch_invalid");
			const auto tech = bound ? pbd::throw_break::setting::off : pbd::throw_break::read_setting(diagnostic_text(engine.configuration, "PBD_THROW_BREAK_TECH_ROLLS"));
			require(tech != pbd::throw_break::setting::invalid, "throw_break_switch_invalid");
			engine.throw_break.configure_peer(value, tech, match.peer.phase_delay && match.peer.use_arrived,
				match.peer.delay_auto || match.peer.seat_delay ? std::nullopt : std::optional<u32>{match.peer.input_delay},
				bound ? std::optional<bool>{bound->throw_break.value_or(false)} : std::nullopt);
			// Both seats' delays are known here from the handshake, so both PCs set the same pair before any match starts,
			// whichever seat opens through the announcement.
			if (match.peer.seat_delay)
				engine.throw_break.apply_delays(match.peer.role, own_delay(), match.peer.opponent_delay);
		}

		// This seat's agreed delay: a fixed delay below 4 opens at 4 and takes this value at the opening apply.
		u32 own_delay() const noexcept
		{
			return match.peer.delay_forced >= 0 ? static_cast<u32>(match.peer.delay_forced) : match.peer.input_delay;
		}

		bool configure_standby()
		{
			if (const auto root = engine.configuration.find_native("PBD_MATCH_STANDBY_CHANNEL"); root && *root && !bound)
			{
				const auto absent = [this](const char* name)
				{
					const auto value = engine.configuration.find_native(name);
					return !value || !*value;
				};
				require(engine.session.enabled && engine.round_lifecycle && engine.session.digests.enabled && engine.session.start_skip &&
							engine.session.gate.enabled && engine.battle_clock.version == 2 && !engine.checkpoint.ring.empty() &&
							!practice.rewind && !practice.dummy.enabled && !playback.replay.session_replay &&
							!diagnostic_hooks::experiment_active(engine) && !engine.checkpoint.late_index && !engine.session.seed_set &&
							absent("PBD_PEER_ROLE") && absent("PBD_SET_CHANNEL") && absent("PBD_SPECTATOR_CHANNEL") &&
							!pbd_direct_match::requested(),
					"match_standby_policy_invalid");
				require(switch_is(engine.configuration.find_native("PBD_PEER_AUTH_REQUIRED"), "1") && pbd::peer_key_pipe::inherited_descriptor(), "match_standby_auth_required");
				const std::filesystem::path directory(root);
				const auto stop = engine.configuration.find_native("PBD_STOP_FILE");
				require(directory.is_absolute() && std::filesystem::is_directory(directory) &&
							!std::filesystem::exists(directory / "match-bind.json") && !std::filesystem::exists(directory / "match-standby.json"),
					"match_standby_directory_invalid");
				require(stop && *stop && std::filesystem::path(stop).is_absolute(), "match_standby_stop_file_required");
				match.lobby.match_standby = directory;
				engine.correction.active = true;
				engine.history.session_continuous = engine.history.session_history_rolling = true;
				engine.trace = std::make_unique<pbd::session_runtime::trace_buffer>();
				engine.history.extend(engine.extent(), playback.match_replay.requested);
				return true;
			}
			return false;
		}

		void configure_history()
		{
			// Practice is parsed first, so its own local-session check cannot see a peer configured here; refused here
			// instead, since the Practice dummy writes the other port's word and would change what a peer receives.
			require(!practice.rewind && !practice.dummy.enabled, "peer_forbids_practice");
			match.peer.role = bound ? bound->role : number("PBD_PEER_ROLE");
			match.peer.delay = number("PBD_PEER_DELAY");
			// Prediction bound: how far the local peer runs ahead of the first unusable remote tick before holding.
			if (bound && bound->prediction_bound)
				match.peer.max_prediction = *bound->prediction_bound;
			else if (const auto value = engine.configuration.find_native("PBD_PEER_MAX_PREDICTION"); value && *value)
				match.peer.max_prediction = number("PBD_PEER_MAX_PREDICTION");
			else
				match.peer.max_prediction = static_cast<u32>(engine.checkpoint.ring.size() - 1);
			match.peer.link.local_port = bound ? bound->local_port : number("PBD_PEER_LOCAL_PORT");
			match.peer.link.remote_port = bound ? bound->remote_port : number("PBD_PEER_REMOTE_PORT");
			// The window stays open from the direct policy's start. A player build starts a peer only under that policy; a
			// diagnostic build also takes the legacy window switches.
			match.peer.window_begin = pbd::session_policy::roll_begin;
			require(engine.launch.direct() || diagnostic_hooks::configure_legacy_peer_window(engine, match), "peer_parameter_missing");
			require(!engine.checkpoint.ring.empty() && !diagnostic_hooks::experiment_active(engine) && !engine.checkpoint.late_index, "peer_requires_ring_without_rolling");
			require(match.peer.max_prediction >= match.peer.delay && match.peer.max_prediction < engine.checkpoint.ring.size(), "peer_max_prediction_invalid");
			require(match.peer.role <= 1 && match.peer.delay >= 1 && match.peer.delay + 1 < engine.checkpoint.ring.size() && engine.checkpoint.ring.size() <= 9 &&
						match.peer.link.local_port >= 1024 && match.peer.link.local_port <= 65535 && match.peer.link.remote_port >= 1024 && match.peer.link.remote_port <= 65535 &&
						match.peer.window_begin > engine.checkpoint.tick_hold_index + 1 + match.peer.delay,
				"peer_parameters_invalid");
			engine.history.session_continuous = !diagnostic_hooks::peer_window_end(engine);
			require(!engine.history.session_continuous || engine.session.enabled, "continuous_peer_requires_session");
			engine.history.session_history_rolling = engine.session.enabled && (engine.history.session_continuous || engine.extent() > max_updates);
			if (engine.history.session_continuous && !engine.trace)
				engine.trace = std::make_unique<pbd::session_runtime::trace_buffer>();
			require(engine.session.enabled || engine.extent() <= max_updates, "long_history_requires_session");
			if (engine.history.session_history_rolling)
				engine.history.extend(engine.extent(), playback.match_replay.requested);
		}

		void configure_identity()
		{
			if (bound)
				match.peer.session = bound->session;
			else if (const auto session = engine.configuration.find_native("PBD_PEER_SESSION"); session && *session)
			{
				u32 value = 0;
				require(pbd::env::parse_u32_decimal(session, value), "peer_session_invalid");
				match.peer.session = static_cast<u32>(value);
			}
			if (const auto required = engine.configuration.find_native("PBD_PEER_AUTH_REQUIRED"); required && *required)
			{
				require(switch_is(required, "1"), "peer_auth_contract_invalid");
				match.peer.link.key_pipe = pbd::peer_key_pipe::inherited_descriptor();
				require(match.peer.link.key_pipe.has_value(), "peer_auth_pipe_invalid");
				match.peer.link.auth_set_id = bound ? bound->set_id : match.peer.link.key_pipe->initial_set_id;
				require(pbd::peer_key_pipe::install(match.peer.link.auth, *match.peer.link.key_pipe, match.peer.role, match.peer.session, match.peer.link.auth_set_id), "peer_auth_key_unavailable");
			}
			const auto* address = engine.configuration.find_native("PBD_PEER_ADDRESS");
			if (bound || (address && *address))
			{
				const pbd::env::native_string text = bound ? pbd::env::native_string(bound->address.begin(), bound->address.end()) : address;
				require(text.size() + 1 < match.peer.link.address.size(), "peer_address_too_long");
				match.peer.link.address.fill(0);
				for (usz i = 0; i < text.size(); i++)
				{
					require(text[i] > 0 && text[i] < 128, "peer_address_not_ascii");
					match.peer.link.address[i] = static_cast<char>(text[i]);
				}
			}
		}

		void configure_route()
		{
			// Live controller input, on when the launcher passes PBD_PEER_LIVE=1 (it does for direct sessions); peer mode only.
			if (switch_is(engine.configuration.find_native("PBD_PEER_LIVE"), "1"))
				match.peer.live.enabled = true;
			if (switch_is(engine.configuration.find_native("PBD_PEER_USE_ARRIVED"), "1"))
				match.peer.use_arrived = true;
			if (const auto wait = engine.configuration.find_native("PBD_PEER_WAIT_MS"); wait && *wait)
			{
				pbd::env::native_char* end = nullptr;
				const double ms = pbd::env::to_double(wait, &end);
				require(end && !*end && ms >= 0 && ms <= 100, "peer_wait_ms_invalid");
				match.peer.wait_ns = static_cast<u64>(ms * 1e6);
			}
			if (switch_is(engine.configuration.find_native("PBD_PEER_LEARN_ENDPOINT"), "1"))
				match.peer.link.learn_endpoint = true;
			// The launcher's route: only the connection line's Relay tag reads it; the transport is the same either way (the relay
			// is a loopback port on this PC that forwards to the other PC's).
			match.peer.link.relayed = bound && bound->relayed;
			if (!bound && switch_is(engine.configuration.find_native("PBD_PEER_ROUTE"), "relay"))
				match.peer.link.relayed = true;
			// Without an authentication key the first endpoint is pinned, even when the caller asked for NAT endpoint learning.
			match.peer.link.learn_endpoint = match.peer.link.learn_endpoint && match.peer.link.auth.can_learn();
		}

		void configure_delay()
		{
			std::optional<u32> delay;
			bool automatic = false;
			if (bound && bound->prediction_bound)
			{
				delay = bound->input_delay;
				automatic = !delay;
			}
			else if (const auto* value = engine.configuration.find_native("PBD_PEER_INPUT_DELAY"); value && *value)
			{
				automatic = switch_is(value, "auto");
				if (!automatic)
				{
					u32 parsed = 0;
					require(pbd::env::parse_u32_decimal(value, parsed) && parsed <= 6, "peer_input_delay_invalid");
					delay = parsed;
				}
			}
			if (automatic)
			{
				match.peer.delay_auto = true;
				match.peer.input_delay = 4;
			}
			else if (delay)
			{
				require(*delay <= 6, "peer_input_delay_invalid");
				match.peer.input_delay = *delay;
				if (*delay < 4)
				{
					match.peer.delay_auto = true;
					match.peer.delay_forced = static_cast<s32>(*delay);
					match.peer.input_delay = 4;
				}
			}
			if (switch_is(engine.configuration.find_native("PBD_PEER_ALLOW_AUTO_ZERO"), "1"))
				match.peer.allow_auto_zero = true;
		}

		// Per-seat delay and the lock. A held game takes them from its bind only: its boot environment was made for another set,
		// and a value from it could lock or unlock this one.
		void configure_delay_rules()
		{
			std::optional<u32> opponent;
			u32 floor = 0;
			bool locked = false;
			if (bound)
			{
				if (bound->delay_rules)
				{
					locked = bound->delay_rules->locked;
					opponent = bound->delay_rules->opponent;
					floor = bound->delay_rules->floor;
				}
			}
			else
			{
				const auto* lock = engine.configuration.find_native("PBD_PEER_DELAY_LOCKED");
				require(!lock || !*lock || switch_is(lock, "0") || switch_is(lock, "1"), "peer_delay_locked_invalid");
				locked = switch_is(lock, "1");
				if (const auto* value = engine.configuration.find_native("PBD_PEER_OPPONENT_DELAY"); value && *value)
				{
					u32 parsed = 0;
					require(pbd::env::parse_u32_decimal(value, parsed) && parsed <= pbd::set_delay::max_delay, "peer_opponent_delay_invalid");
					opponent = parsed;
				}
				if (const auto* value = engine.configuration.find_native("PBD_PEER_DELAY_FLOOR"); value && *value)
					require(opponent && pbd::env::parse_u32_decimal(value, floor) && floor <= pbd::set_delay::max_delay, "peer_delay_floor_invalid");
			}
			match.peer.delay_locked = match.peer.delay_choice.locked = locked;
			if (!opponent)
				return;
			// Each seat needs a number of its own, at or above its floor; a delay the game decides stays shared, and a locked
			// set keeps one shared delay.
			const bool automatic = match.peer.delay_auto && match.peer.delay_forced < 0;
			require(!locked && !automatic && floor <= own_delay(), "peer_seat_delay_invalid");
			match.peer.seat_delay = true;
			match.peer.opponent_delay = *opponent;
			match.peer.delay_floor = floor;
		}

		void configure_input_policy()
		{
			if (switch_is(engine.configuration.find_native("PBD_PEER_BALANCE"), "1"))
				match.peer.sync.balance = true;
			// The phase delay places the entry sample of the live controller; a scripted owned port has neither.
			if (!match.peer.live.enabled)
				match.peer.phase_delay = false;
			match.peer.live.bootstrap_sample = match.peer.phase_delay;
			if (const auto start = engine.configuration.find_native("PBD_PEER_FIGHT_START"); start && *start)
				require(pbd::env::parse_u32_decimal(start, match.peer.fight_start), "peer_fight_start_invalid");
			if (!match.peer.phase_delay || !match.peer.fight_start)
				match.peer.predict_fight_start = false;
			// Every package launch of a peer session names the readback: off for players, first4 for a measured run.
			engine.correction.readback.check = restore_check::none;
			if (const auto readback = engine.configuration.find_native("PBD_RESTORE_READBACK"); readback && *readback)
			{
				require(switch_is(readback, "off") || switch_is(readback, "first4"), "restore_readback_invalid");
				if (switch_is(readback, "first4"))
					engine.correction.readback.check = restore_check::first_four;
			}
			if (match.peer.live.enabled)
			{
				const auto input_sequence = engine.configuration.find_native("PBD_INPUT_TAPE");
				match.peer.live.pad_script = input_sequence && *input_sequence;
				// The ordinary input ring, sampling and transport remain authoritative; the diagnostic input script supplies only
				// the local pad read. A missing, malformed or foreign-port input script cannot silently become device input.
				if (match.peer.live.pad_script)
					require(pbd::get_input_script().supplies_only_port(match.peer.role), "peer_local_pad_tape_invalid");
			}
			// From here this session's readers answer the launcher's STOP: the controller wait at setup, then the boundaries.
			if (const auto stop = pbd::stop_request::session_path(); !stop.empty())
			{
				require(stop.is_absolute(), "stop_file_path_invalid");
				const auto stop_utf8 = stop.u8string();
				engine.stop_file.assign(stop_utf8.begin(), stop_utf8.end());
			}
		}

#include "Emu/PBD/platform/pbd_peer_socket_setup.inc"

	void open_transport_records()
	{
		engine.history.peer_remote_arrival.fill(-1);
		if (switch_is(diagnostic_text(engine.configuration, "PBD_PEER_TRACE_INPUTS"), "1"))
		{
			try
			{
				const auto name = (engine.checkpoint.capture_directory / "peer-inputs.jsonl").u8string();
				match.peer.input_trace_file = std::make_unique<pbd::diagnostic_output>();
				if (!match.peer.input_trace_file->open(std::string(name.begin(), name.end())))
					match.peer.input_trace_file.reset();
				if (match.peer.input_trace_file)
					match.peer.input_trace = std::make_unique<pbd::peer_input_trace::queue<>>();
				else
					pbd_session_log.error("Peer input tracing disabled: the output file could not be opened.");
			}
			catch (...)
			{
				match.peer.input_trace_file.reset();
				pbd_session_log.error("Peer input tracing disabled: the diagnostic buffer could not be allocated.");
			}
		}
		const auto peer_path = (engine.checkpoint.capture_directory / "peer-transport.jsonl").u8string();
		if (!match.peer.file.open(std::string(peer_path.begin(), peer_path.end())))
			pbd_session_log.error("Peer transport diagnostics unavailable; the set continues.");
		if (!engine.correction.open_journal(engine.checkpoint.capture_directory))
			pbd_session_log.error("Correction diagnostics unavailable; the set continues.");
		// The send target by its private label and scope, never its address.
		const auto target = match.peer.link.target.load();
		const auto header = pbd::json::object_writer{}
			                    .string("type", "header")
			                    .integer("schema", 1)
			                    .integer("role", match.peer.role)
			                    .integer("delay", match.peer.delay)
			                    .integer("local_port", match.peer.link.local_port)
			                    .integer("remote_port", match.peer.link.remote_port)
			                    .value("window", fmt::format("[%u,%u]", match.peer.window_begin, diagnostic_hooks::peer_window_end(engine)))
			                    .integer("ring", engine.checkpoint.ring.size())
			                    .string("address", pbd::peer_endpoint::private_label(target))
			                    .string("scope", pbd::peer_endpoint::scope(target))
			                    .boolean("live", match.peer.live.enabled)
			                    .integer("input_delay", match.peer.input_delay)
			                    .boolean("learn_endpoint", match.peer.link.learn_endpoint)
			                    .boolean("use_arrived", match.peer.use_arrived)
			                    .integer("wait_ms", static_cast<u32>(match.peer.wait_ns / 1000000))
			                    .integer("message_version", pbd::peer_message::input_version)
			                    .integer("sim_delay_us", 0)
			                    .integer("sim_jitter_us", 0)
			                    .integer("sim_loss_pct", 0)
			                    .boolean("input_delay_auto", match.peer.delay_auto)
			                    .boolean("balance", match.peer.sync.balance)
			                    .boolean("sync", true)
			                    .boolean("rx_thread", true)
			                    .boolean("entry_sample", true)
			                    .boolean("wait_due", true)
			                    .boolean("phase_delay", match.peer.phase_delay)
			                    .boolean("bootstrap_sample", match.peer.live.bootstrap_sample)
			                    .integer("fight_start", match.peer.fight_start)
			                    .integer("fight_mode", match.peer.fight_policy_number())
			                    .line();
		match.peer.file.write(header.data(), header.size());
		match.peer.file.start(pbd::diagnostics::cancel_write);
	}

	u32 number(const char* name)
	{
		const auto text = engine.configuration.find_native(name);
		require(text && *text, "peer_parameter_missing");
		u32 value = 0;
		require(pbd::env::parse_u32_decimal(text, value) && value <= 0x7fff0000u, "peer_parameter_invalid");
		return static_cast<u32>(value);
	}
	};
} // namespace pbd::session_runtime
