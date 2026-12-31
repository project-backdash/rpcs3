// A whole connection with a hostile opponent, who has the key and signs whatever it likes. The bytes become its messages,
// this PC's own progress and the launcher's path commands, in any order. Each message goes through core in the order in which
// pbd_peer_receiver.cpp and pbd_peer_poll.cpp use it.
#include "input_bytes.h"
#include "require.h"
#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/peer/pbd_auto_delay.h"
#include "Emu/PBD/core/peer/pbd_confirmed_hash.h"
#include "Emu/PBD/core/peer/pbd_peer_announcements.h"
#include "Emu/PBD/core/peer/pbd_peer_auth_state.h"
#include "Emu/PBD/core/peer/pbd_peer_message.h"
#include "Emu/PBD/core/peer/pbd_peer_recovery.h"
#include "Emu/PBD/core/session/pbd_exit_gate_rule.h"
#include "Emu/PBD/core/util/pbd_bytes.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <vector>

using pbd::fuzz::require;
namespace message = pbd::peer_message;
namespace delay = pbd::set_delay;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

namespace
{
	constexpr u32 session = 7, history = 65535, gate_lag = 8, hash_window = 48;
	constexpr std::array<u64, 3> own_state{11, 22, 33};

	void require_document(std::string_view text)
	{
		require(text.size() < 8192 && pbd::json::json_parser(text).parse().value);
	}

	pbd::peer_endpoint::endpoint address(unsigned which)
	{
		const std::array<std::uint8_t, 4> hosts{127, 10, 203, 224};
		return pbd::peer_endpoint::make_v4(hosts[which & 3] | 0x01000000u, static_cast<std::uint16_t>(0x100 + (which >> 2 & 3)));
	}

	class connection
	{
		pbd::peer_auth::state here, there;
		pbd::peer_recovery::state recovery;
		message::receive_clock clock;
		message::input_message sent;
		std::array<u64, 3> theirs = own_state; // the opponent's game, which can part from this one
		pbd::peer_announcements::session_digests digests;
		pbd::exit_gate_rule::ready_ring gate_ready;
		pbd::exit_gate_rule::round_exit rounds;
		pbd::confirmed_hash::difference_watch differences;
		delay::measurements samples;
		delay::round_exchange round;
		u64 now = 1'000'000, target_heard = 0, newest_send = 0;
		u32 boundary = 0, segment = 1, segment_first = 0, own_delay, other_delay = 3, compared = 0, ready = 0;
		int remote_confirmed = -1;
		bool opened = false, waiting = false, over = false;
		const bool per_seat;
		pbd::peer_endpoint::endpoint target = address(1);
		std::string path;

		void install_key()
		{
			pbd::peer_auth::key secret{};
			pbd::bytes::store(secret, 0, here.epoch() + 1); // no key is taken twice
			require(here.install(secret, 0) && there.install(secret, 1));
			recovery.configure({"session", "set", session, here.epoch()}, target, now, 5000, 6000);
		}

		void agree(u32 own, u32 other)
		{
			const auto plan = delay::agree(own, other, own_delay, per_seat);
			require(plan.own <= delay::auto_top && plan.other <= delay::auto_top);
			// What the opponent offers can only bring this PC to a delay between its own offer and the one it has.
			require(!plan.own || per_seat || (plan.own >= std::min(own - delay::keep_seat, own_delay) && plan.own <= std::max(own - delay::keep_seat, own_delay)));
			require(!per_seat || !plan.own || plan.own == own);
			if (plan.own)
				own_delay = plan.own;
			if (per_seat && plan.other)
				other_delay = plan.other;
		}

		void compare(const message::input_message& m)
		{
			const auto tick = static_cast<u32>(m.confirmed);
			if (m.confirmed < 0 || tick > boundary || tick + 1 <= compared)
				return;
			using namespace pbd::confirmed_hash;
			compared = tick + 1;
			differences.agree(tick, 7, own_state, m.combat);
			compare_and_record(boundary, tick, 7, arrival::immediate, own_state, m.combat, [&](const comparison& found)
				{
					if (!found.equal)
						differences.differ(found);
					require_document(mismatch_row(session, 0, found, "cpu"));
					require_document(passing_difference_row(found));
				});
			if (differences.lasting([](const comparison&) {}))
				over = true;
			std::size_t open = 0;
			auto left = differences;
			left.clear([&](const comparison&)
				{
					++open;
				});
			// Those not old enough to count, and per region those that do not end the set yet.
			require(over || open <= late_ticks + 3 * (lasting_ticks + 1));
		}

