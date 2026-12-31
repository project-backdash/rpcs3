#include "pbd_test.h"
#include "Emu/PBD/platform/pbd_probe_save.h"

#include "Emu/PBD/core/session/pbd_setup_capture.h"
#include "Emu/PBD/core/session/pbd_setup_capture_record.h"

using pbd::test::check;

namespace
{
	std::uint32_t seen_cia = 0, seen_lr = 0, calls = 0;

	pbd::setup_capture::boundary_result agree(std::uint32_t cia, std::uint32_t lr)
	{
		seen_cia = cia;
		seen_lr = lr;
		calls++;
		return {true, std::to_string(calls)};
	}

	pbd::setup_capture::boundary_result refuse(std::uint32_t, std::uint32_t)
	{
		calls++;
		return {};
	}
} // namespace

PBD_TEST(PbdSetupCapture, NoBoundarySavesWithoutARequest)
{
	check(!pbd::setup_capture::take(7));
	check(!pbd::setup_capture::take(0));
}

PBD_TEST(PbdSetupCapture, ARequestIsServedByOneBoundaryOnly)
{
	pbd::setup_capture::request(7);
	check(pbd::setup_capture::take(7));
	check(!pbd::setup_capture::take(7));
	// The first game of a process has generation zero; its request counts like any other.
	pbd::setup_capture::request(0);
	check(pbd::setup_capture::take(0));
	check(!pbd::setup_capture::take(0));
}

PBD_TEST(PbdSetupCapture, ARepeatedRequestIsStillOneCheckpoint)
{
	pbd::setup_capture::request(7);
	pbd::setup_capture::request(7);
	check(pbd::setup_capture::take(7));
	check(!pbd::setup_capture::take(7));
}

PBD_TEST(PbdSetupCapture, ARequestItsGameNeverServedDoesNotSaveTheNextGame)
{
	pbd::setup_capture::request(7);
	check(!pbd::setup_capture::take(8));
	// It is gone: the game that made it would not be saved late either.
	check(!pbd::setup_capture::take(7));
}

PBD_TEST(PbdSetupCapture, TheRequestersCheckRunsOnceAtTheBoundaryWithTheHeldPosition)
{
	calls = 0;
	pbd::setup_capture::request(7, agree);
	check(pbd::setup_capture::take(7));
	check(pbd::setup_capture::confirm(pbd::supported_game::boundary_pc, pbd::supported_game::boundary_lr).valid);
	check(calls == 1 && seen_cia == pbd::supported_game::boundary_pc && seen_lr == pbd::supported_game::boundary_lr);
	// The check belonged to that request; a later request without one saves on the position alone.
	pbd::setup_capture::request(8);
	check(pbd::setup_capture::take(8));
	check(pbd::setup_capture::confirm(pbd::supported_game::boundary_pc, pbd::supported_game::boundary_lr).valid);
	check(calls == 1);
}

PBD_TEST(PbdSetupCapture, AStateTheCheckRefusesIsNotSaved)
{
	calls = 0;
	pbd::setup_capture::request(7, refuse);
	check(pbd::setup_capture::take(7));
	check(!pbd::setup_capture::confirm(pbd::supported_game::boundary_pc, pbd::supported_game::boundary_lr).valid);
	check(calls == 1);
}

PBD_TEST(PbdSetupCapture, AThreadHeldAnywhereElseIsNotSavedAndTheCheckIsNotAsked)
{
	calls = 0;
	// 0x12f80 is the next probed address inside the frame: the position a late capture would leave the thread at.
	pbd::setup_capture::request(7, agree);
	check(pbd::setup_capture::take(7));
	check(!pbd::setup_capture::confirm(0x12f80, pbd::supported_game::boundary_lr).valid);
	pbd::setup_capture::request(7, agree);
	check(pbd::setup_capture::take(7));
	check(!pbd::setup_capture::confirm(pbd::supported_game::boundary_pc, 0x12f84).valid);
	check(calls == 0);
}

namespace
{
	constexpr bool refused_save_releases_and_retries()
	{
		pbd::setup_capture::retry_budget attempts;
		return attempts.begin(100) &&
		       attempts.answer(pbd::setup_capture::save_answer::guarded_hle, 201) == pbd::setup_capture::save_action::retry &&
		       attempts.boundaries == 1 && attempts.refusals == 1 && attempts.begin(220) && attempts.boundaries == 2;
	}

	constexpr bool accepted_save_keeps_the_boundary()
	{
		pbd::setup_capture::retry_budget attempts;
		return attempts.begin(100) &&
		       attempts.answer(pbd::setup_capture::save_answer::accepted, 201) == pbd::setup_capture::save_action::hold &&
		       attempts.refusals == 0;
	}

	constexpr bool boundary_bound_fails_with_the_refusal()
	{
		pbd::setup_capture::retry_budget attempts;
		for (unsigned i = 0; i < pbd::setup_capture::retry_budget::max_boundaries; ++i)
		{
			if (!attempts.begin(100 + i))
				return false;
			const auto result = attempts.answer(pbd::setup_capture::save_answer::guarded_hle, 101 + i);
			if (result != (i + 1 == attempts.max_boundaries ? pbd::setup_capture::save_action::fail : pbd::setup_capture::save_action::retry))
				return false;
		}
		return attempts.last_refusal == pbd::setup_capture::save_answer::guarded_hle &&
		       attempts.failure() == "setup_checkpoint_retry_exhausted" && !attempts.begin(200);
	}

