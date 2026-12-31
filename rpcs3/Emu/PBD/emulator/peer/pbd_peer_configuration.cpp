// The set-up of a peer match, from the switches of a game started for it or the bind file of a held game.
#include "stdafx.h"
#include "Emu/PBD/emulator/peer/pbd_peer_configuration.h"
#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/core/match/pbd_match_settings.h"
#include "Emu/PBD/core/peer/pbd_peer_key_pipe.h"
#include "Emu/PBD/core/peer/pbd_peer_message.h"
#include "Emu/PBD/core/session/pbd_stop_request.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/emulator/session/pbd_launcher_files.h"
#include "Emu/PBD/emulator/session/pbd_session_log.h"
#include "Emu/PBD/emulator/session/pbd_setup_checks.h"
#include "Emu/Cell/Modules/pbd_input_script_runtime.h"

#include <algorithm>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <thread>

#if defined(_WIN32) || defined(__linux__)
using namespace pbd::session_runtime;

namespace
{
	// A game booted before it has a match keeps the history of one from the start, and waits for its bind.
	void hold_for_match(rollback_engine& engine, peer_match& match, const replay_playback& playback, const practice_state& practice,
		const pbd::env::native_char* root)
	{
		const auto& switches = engine.configuration;
		const auto absent = [&switches](const char* name)
		{
			const auto value = switches.find_native(name);
			return !value || !*value;
		};
		require(engine.session.enabled && engine.round_lifecycle && engine.session.start_skip &&
					engine.session.gate.enabled && engine.battle_clock.version() == 2 && !engine.checkpoint.ring.empty() &&
					!practice.enabled && !practice.dummy.enabled && !playback.replay.session_replay &&
					!diagnostic_hooks::experiment_active(engine) && !engine.session.seed_set &&
					absent("PBD_PEER_ROLE") && absent("PBD_SET_CHANNEL") && absent("PBD_SPECTATOR_CHANNEL") &&
					!pbd::direct_match::requested(),
			"match_standby_policy_invalid");
		require(switch_is(switches.find_native("PBD_PEER_AUTH_REQUIRED"), "1") && pbd::peer_key_pipe::inherited_descriptor(), "match_standby_auth_required");
		const std::filesystem::path directory(root);
		const auto stop = switches.find_native("PBD_STOP_FILE");
		const auto unused = [&](std::error_code& error)
		{
			return std::filesystem::is_directory(directory, error) &&
			       !std::filesystem::exists(directory / "match-bind.json", error) && !error &&
			       !std::filesystem::exists(directory / "match-standby.json", error);
		};
		const auto wait = []
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(25));
		};
		require(directory.is_absolute() && pbd::launcher_files::known_status(unused, wait), "match_standby_directory_invalid");
		require(stop && *stop && std::filesystem::path(stop).is_absolute(), "match_standby_stop_file_required");
		match.lobby.match_standby = directory;
		engine.correction.enabled = true;
		engine.rows.session_continuous = engine.rows.session_history_rolling = true;
		engine.prepare_trace();
		engine.rows.extend(playback.match_replay.requested);
	}

	void configure_history(rollback_engine& engine, peer_state& peer, const replay_playback& playback)
	{
		// The window stays open from the direct policy's start. A player build starts a peer only under that policy; a
		// diagnostic build also takes the legacy window switches.
		peer.window_begin = pbd::session_policy::roll_begin;
		require(engine.launch.direct() || diagnostic_hooks::configure_legacy_peer_window(engine, peer), "peer_parameter_missing");
		const auto ring = engine.checkpoint.ring.size();
		require(ring && !diagnostic_hooks::experiment_active(engine), "peer_requires_ring_without_rolling");
		require(peer.prediction.max_prediction >= peer.prediction.arrival_delay && peer.prediction.max_prediction < ring, "peer_max_prediction_invalid");
		require(peer.prediction.arrival_delay + 1 < ring && ring <= 9, "peer_parameters_invalid");
		engine.rows.session_continuous = !diagnostic_hooks::peer_window_end(engine);
		require(!engine.rows.session_continuous || engine.session.enabled, "continuous_peer_requires_session");
		engine.rows.session_history_rolling = engine.session.enabled && (engine.rows.session_continuous || engine.rows.extent() > max_updates);
		if (engine.rows.session_continuous)
			engine.prepare_trace();
		require(engine.session.enabled || engine.rows.extent() <= max_updates, "long_history_requires_session");
		if (engine.rows.session_history_rolling)
			engine.rows.extend(playback.match_replay.requested);
	}

	void install_key(peer_state& peer, const std::string& set_id)
	{
		auto& link = peer.link;
		link.key_pipe = pbd::peer_key_pipe::inherited_descriptor();
		require(link.key_pipe.has_value(), "peer_auth_pipe_invalid");
		link.auth_set_id = set_id.empty() ? link.key_pipe->initial_set_id : set_id;
		require(pbd::peer_key_pipe::install(link.auth, *link.key_pipe, peer.role, peer.session, link.auth_set_id), "peer_auth_key_unavailable");
	}

	void configure_delay(pbd::throw_break::session_state& throw_break, peer_state& peer, const pbd::match_settings::settings& from)
	{
		using pbd::set_delay::launch_top, pbd::set_delay::opening_delay;
		static_assert(launch_top <= pbd::throw_break::max_lookahead);
		// This seat's agreed delay. A fixed delay below opening_delay opens at that and takes this value at the opening apply.
		const u32 own_delay = from.input_delay.value_or(0);
		const bool opens_higher = from.input_delay && own_delay < opening_delay;
		const bool automatic = from.automatic_delay || opens_higher;
		peer.delay.opening = automatic ? delay_opening::deciding : delay_opening::configured;
		peer.delay.input_delay = automatic ? opening_delay : own_delay;
		if (opens_higher)
			peer.delay.forced = static_cast<s32>(own_delay);
		peer.delay.allow_auto_zero = from.allow_auto_zero;
		if (from.live)
			peer.delay.samples.policy = from.auto_delay;
		peer.delay.choice.locked = from.delay_locked;
		if (from.opponent_delay)
		{
			peer.delay.opponent_delay = from.opponent_delay;
			peer.delay.floor = from.delay_floor;
		}
		// The throw break rule needs the phase delay and needs a received word to count once it arrives (use_arrived), or a
		// lockstep boundary would wait for itself.
		using pbd::throw_break::setting;
		throw_break.configure_peer(from.throw_break ? setting::on : setting::off,
			peer.live.enabled && peer.prediction.use_arrived,
			automatic || peer.delay.opponent_delay ? std::nullopt : std::optional<u32>{peer.delay.input_delay});
		// Both seats' delays are known here from the handshake, so both PCs set the same pair before any match starts,
		// whichever seat opens through the announcement.
		if (peer.delay.opponent_delay)
			throw_break.apply_delays(peer.role, own_delay, *peer.delay.opponent_delay);
	}

	bool open_transport_records(rollback_engine& engine, peer_state& peer)
	try
	{
		// The send target by its private label and scope, never its address.
		const auto target = peer.link.target.load();
		const auto header = pbd::json::object_writer{}
		                        .string("type", "header")
		                        .integer("schema", 1)
		                        .integer("role", peer.role)
		                        .integer("delay", peer.prediction.arrival_delay)
		                        .integer("local_port", peer.link.local_port)
		                        .integer("remote_port", peer.link.remote_port)
		                        .value("window", fmt::format("[%u,%u]", peer.window_begin, diagnostic_hooks::peer_window_end(engine)))
		                        .integer("ring", engine.checkpoint.ring.size())
		                        .string("address", pbd::peer_endpoint::private_label(target))
		                        .string("scope", pbd::peer_endpoint::scope(target))
		                        .boolean("live", peer.live.enabled)
		                        .integer("input_delay", peer.delay.input_delay)
		                        .boolean("learn_endpoint", peer.link.auth.can_learn())
		                        .boolean("use_arrived", peer.prediction.use_arrived)
		                        .integer("wait_ms", static_cast<u32>(peer.prediction.wait_ns / 1000000))
		                        .integer("message_version", pbd::peer_message::input_version)
		                        .boolean("input_delay_auto", peer.delay.opening != delay_opening::configured)
		                        .boolean("phase_delay", peer.live.enabled)
		                        .boolean("bootstrap_sample", peer.live.enabled)
		                        .integer("fight_start", peer.phase.fight_start)
		                        .integer("fight_mode", peer.fight_policy_number())
		                        .line();
		return peer.file.open(pbd::env::to_utf8(engine.checkpoint.capture_directory / "peer-transport.jsonl")) &&
		       peer.file.write(header.data(), header.size()) == header.size() && peer.file.start(pbd::diagnostics::cancel_write);
	}
	catch (...)
	{
		return false;
	}
} // namespace

