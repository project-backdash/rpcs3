// The rows of peer-transport.jsonl that the launcher reads, with the largest and the most negative value each field takes.
#include "pbd_test.h"

#include "Emu/PBD/core/peer/pbd_transport_rows.h"

#include <cstdint>
#include <optional>

using pbd::test::check_bytes;
namespace rows = pbd::transport_rows;

namespace
{
	constexpr std::uint32_t largest = 4294967295u;
	constexpr std::int32_t lowest = -2147483647 - 1;
} // namespace

PBD_TEST(PbdTransportRows, ARoundTripIsInMicroseconds)
{
	check_bytes(rows::round_trip(4000000000u, 1999999), "{\"type\":\"rtt\",\"boundary\":4000000000,\"rtt_us\":1999999}\n");
}

PBD_TEST(PbdTransportRows, TheLeadKeepsItsSign)
{
	const rows::lead now{
		.milliticks = lowest,
		.smoothed_milliticks = 2147483647,
		.remote_milliticks = -1500,
		.error_milliticks = -7,
		.slew_pending_us = -33334,
		.slewed_us = 16667,
		.one_way_us = 4000000000u,
	};
	check_bytes(rows::advantage(largest, now),
		"{\"type\":\"advantage\",\"boundary\":4294967295,\"milliticks\":-2147483648,\"smoothed_milliticks\":2147483647,\"remote_milliticks\":-1500,"
		"\"error_milliticks\":-7,\"slew_pending_us\":-33334,\"slewed_us\":16667,\"one_way_us\":4000000000}\n");
}

PBD_TEST(PbdTransportRows, AHoldSaysWhetherItWasLockstep)
{
	check_bytes(rows::hold(largest, true, 18446744073709551615u, 8),
		"{\"type\":\"hold\",\"boundary\":4294967295,\"lockstep\":true,\"ns\":18446744073709551615,\"ahead0\":8}\n");
	check_bytes(rows::hold(7, false, 0, 0), "{\"type\":\"hold\",\"boundary\":7,\"lockstep\":false,\"ns\":0,\"ahead0\":0}\n");
}

PBD_TEST(PbdTransportRows, TheOpeningDelayNamesTheOtherSeatOnlyWhenItHasItsOwn)
{
	check_bytes(rows::delay_decided(30, 0, 2000000, 32, 3),
		"{\"type\":\"input_delay_decided\",\"boundary\":30,\"rtt_smallest_us\":0,\"rtt_median_us\":2000000,\"samples\":32,\"input_delay\":3}\n");
	check_bytes(rows::delay_applied(40, 3, std::nullopt), "{\"type\":\"input_delay_applied\",\"boundary\":40,\"input_delay\":3}\n");
	check_bytes(rows::delay_applied(40, 5, 0), "{\"type\":\"input_delay_applied\",\"boundary\":40,\"input_delay\":5,\"opponent_delay\":0}\n");
}

PBD_TEST(PbdTransportRows, ADelayChangeNamesItsSeat)
{
	check_bytes(rows::round_delay(largest, 1, 2), "{\"type\":\"round_delay_applied\",\"boundary\":4294967295,\"role\":1,\"input_delay\":2}\n");
	check_bytes(rows::delay_step(largest, 1, 5, 4, false),
		"{\"type\":\"input_delay_step\",\"boundary\":4294967295,\"role\":1,\"from\":5,\"to\":4,\"lockstep\":false}\n");
	check_bytes(rows::delay_step(9, 0, 1, 2, true),
		"{\"type\":\"input_delay_step\",\"boundary\":9,\"role\":0,\"from\":1,\"to\":2,\"lockstep\":true}\n");
}

PBD_TEST(PbdTransportRows, OnlyTheFirstSegmentNamesTheProcessor)
{
	const auto cpu = "AMD \"Ryzen\" 7 5800X3D\\8-Core\tProcessor";
	check_bytes(rows::segment_digest(0, 0, 0x811c9dc5u, largest, 1, cpu),
		"{\"type\":\"session_segment_digest\",\"segment\":0,\"boundary\":0,\"digest\":2166136261,\"session\":4294967295,\"role\":1,"
		"\"cpu_model\":\"AMD \\\"Ryzen\\\" 7 5800X3D\\\\8-Core\\u0009Processor\"}\n");
	check_bytes(rows::segment_digest(largest, 4000000000u, 0, 7, 0, cpu),
		"{\"type\":\"session_segment_digest\",\"segment\":4294967295,\"boundary\":4000000000,\"digest\":0,\"session\":7,\"role\":0}\n");
}
