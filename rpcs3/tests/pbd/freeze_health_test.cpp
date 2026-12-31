#include "pbd_test.h"
#include "release_on_exit.h"

#include "Emu/PBD/core/peer/pbd_peer_recovery.h"
#include "Emu/PBD/core/session/pbd_freeze_probe.h"

#include <chrono>
#include <future>
#include <thread>

using pbd::test::check;

PBD_TEST(PbdFreezeHealth, HeldPeerStateLeavesHealthUnavailableAndTheDeadlineReachable)
{
	using namespace pbd::peer_recovery;
	state network;
	context identity{"fixture-session", "fixture-set", 1, 1};
	endpoint active{pbd::peer_endpoint::family::v4, {127, 0, 0, 1}, 1000};
	auto candidate = active;
	candidate.port = 1001;
	network.configure(identity, active, 1);
	check(network.apply({identity, 1, operation::stage}, candidate, {}, 2));
	check(network.prove(candidate, 1, 3));

	// The owner stops inside its commit, holding the peer-state mutex, until the capture has been judged.
	std::promise<void> held, release, started;
	auto released = release.get_future();
	bool published = false, committed = false;
	std::jthread owner([&]
		{
			committed = network.apply({identity, 2, operation::commit, 1}, {}, [&](const endpoint&)
				{
					published = true;
					held.set_value();
					released.wait();
				},
				4);
			// A commit that never publishes still wakes the test, so it fails instead of waiting forever.
			if (!published)
				held.set_value();
		});
	pbd::test::release_on_exit unblock([&] { release.set_value(); });
	held.get_future().wait();
	struct reading
	{
		bool traffic, status, due;
	};
	auto capture = std::async(std::launch::async, [&]
		{
			started.set_value();
			return reading{network.try_traffic().has_value(), network.try_get().has_value(), pbd::freeze_probe::due(false, false, 1, 4'000'000'002ull)};
		});
	started.get_future().wait();
	const bool returned_while_held = capture.wait_for(std::chrono::milliseconds(250)) == std::future_status::ready;
	unblock.finish();
	owner.join();

	check(published, "the commit did not publish while holding the peer-state mutex");
	check(returned_while_held, "the capture waited for the peer-state mutex");
	const auto read = capture.get();
	check(!read.traffic, "traffic was read through a held mutex");
	check(!read.status, "the status was read through a held mutex");
	check(read.due, "the freeze deadline was not reached");
	check(committed);
	const auto traffic = network.try_traffic();
	check(traffic && traffic->command_serial == 2);
	const auto status = network.try_get();
	check(status && status->active == candidate);
}