void pbd::session_runtime::apply_match_settings(rollback_engine& engine, peer_state& peer, const replay_playback& playback,
	const practice_state& practice, const pbd::match_settings::settings& from)
{
	// Practice is parsed first, so its own local-session check cannot see a peer configured here; refused here
	// instead, since the Practice dummy writes the other port's word and would change what a peer receives.
	require(!practice.enabled && !practice.dummy.enabled, "peer_forbids_practice");
	peer.role = from.role;
	peer.session = from.session;
	peer.prediction.arrival_delay = from.arrival_delay;
	// Prediction bound: how far the local peer runs ahead of the first unusable remote tick before holding.
	peer.prediction.max_prediction = from.max_prediction.value_or(static_cast<u32>(engine.checkpoint.ring.size() - 1));
	configure_history(engine, peer, playback);

	if (from.key_required)
		install_key(peer, from.set_id);
	if (!from.address.empty())
	{
		require(from.address.size() < peer.link.address.size(), "peer_address_too_long");
		peer.link.address.fill(0);
		std::copy(from.address.begin(), from.address.end(), peer.link.address.begin());
	}
	peer.link.local_port = from.local_port;
	peer.link.remote_port = from.remote_port;
	// The transport is the same for either route: the relay is a loopback port on this PC that forwards to the other PC's.
	peer.link.route = from.route;

	peer.prediction.use_arrived = from.use_arrived;
	peer.prediction.wait_ns = from.wait_ns;
	// Live controller input. The phase delay places its entry sample; a scripted owned port has neither.
	peer.live.enabled = from.live;
	peer.live.pad_script = from.live && from.scripted_pad;
	// The ordinary input ring, sampling and transport remain authoritative; the diagnostic input script supplies only
	// the local pad read. A missing, malformed or foreign-port input script cannot silently become device input.
	if (peer.live.pad_script)
		require(pbd::get_input_script().supplies_only_port(peer.role), "peer_local_pad_tape_invalid");
	peer.phase.fight_start = from.fight_start;
	engine.correction.check = from.read_back_restores ? restore_check::first_four : restore_check::none;
	configure_delay(engine.throw_break, peer, from);
}

