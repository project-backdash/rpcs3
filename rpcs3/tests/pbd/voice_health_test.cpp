#include "pbd_test.h"

#include "Emu/PBD/core/session/pbd_voice_health.h"

using pbd::test::check;

PBD_TEST(PbdVoiceHealth, DetectsSustainedAllocationLossWithoutClaimLock)
{
	pbd::voice_health::monitor health;
	health.observe(true, 0);
	for (unsigned i = 0; i < 8; ++i)
		health.observe(false, i * 1000000u);
	check(health.successes == 1 && health.failures == 8 && health.exhausted == 1);
	health.observe(false, 8000000);
	check(health.exhausted == 1);
	health.observe(true, 9000000);
	check(health.streak == 0);
	for (unsigned i = 0; i < 8; ++i)
		health.observe(false, 10000000u + i * 1000000u);
	check(health.exhausted == 2 && health.max_streak == 9);
}

PBD_TEST(PbdVoiceHealth, BriefSaturationAndSuccessfulAllocationsDoNotReportExhaustion)
{
	pbd::voice_health::monitor health;
	for (unsigned i = 0; i < 1000; ++i)
	{
		health.observe(false, i * 10000u);
		health.observe(true, i * 10000u);
	}
	check(health.exhausted == 0 && health.max_streak == 1);
	for (unsigned i = 0; i < 8; ++i)
		health.observe(false, 10000000u + i);
	check(health.exhausted == 0);
}