	constexpr bool time_bound_fails_with_the_refusal()
	{
		pbd::setup_capture::retry_budget attempts;
		return attempts.begin(100) &&
		       attempts.answer(pbd::setup_capture::save_answer::guarded_hle, 100 + attempts.max_ms) == pbd::setup_capture::save_action::fail &&
		       attempts.last_refusal == pbd::setup_capture::save_answer::guarded_hle &&
		       attempts.failure() == "setup_checkpoint_retry_exhausted";
	}

	static_assert(refused_save_releases_and_retries());
	static_assert(accepted_save_keeps_the_boundary());
	static_assert(boundary_bound_fails_with_the_refusal());
	static_assert(time_bound_fails_with_the_refusal());
} // namespace

PBD_TEST(PbdSetupCapture, RefusedSaveReleasesAndRetriesAtALaterBoundary)
{
	check(refused_save_releases_and_retries());
	calls = 0;
	pbd::setup_capture::request(17, agree);
	check(pbd::setup_capture::take(17));
	const auto first = pbd::setup_capture::confirm(pbd::supported_game::boundary_pc, pbd::supported_game::boundary_lr);
	check(first.valid && first.verification == "1");
	check(!pbd::setup_capture::take(17));
	pbd::setup_capture::retry(17);
	check(pbd::setup_capture::take(17));
	const auto second = pbd::setup_capture::confirm(pbd::supported_game::boundary_pc, pbd::supported_game::boundary_lr);
	check(second.valid && second.verification == "2" && first.verification == "1");
	check(calls == 2);
}

PBD_TEST(PbdSetupCapture, AcceptedSaveKeepsTheBoundaryUntilTheEmulatorStopsIt)
{
	check(accepted_save_keeps_the_boundary());
}

PBD_TEST(PbdSetupCapture, BoundaryAndTimeBoundsNameTheLastRefusal)
{
	check(boundary_bound_fails_with_the_refusal());
	check(time_bound_fails_with_the_refusal());
	pbd::setup_capture::retry_budget attempts;
	check(attempts.begin(0));
	check(attempts.answer(pbd::setup_capture::save_answer::guarded_hle, 100) == pbd::setup_capture::save_action::retry);
	check(!attempts.begin(attempts.max_ms));
	check(attempts.boundaries == 1 && attempts.failure() == "setup_checkpoint_retry_exhausted");
}

PBD_TEST(PbdSetupCapture, PermanentRefusalsReleaseWithoutRetrying)
{
	for (const auto refusal : {pbd::setup_capture::save_answer::spu_busy, pbd::setup_capture::save_answer::vdec,
			 pbd::setup_capture::save_answer::starting, pbd::setup_capture::save_answer::close_pending,
			 pbd::setup_capture::save_answer::stopped, pbd::setup_capture::save_answer::prepare_aborted})
	{
		pbd::setup_capture::retry_budget attempts;
		check(attempts.begin(0));
		check(attempts.answer(refusal, 10) == pbd::setup_capture::save_action::fail);
		check(attempts.failure() == "setup_checkpoint_save_refused");
		check(attempts.last_refusal == refusal && attempts.refusals == 1);
	}
}

PBD_TEST(PbdSetupCapture, FailureRecordRetainsReasonOpenCallsAndBoundaryCount)
{
	using namespace pbd::setup_capture;
	retry_budget attempts;
	check(attempts.begin(0));
	check(attempts.answer(save_answer::guarded_hle, attempts.max_ms) == save_action::fail);
	const auto record = save_record(attempts, "cellSaveDataAutoSave on PPU \"worker\"", attempts.failure());
	const auto updated = verification_with_save_record("{\"capture_valid\":true,\"checks\":{\"pads\":true}}", record);
	check(updated.value);
	const auto parsed = pbd::json::json_parser(*updated.value).parse();
	check(parsed.value);
	check(parsed.value->find("capture_valid")->truth);
	const auto saved = parsed.value->find("checkpoint_save");
	check(saved && saved->find("status")->text == "setup_checkpoint_retry_exhausted");
	check(saved->find("refusal_reason")->text == "guarded_hle_call_active");
	check(saved->find("boundaries_tried")->text == "1");
	check(saved->find("open_hle_calls")->text == "cellSaveDataAutoSave on PPU \"worker\"");
	const auto replaced = verification_with_save_record(*updated.value, save_record(attempts, "new call", "admitted"));
	check(replaced.value && pbd::json::json_parser(*replaced.value).parse().value);
	check(!verification_with_save_record("[]", record).value);
	check(!verification_with_save_record("broken", record).value);
	const auto large = std::string("{\"observations\":\"") + std::string(8192, 'x') + "\"}";
	check(verification_with_save_record(large, record).value);
}

PBD_TEST(PbdSetupCapture, PendingAdmissionIsNotGuessedFromElapsedTime)
{
	pbd::setup_capture::retry_budget attempts;
	check(attempts.begin(0));
	check(attempts.answer(pbd::setup_capture::save_answer::pending, 100'000) == pbd::setup_capture::save_action::hold);
	check(attempts.refusals == 0 && !attempts.exhausted);
}

PBD_TEST(PbdSetupCapture, ARefusedProbeClearsItsDestinationAndFinishesTheEvidence)
{
	struct log
	{
		std::string text;
		bool closed = false;
		std::size_t write_checked(const char* data, std::size_t size)
		{
			text.append(data, size);
			return size;
		}
		bool close_checked() { closed = true; return true; }
	} evidence;
	bool cleared = false;
	check(pbd::setup_capture::finish_probe(evidence, false, [&] { cleared = true; return true; }));
	check(cleared && evidence.closed && evidence.text == "{\"event\":\"probe_saved\",\"success\":false}\n");
}
