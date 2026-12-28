#include "pbd_test.h"

#include "Emu/PBD/core/match/pbd_lobby_set_driver.h"
#include "Emu/PBD/core/replay/pbd_replay_difference.h"

#include <cstdint>
#include <string_view>

namespace
{
	using pbd::test::check;
	using namespace pbd::replay_difference;

	pbd::lobby_set::sync_facts recorded()
	{
		pbd::lobby_set::sync_facts facts;
		facts.segment = 3;
		facts.scene = 16;
		facts.counter = 1200;
		facts.mask = 7;
		facts.combat = {0x11, 0x22, 0x33};
		return facts;
	}

	// The difference between the recorded facts and a frame that played as `played` says.
	difference between(const pbd::lobby_set::sync_facts& expected, const pbd::lobby_set::sync_facts& played)
	{
		return find(expected, played.segment, played.scene, played.counter, played.mask, played.combat);
	}

	bool named(const log_name& name, std::string_view event, std::string_view refusal)
	{
		return name.event == event && name.refusal == refusal;
	}
} // namespace

PBD_TEST(PbdReplayDifference, AFrameWithOtherCoordinatesDiffers)
{
	const auto expected = recorded();
	check(!between(expected, expected) && between(expected, expected).what == kind::none, "a matching frame");

	auto played = expected;
	played.segment++;
	check(between(expected, played).what == kind::coordinate, "another segment");
	played = expected;
	played.scene = 17;
	check(between(expected, played).what == kind::coordinate, "another scene");
	played = expected;
	played.counter++;
	check(between(expected, played).what == kind::coordinate, "another frame counter");
	played = expected;
	played.mask = 3;
	check(!between(expected, played), "another hash mask with the same fight");
	check(find(expected, played.segment, played.scene, played.counter, played.mask, played.combat, true).what == kind::coordinate,
		"another hash mask in an exact comparison");
}

PBD_TEST(PbdReplayDifference, OnlyTheHashesUnderTheMaskAreCompared)
{
	const auto expected = recorded();
	auto played = expected;
	played.combat[1] = 0x99;
	const auto hash = between(expected, played);
	check(hash && hash.what == kind::hash && hash.region == 1, "a combat hash the mask covers");

	auto unmasked = expected;
	unmasked.mask = 5;
	played = unmasked;
	played.combat[1] = 0x99;
	check(!between(unmasked, played), "a combat hash outside the mask is not compared");
}

PBD_TEST(PbdReplayDifference, TheCoordinatesAndThenTheLowestRegionAreReported)
{
	const auto expected = recorded();
	auto played = expected;
	played.counter++;
	played.combat[0] = 0x99;
	check(between(expected, played).what == kind::coordinate, "the coordinates are compared before the hashes");

	played = expected;
	played.combat[1] = 0x99;
	played.combat[2] = 0x99;
	check(between(expected, played).region == 1, "the lowest differing region is the one reported");
}

PBD_TEST(PbdReplayDifference, AnExactReplaysDifferenceIsNamedAsItsRefusal)
{
	// A file that must match exactly: a difference is a fault, named as the replay watch reports it and refused.
	const difference coordinate{kind::coordinate}, hash{kind::hash, 2};
	check(named(name_of(coordinate), "sync_coordinate_mismatch", "native_replay_coordinate_mismatch"),
		"an exact file's coordinate difference");
	check(named(name_of(hash), "sync_hash_mismatch", "native_replay_peer_sync_hash_mismatch"),
		"an exact file's hash difference");
}

PBD_TEST(PbdReplayDifference, ASavedReplayPlaysOnThroughHashDifferencesUnlessItIsExact)
{
	const auto expected = recorded();
	const auto plays = [&](const pbd::lobby_set::sync_facts& played, bool exact)
	{
		return saved_watch_plays_on(between(expected, played), exact);
	};

	for (auto region : {0u, 1u, 2u})
	{
		auto played = expected;
		played.combat[region] ^= 1;
		check(plays(played, false), "normal saved playback continues on hash-only differences");
		check(!plays(played, true), "exact playback still rejects any selected hash mismatch");
	}

	auto played = expected;
	played.combat[0] ^= 1;
	played.combat[1] ^= 1;
	played.combat[2] ^= 1;
	check(plays(played, false), "normal saved playback continues on combined hash differences");
	played.scene++;
	check(!plays(played, false), "a scene mismatch is not a hash-only difference");
}

PBD_TEST(PbdReplayDifference, ARegionThatWasNotReadIsNotCompared)
{
	const auto expected = recorded();
	constexpr auto unread = pbd::confirmed_hash::unread_region;
	for (const std::uint32_t region : {0u, 1u, 2u})
	{
		auto played = expected;
		played.combat[region] = unread;
		check(!between(expected, played), "a region this PC could not read");
		check(!between(played, expected), "a region the recording PC could not read");
		const auto own = find(expected, played.segment, played.scene, played.counter, played.mask, played.combat, true);
		check(own.what == kind::hash && own.region == region, "exact playback holds every hash to the recording");
		auto neither = expected;
		neither.combat[region] = unread;
		const auto none = find(neither, played.segment, played.scene, played.counter, played.mask, played.combat, true);
		check(none.what == kind::hash && none.region == region, "exact playback cannot vouch for a region neither side read");
	}
	auto played = expected;
	played.combat[background_region] = 0x99;
	played.combat[2] = unread;
	check(saved_watch_plays_on(between(expected, played), false), "an unread region beside a background difference");
}

PBD_TEST(PbdReplayDifference, OnlyAnExactReplayRefusesAnotherFinalScore)
{
	const std::array<std::uint32_t, 2> score{3, 1};
	const auto mismatch = [&](const std::array<std::uint32_t, 2>& observed)
	{
		const auto result = final_score_outcome(score, observed, true, true);
		return result.refusal && std::string_view(result.refusal) == "native_replay_final_score_mismatch" && !result.differs;
	};
	for (const bool exact : {false, true})
	{
		const auto result = final_score_outcome(score, score, true, exact);
		check(!result.refusal && !result.differs, "the recorded final score");
		const auto unreadable = final_score_outcome(score, {}, false, exact);
		check(unreadable.unread && !unreadable.differs, "an unreadable score must not claim that the score differed");
		check(exact ? unreadable.refusal && std::string_view(unreadable.refusal) == "native_replay_final_score_unavailable" :
					  !unreadable.refusal,
			"only an exact replay refuses a score it cannot read");
	}
	check(mismatch({2, 3}), "exact playback must refuse a changed winner");
	check(mismatch({3, 2}), "exact playback must refuse a different loser's score");
	const auto watch = final_score_outcome(score, {2, 3}, true, false);
	check(!watch.refusal && watch.differs, "normal saved playback reports a different result without refusing");
}

PBD_TEST(PbdReplayDifference, OnlyTheSwitchSetToOneAsksForAnExactReplay)
{
	check(exact_requested("1"), "PBD_REPLAY_EXACT=1");
	for (const char* value : {static_cast<const char*>(nullptr), "", "0", "2", "11", "1 ", "true"})
		check(!exact_requested(value), "any other PBD_REPLAY_EXACT");
}