void pbd::session_runtime::configure_peer(rollback_engine& engine, peer_match& match, const replay_playback& playback,
	const practice_state& practice, const pbd::match_bind::configuration* bound)
{
	// A held game boots into standby before each bind. Both clear the previous board and unaccepted presses.
	const auto root = engine.configuration.find_native("PBD_MATCH_STANDBY_CHANNEL");
	pbd::set_delay::reset(bound || (root && *root));
	if (!bound)
	{
		if (root && *root)
			return hold_for_match(engine, match, playback, practice, root);
		if (const auto role = engine.configuration.find_native("PBD_PEER_ROLE"); !role || !*role)
			return;
	}
	const auto settings = pbd::match_settings::read(engine.configuration, bound);
	require(settings.value.has_value(), settings.error);
	apply_match_settings(engine, match.peer, playback, practice, *settings.value);
	refresh_delay_floor(match.peer.delay, match.peer.role, engine.throw_break);
	// Small openings temporarily run at four. Queue the hand choice against the negotiated value.
	if (bound && match.peer.live.enabled)
		match.peer.delay.choice.bind(settings.value->input_delay);
	publish_delay_board(match);
	// From here this session's readers answer the launcher's STOP: the controller wait at setup, then the boundaries.
	if (auto stop = pbd::stop_request::session_path(); !stop.empty())
	{
		require(stop.is_absolute(), "stop_file_path_invalid");
		engine.stop_file.name(std::move(stop));
	}
	open_peer_socket(engine.configuration, match.peer.link);
	engine.rows.peer_remote_arrival.fill(-1);
	if (!open_transport_records(engine, match.peer))
		pbd_session_log.error("Peer transport diagnostics unavailable; the set continues.");
	if (!engine.correction.open_journal(engine.checkpoint.capture_directory))
		pbd_session_log.error("Correction diagnostics unavailable; the set continues.");
	engine.correction.enabled = true;
	if (!engine.session.combat_history.prepare())
		pbd_session_log.error("No memory for the mismatch history; the set continues without it.");
	match.peer.enabled = true;
}

void pbd::session_runtime::require_peer_key(
	const pbd::configuration::environment& switches, const peer_state::link_state& link, const pbd::peer_endpoint::endpoint& remote)
{
	using pbd::peer_endpoint::route;
	const auto stated = link.route;
	// A hidden preparation run plays a session towards a port of this PC that nobody answers, and states no route.
	const bool nobody = stated == route::unstated && pbd::peer_endpoint::is_loopback(remote) && switches.launch().quiet_window == "1";
	require(pbd::peer_endpoint::on_this_pc(remote, stated) || nobody || link.auth.can_learn(), "peer_auth_key_missing");
}
#endif