		void take(const message::input_message& m, u64 arrival, bool backlog, const pbd::peer_endpoint::endpoint& from)
		{
			digests.receive(m.digests);
			(void)digests.start_agreement();
			over = over || digests.mismatch();
			if (m.gate.segment >= segment && m.gate.segment && m.gate.ready)
				pbd::exit_gate_rule::keep_ready(gate_ready, m.gate.segment, m.gate.ready);
			if (m.gate.segment == m.segment.number && m.segment.number && pbd::supported_game::battle_scene(m.segment.scene))
				rounds.peer_holds(m.segment.number);
			// A route that is still tried proves itself. Only a silent target can be left for another address.
			if (from != target && recovery.allows(from, here.epoch(), arrival))
				(void)recovery.prove(from, here.epoch(), arrival);
			else if (from != target)
			{
				target = from;
				recovery.learned(from, arrival);
			}
			else
				target_heard = arrival;

			samples.observe_capacity(m.sync.send_us, m.sync.delay_announce);
			newest_send = std::max(newest_send, m.sync.send_us);
			if (const auto rtt = message::path_rtt(m.sync, arrival, backlog))
			{
				require(*rtt < 2'000'000);
				samples.observe(arrival, m.sync.echo_us, *rtt, true, per_seat);
				recovery.sample_rtt(from, here.epoch(), m.sync.echo_us, arrival, arrival / 1000 + 1, *rtt);
			}
			require(delay::current(m.sync.delay_announce) <= delay::launch_top + 1 && delay::capacity(m.sync.delay_announce).value_or(0) <= 8);
			const auto policy = samples.effective(per_seat);
			require(!policy.depth || *policy.depth <= 8);
			for (u32 k = 0; k < m.count; ++k)
				round.receive(m.inputs[k].tick, m.sync.delay_announce);
			remote_confirmed = std::max(remote_confirmed, m.confirmed);
			compare(m);
		}

		void receive(std::span<const std::uint8_t> datagram, const pbd::peer_endpoint::endpoint& from)
		{
			using pbd::peer_diagnostics::rejection;
			recovery.datagram(from == target, now);
			auto refused = rejection::none;
			const auto opened_message = here.receive(datagram, &refused);
			require(opened_message.has_value() == (refused == rejection::none));
			if (!opened_message)
				return recovery.rejected(refused);
			const std::vector<std::uint8_t> bytes(opened_message->payload.begin(), opened_message->payload.end());
			const bool source_ok = from == target || recovery.allows(from, here.epoch(), now) ||
			                       pbd::peer_endpoint::may_learn(from, target, {here.can_learn(), true, target_heard != 0, target_heard}, now);
			const auto form = message::check_message_form(bytes, 0, session);
			recovery.rejected(form);
			if (message::is_end_message(bytes))
			{
				const auto end = message::read_end(bytes, 0, session);
				require(end.has_value() == (form == rejection::none));
				over = over || (end && source_ok);
				return;
			}
			if (!source_ok)
				return;
			if (form == rejection::none)
				recovery.received(here.epoch(), now, message::input_echo_us(bytes));
			message::input_message m;
			const auto status = message::read_session_input(bytes, 0, session,
				{boundary > history ? boundary - history : 0, 0x7fff0000u, boundary, hash_window, segment}, m);
			if (status == message::input_check::valid)
				take(m, now, clock.backlog(now, 20), from);
		}

		// The opponent's next message, right for this boundary but for the words that the bytes change.
		void send(pbd::fuzz::input_bytes& bytes, bool changed)
		{
			namespace tail = message::input_tail;
			sent.role = 1;
			sent.sync.session = session;
			sent.sync.boundary = boundary;
			sent.sync.send_us = now;
			sent.sync.echo_us = now - 40'000;
			sent.confirmed = static_cast<int>(boundary);
			sent.combat = theirs;
			sent.segment.number = segment;
			sent.segment.first_index = segment_first;
			sent.segment.scene = 17;
			sent.gate = {segment, boundary + 1, boundary};
			sent.count = std::min(boundary + 1, message::max_inputs);
			for (u32 k = 0; k < sent.count; ++k)
				sent.inputs[k].tick = boundary + 1 - sent.count + k;
			std::array<std::uint8_t, message::max_input_bytes> plain;
			const auto size = message::encode_input(sent, plain);
			require(size);
			for (unsigned left = changed ? bytes.next() & 7 : 0; left; --left)
			{
				// 0..63 is a word of the fields after the inputs, the rest any byte of the message.
				const unsigned at = bytes.next();
				const auto after = message::input_head::entries + message::entry_bytes * sent.count;
				if (at < tail::size / 4)
					pbd::bytes::store(plain, after + 4 * at, bytes.word_near(boundary));
				else if (at < 64)
					pbd::bytes::store(plain, message::input_head::combat + 8 * (at % 3), bytes.number(8));
				else
					plain[(at - 64 + 192 * (left & 1)) % size] = bytes.next();
			}
			deliver(std::span(plain).first(size), bytes.next());
		}

	public:
		explicit connection(unsigned start)
			: own_delay(1 + (start & 1)), per_seat(start & 2)
		{
			install_key();
			clock.empty_us = now;
			if (start & 4)
				samples.policy.emplace(delay::auto_policy{(start >> 3) & 1, 3, true});
		}

		void deliver(std::span<const std::uint8_t> plain, unsigned from)
		{
			std::array<std::uint8_t, pbd::peer_auth::maximum_bytes> packet;
			if (const auto length = there.send(plain, packet))
				receive(std::span<const std::uint8_t>(packet).first(length), address(from ? from : 1));
		}

