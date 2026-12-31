#include "pbd_test.h"
#include "failing_allocations.h"

#include "Emu/PBD/core/peer/pbd_confirmed_hash.h"

#include <array>
#include <cstdint>
#include <string_view>

using pbd::test::check;

PBD_TEST(PbdConfirmedHash, BothArrivalPathsRecordTheSameMaskedEvidence)
{
	using namespace pbd::confirmed_hash;
	const std::array<std::uint64_t, 3> local{11, 22, 33};
	for (const auto path : {arrival::immediate, arrival::deferred})
		for (std::uint32_t mask = 0; mask < 8; ++mask)
			for (unsigned differing = 0; differing < 4; ++differing)
			{
				auto remote = local;
				if (differing < 3)
					++remote[differing];
				unsigned calls = 0;
				const bool expected = differing == 3 || !(mask & (1u << differing));
				const bool equal = compare_and_record(101, 98, mask, path, local, remote, [&](const comparison& proof)
					{
						++calls;
						check(proof.path == path && proof.boundary == 101 && proof.tick == 98 && proof.mask == mask);
						check(proof.local == local && proof.remote == remote && proof.equal == expected);
					});
				check(equal == expected && calls == 1);
			}
}

PBD_TEST(PbdConfirmedHash, ARegionEitherSideCouldNotReadIsNotCompared)
{
	using namespace pbd::confirmed_hash;
	const std::array<std::uint64_t, 3> read{11, 22, 33}, unread{11, unread_region, 33};
	unsigned calls = 0;
	const auto record = [&](const comparison&)
	{
		++calls;
	};
	for (const auto path : {arrival::immediate, arrival::deferred})
	{
		check(compare_and_record(101, 98, 7, path, unread, read, record));
		check(compare_and_record(101, 98, 7, path, read, unread, record));
		check(compare_and_record(101, 98, 7, path, unread, unread, record));
	}
	check(calls == 0);
	// The regions that both sides read still show a difference, and the comparison names only those.
	const auto readable = [&](const comparison& compared)
	{
		++calls;
		check(!compared.equal && compared.mask == 5);
	};
	check(!compare_and_record(101, 98, 7, arrival::immediate, unread, {11, 22, 34}, readable) && calls == 1);
	calls = 0;
	// A region outside the mask takes no part, read or not.
	check(compare_and_record(101, 98, 5, arrival::immediate, unread, read, record) && calls == 1);
	// A difference in regions both sides read is still one.
	check(!compare_and_record(102, 99, 7, arrival::immediate, read, {11, 23, 33}, record) && calls == 2);
}

PBD_TEST(PbdConfirmedHash, RecorderKeepsExactRowsAndDeferredSampling)
{
	using namespace pbd::confirmed_hash;
	comparison proof{101, 98, 7, arrival::immediate, {1, 2, 3}, {1, 2, 4}, false};
	check(hash_row(proof, 99) == "{\"type\":\"hash\",\"boundary\":101,\"tick\":98,\"equal\":false}\n");
	const std::string expected = "{\"type\":\"hash_mismatch\",\"session\":8,\"role\":1,\"tick\":98,\"mask\":7,"
								 "\"local_hashes\":[\"0000000000000001\",\"0000000000000002\",\"0000000000000003\"],"
								 "\"peer_hashes\":[\"0000000000000001\",\"0000000000000002\",\"0000000000000004\"],\"cpu_model\":\"fixture CPU\"}\n";
	check(mismatch_row(8, 1, proof, "fixture CPU") == expected);
	proof.path = arrival::deferred;
	check(hash_row(proof, 99) == "{\"type\":\"hash\",\"boundary\":101,\"tick\":98,\"equal\":false,\"deferred\":true}\n");
	check(mismatch_row(8, 1, proof, "fixture CPU") == expected);
	proof.equal = true;
	for (unsigned count = 1; count <= 3; ++count)
		check(hash_row(proof, count));
	check(!hash_row(proof, 4));
	proof.tick = 120;
	check(hash_row(proof, 99));
}

PBD_TEST(PbdConfirmedHash, MismatchEvidenceKeepsDeferredCoordinatesAndFullWidthHashes)
{
	const std::array<std::uint64_t, 3> local{0, 0x8056051440ba0272ull, 0xffffffffffffffffull};
	const std::array<std::uint64_t, 3> peer{1, 0x79001b9bba6097e2ull, 0xffffffffffffffffull};
	const std::string_view expected = "{\"type\":\"hash_mismatch\",\"session\":1441742917,\"role\":1,\"tick\":5244,\"mask\":2,"
									  "\"local_hashes\":[\"0000000000000000\",\"8056051440ba0272\",\"ffffffffffffffff\"],"
									  "\"peer_hashes\":[\"0000000000000001\",\"79001b9bba6097e2\",\"ffffffffffffffff\"],"
									  "\"cpu_model\":\"CPU \\\"x\\\"\\u000a\"}\n";
	using pbd::confirmed_hash::arrival;
	for (const auto path : {arrival::immediate, arrival::deferred})
	{
		// Both arrival paths write the same row.
		const auto row = pbd::confirmed_hash::mismatch_row(1441742917, 1, {5247, 5244, 2, path, local, peer, false}, "CPU \"x\"\n");
		check(row == expected && row.find('\n') == row.size() - 1);
	}
}

namespace
{
	using hashes = std::array<std::uint64_t, 3>;
	constexpr hashes same{11, 22, 33}, players_differ{12, 22, 33}, world_differs{11, 23, 33};

