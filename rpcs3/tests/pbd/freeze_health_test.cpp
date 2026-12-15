#include "Emu/PBD/core/peer/pbd_peer_recovery.h"
#include "Emu/PBD/core/session/pbd_freeze_probe.h"
#include <cassert>
#include <future>
#include <iostream>
#include <thread>

int main()
{
	using namespace pbd::peer_recovery;
	state network;
	context identity{"fixture-session", "fixture-set", 1, 1};
	endpoint active{pbd::peer_endpoint::family::v4, {127, 0, 0, 1}, 1000};
	auto candidate = active;
	candidate.port = 1001;
	network.configure(identity, active, 1);
	assert(network.apply({identity, 1, operation::stage}, candidate, {}, 2));
	assert(network.prove(candidate, 1, 3));
	std::promise<void> held, release;
	auto released = release.get_future();
	std::thread owner([&]
		{
			assert(network.apply({identity, 2, operation::commit, 1}, {}, [&](const endpoint&)
				{
					held.set_value();
					released.wait();
				},
				4));
		});
	held.get_future().wait();
	auto capture = std::async(std::launch::async, [&]
		{
			assert(!network.try_traffic());
			assert(!network.try_get());
			return pbd::freeze_probe::due(false, false, 1, 4'000'000'002ull);
		});
	assert(capture.wait_for(std::chrono::milliseconds(250)) == std::future_status::ready);
	assert(capture.get());
	release.set_value();
	owner.join();
	assert(network.try_traffic()->command_serial == 2);
	assert(network.try_get()->active == candidate);
	std::cout << "held real peer-state mutex leaves health unavailable and freeze deadline reachable\n";
}