		void step(pbd::fuzz::input_bytes& bytes)
		{
			const unsigned step = bytes.next();
			switch (step & 15)
			{
			case 0:
			case 1:
			case 2: send(bytes, true); break;
			case 3: send(bytes, false); break;
			case 4: // any bytes, signed
			{
				const auto text = bytes.take(bytes.next() * std::size_t{2});
				deliver({reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}, step >> 4);
				break;
			}
			case 5: // any bytes, not signed
			{
				const auto text = bytes.take(bytes.next() * std::size_t{3});
				receive({reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}, address(step >> 4));
				break;
			}
			case 6:
			{
				const auto end = message::encode_end({1, session + (step >> 7), bytes.word(), bytes.word()});
				deliver(end, step >> 4 & 7);
				break;
			}
			case 7: // this PC goes on, and sends
				boundary += 1u + bytes.next();
				recovery.sent(here.epoch(), now);
				if (round.due(boundary))
					agree(per_seat ? delay::keep_seat : delay::keep_seat + own_delay, round.remote.value_or(0));
				break;
			case 8: // time passes, and the socket is read empty unless this PC stands still
			case 9:
				now += step & 1 ? bytes.word() % 200'000'000 : bytes.next() * u64{1000};
				if (step < 0x80)
					clock.empty_us = now;
				break;
			case 10: // the next segment, and what this PC offers for it
			{
				samples.end_game();
				const auto offer = delay::propose(samples, own_delay, per_seat, false, true);
				require(offer.code <= delay::keep_seat + delay::auto_top && offer.floor <= delay::auto_top);
				agree(offer.code, delay::offer_of(u32{bytes.next()} << 24));
				segment += step >> 7 ? bytes.word() & 0xffff : 1;
				segment_first = boundary;
				digests.segment.take(segment, step >> 4 & 1);
				digests.stage.take(segment, step >> 5 & 1);
				digests.options.take(step >> 6 & 1 ? digests.start_options_seq : segment, 0);
				differences.clear([](const auto&) {});
				rounds.restart();
				ready = 0;
				break;
			}
			case 11:
			{
				round = {};
				round.carrier = delay::round_exchange::carrier_at(boundary);
				round.local = {delay::keep_seat, 0};
				require(round.carrier > boundary);
				break;
			}
			case 12:
			{
				const auto screen = static_cast<pbd::exit_gate_rule::screen>((step >> 4) % 3);
				if (rounds.watch(boundary, segment, screen, ready, opened, waiting))
				{
					const u32 other = pbd::exit_gate_rule::ready_for(gate_ready, segment, rounds.from());
					// Both PCs decide from the later of the two, so no announced number lets this one leave before its own is due.
					if (pbd::exit_gate_rule::due(std::max(ready, other), boundary, gate_lag) && ready && other)
						rounds.open(boundary);
				}
				(void)rounds.held(boundary, segment, screen);
				break;
			}
			case 13: // the launcher's path command, and the wait for the opponent
			{
				const auto serial = recovery.traffic().command_serial + 1;
				const char* const operation = step >> 4 & 1 ? "commit" : step >> 5 & 1 ? "cancel" :
				                                                                         "stage";
				const bool stage = !(step >> 4 & 3);
				const auto text = R"({"schema":"pbd-network-path-1","sessionId":"session","setId":"set","peerSession":7,"keyEpoch":)" +
				                  std::to_string(here.epoch()) + R"(,"serial":)" + std::to_string(serial) + R"(,"operation":")" + operation +
				                  R"(","proposalSerial":)" + std::to_string(stage ? serial : recovery.get().proposal ? recovery.get().proposal :
																													   1) +
				                  (stage ? R"(,"address":"10.0.0.1","port":5)" : "") + "}";
				const auto command = pbd::peer_recovery::parse(text, serial);
				require(command.value || serial == 1);
				if (command.value)
					(void)recovery.apply(*command.value, address(step >> 6 | 4), [this](const auto& next)
						{
							target = next;
							target_heard = now;
						},
						now);
				break;
			}
			case 14:
				recovery.poll(now, step >> 7);
				report();
				break;
			default:
				if (step == 0xff)
					install_key();
				theirs[step >> 4 & 1] ^= step >> 5 & 1;
				samples.replays.completed(1 + (step >> 4), bytes.number(4), bytes.number(4));
				break;
			}
			check();
		}

		void check()
		{
			require(own_delay <= delay::auto_top && other_delay <= delay::auto_top);
			require(recovery.paused(now) <= now && recovery.wait_elapsed(0, now, 0) <= now);
			const auto state = recovery.get();
			require(state.sample_rtt_us < 2'000'000 && state.active == target);
		}
		void report() const
		{
			require_document(pbd::peer_recovery::status_json(recovery.get(), now));
		}
		bool ended() const
		{
			return over;
		}
	};
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
	pbd::fuzz::input_bytes bytes(data, size);
	connection match(bytes.next());
	while (!bytes.empty() && !match.ended())
		match.step(bytes);
	match.report();
	return 0;
}