	// One report as the session hands it to the watch.
	void report(pbd::confirmed_hash::difference_watch& watch, std::uint32_t tick, const hashes& remote, const hashes& local = same)
	{
		using namespace pbd::confirmed_hash;
		watch.agree(tick, 7, local, remote);
		compare_and_record(tick, tick, 7, arrival::immediate, local, remote, [&](const comparison& compared)
			{
				watch.checked(compared.tick);
				if (!compared.equal)
					watch.differ(compared);
			});
	}
	void reports(pbd::confirmed_hash::difference_watch& watch, std::uint32_t first, std::uint32_t last, const hashes& remote)
	{
		for (std::uint32_t tick = first; tick <= last; ++tick)
			report(watch, tick, remote);
	}

	struct decision
	{
		std::optional<std::uint32_t> ends; // the tick of the difference that ends the set
		unsigned overtaken = 0;
	};
	decision decide(pbd::confirmed_hash::difference_watch& watch)
	{
		decision out;
		const auto current = watch.lasting([&](const pbd::confirmed_hash::comparison&)
			{
				++out.overtaken;
			});
		if (current)
			out.ends = current->tick;
		return out;
	}
} // namespace

PBD_TEST(PbdConfirmedHash, OnlyADifferenceThatLastsEndsTheSet)
{
	pbd::confirmed_hash::difference_watch watch;
	reports(watch, 100, 159, players_differ);
	report(watch, 223, players_differ);
	check(!decide(watch).ends);
	reports(watch, 160, 222, players_differ);
	check(!decide(watch).ends, "ended while a report of tick 160 could still come");
	report(watch, 224, players_differ);
	check(decide(watch).ends == 100u);
}

// A real connection loses some reports, and a tick confirmed together with the next one has none at all.
PBD_TEST(PbdConfirmedHash, ALastingDifferenceNeedsNoReportOfEveryTick)
{
	pbd::confirmed_hash::difference_watch watch;
	for (std::uint32_t tick = 100; tick <= 222; tick += 2)
		report(watch, tick, players_differ);
	check(!decide(watch).ends);
	report(watch, 224, players_differ);
	check(decide(watch).ends == 100u);
}

// Differences at a few ticks far apart show no fight that stayed apart, with or without an agreement between them.
PBD_TEST(PbdConfirmedHash, ScatteredDifferencesNeverEndTheSet)
{
	pbd::confirmed_hash::difference_watch watch;
	for (std::uint32_t tick = 100; tick <= 400; tick += 60)
		report(watch, tick, players_differ);
	check(!decide(watch).ends);
}

// The agreement at tick 130 is the first or the last report to come.
PBD_TEST(PbdConfirmedHash, AnAgreementBetweenCountsWheneverItsReportComes)
{
	for (const bool first : {false, true})
	{
		pbd::confirmed_hash::difference_watch watch;
		if (first)
			report(watch, 130, same);
		reports(watch, 100, 129, players_differ);
		reports(watch, 131, 193, players_differ);
		check(!decide(watch).ends);
		if (!first)
			report(watch, 130, same);
		check(!decide(watch).ends);
		reports(watch, 194, 254, players_differ);
		check(!decide(watch).ends, "ticks before the agreement were counted");
		report(watch, 255, players_differ);
		check(decide(watch).ends == 131u);
	}
}

// Two games that agree again before the decision are together: the set goes on.
PBD_TEST(PbdConfirmedHash, ADifferenceThatHealedIsOvertaken)
{
	using pbd::confirmed_hash::unread_region;
	pbd::confirmed_hash::difference_watch watch;
	reports(watch, 100, 200, players_differ);
	// The next tick agrees in the region that differed, while another region was not read.
	report(watch, 201, {11, 22, unread_region});
	report(watch, 300, same);
	const auto healed = decide(watch);
	check(!healed.ends && healed.overtaken == 101 && watch.empty());
}

PBD_TEST(PbdConfirmedHash, EachRegionLastsOnItsOwn)
{
	using pbd::confirmed_hash::unread_region;
	pbd::confirmed_hash::difference_watch watch;
	reports(watch, 100, 150, players_differ);
	reports(watch, 151, 200, world_differs);
	check(!decide(watch).ends);
	// An unread region agrees with nothing, so its difference goes on.
	report(watch, 201, {unread_region, unread_region, 33});
	reports(watch, 202, 275, world_differs);
	check(decide(watch).ends == 151u);
	// A scene's end passes over what is still open.
	unsigned passed = 0;
	watch.clear([&](const pbd::confirmed_hash::comparison&)
		{
			++passed;
		});
	check(passed == 124 && !decide(watch).ends);
}

PBD_TEST(PbdConfirmedHash, ALongRunNeedsNoAllocationAndCanStillHeal)
{
	pbd::confirmed_hash::difference_watch watch;
	decision lasting, healed;
	{
		const pbd::test::failing_allocations fail;
		reports(watch, 100, 600, players_differ);
		lasting = decide(watch);
		report(watch, 601, same);
		healed = decide(watch);
	}
	check(lasting.ends == 100u && !healed.ends && healed.overtaken && watch.empty());
}

PBD_TEST(PbdConfirmedHash, AnUnreadReportLeavesTheLateWindowOpen)
{
	pbd::confirmed_hash::difference_watch watch;
	reports(watch, 100, 158, world_differs);
	report(watch, 160, world_differs);
	report(watch, 222, world_differs);
	report(watch, 224, {11, pbd::confirmed_hash::unread_region, 33});
	check(!decide(watch).ends);
	report(watch, 159, same);
	report(watch, 225, world_differs);
	check(!decide(watch).ends);
}
