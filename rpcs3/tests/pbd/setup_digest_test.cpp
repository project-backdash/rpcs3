#include "pbd_test.h"

#include "Emu/PBD/core/peer/pbd_peer_announcements.h"
#include "Emu/PBD/core/session/pbd_setup_digest.h"

#include <array>
#include <cstring>
#include <string_view>
#include <vector>

using pbd::test::check;

namespace
{
	using namespace pbd::setup_digest;

	// Guest memory holding the save image and both records; everything else is unmapped.
	struct memory
	{
		std::vector<u8> image = std::vector<u8>(save_size), table = std::vector<u8>(2 * record_stride);
		bool readable = true;
		u32 hole = 0; // a chunk that starts here cannot be read either (0: none)
		u8* at(u32 address)
		{
			if (address >= save_image && address < save_image + save_size)
				return image.data() + (address - save_image);
			if (address >= records && address < records + 2 * record_stride)
				return table.data() + (address - records);
			return nullptr;
		}
		bool read(u32 address, std::span<u8> out)
		{
			u8* source = at(address);
			if (!readable || (hole && address == hole) || !source || !at(address + static_cast<u32>(out.size()) - 1))
				return false;
			std::memcpy(out.data(), source, out.size());
			return true;
		}
		parts now()
		{
			return digest([this](u32 address, std::span<u8> out)
				{
					return read(address, out);
				});
		}
	};

	bool same(const parts& a, const parts& b)
	{
		return a.save == b.save && a.record0 == b.record0 && a.record1 == b.record1;
	}

	// Copies the image into both records, as the game does when VS starts.
	void enter_vs(memory& m)
	{
		for (u32 side = 0; side < 2; side++)
			std::memcpy(m.table.data() + side * record_stride + record_save, m.image.data(), save_size);
	}

	// A new install's save, copied into both records.
	memory installed()
	{
		memory m;
		for (u32 i = 0; i < save_size; i++)
			m.image[i] = static_cast<u8>(i * 31 + 7);
		enter_vs(m);
		return m;
	}

	// A new install's checkpoint: default preferences, keys and last characters 5/6, copied into both records.
	memory first_checkpoint()
	{
		memory fresh;
		const u8 prefs[] = {1, 2, 2, 0, 0, 0, 1, 12, 12, 12, 0};
		std::memcpy(fresh.image.data() + 4, prefs, sizeof(prefs));
		fresh.image[0x33] = 5;
		fresh.image[0x37] = 6;
		std::memcpy(fresh.image.data() + 0x2d14, "2026093018293960265", 19);
		for (u32 i = 0x1d8c0; i < 0x1d970; i++)
			fresh.image[i] = static_cast<u8>(i * 7);
		enter_vs(fresh);
		return fresh;
	}
} // namespace

PBD_TEST(PbdSetupDigest, InstallTimeAndSoundOptionsNeverChangePeerAgreement)
{
	const memory fresh = first_checkpoint();
	const parts base = first_checkpoint().now();

	// Another new install: its save was created at another time, so the stamp and the block derived from it differ.
	memory other = fresh;
	std::memcpy(other.image.data() + 0x2d14, "2026100613454712345", 19);
	for (u32 i = 0x1d8c0; i < 0x1d970; i++)
		other.image[i] = static_cast<u8>(i * 13 + 1);
	enter_vs(other);
	check(same(other.now(), base));

	// Each player's Sound Options land in the save image at the first owner boundary; they never refuse a session.
	other.image[0x0a] = 0;
	other.image[0x0b] = 3;
	other.image[0x0e] = 1;
	check(same(other.now(), base));
	// Nor when VS starts after that boundary and both records copy them, in any game of a set.
	other.image[0x0c] = 14;
	other.image[0x0d] = 0;
	enter_vs(other);
	check(same(other.now(), base));
}

PBD_TEST(PbdSetupDigest, TheDigestOfASaveNeverChangesItsValue)
{
	const parts fresh = first_checkpoint().now(), whole = installed().now();
	check(fresh.save == 0x614b0191u && fresh.record0 == 0x802d3cd1u && fresh.record1 == 0x802d3cd1u, "a new install");
	check(whole.save == 0x698bd5f8u && whole.record0 == 0x1e96b6b8u && whole.record1 == 0x1e96b6b8u, "a save with every byte set");
}

PBD_TEST(PbdSetupDigest, APlayedSaveDiffersFromANewInstall)
{
	const memory fresh = first_checkpoint();
	const parts base = first_checkpoint().now();
	// A PC that had finished matches: its save holds other last characters, play counts and flags.
	for (const u32 offset : {0x2cu, 0x33u, 0x4fu, 0x46bbu, 0x4867u})
	{
		memory played = fresh;
		played.image[offset] ^= 1;
		enter_vs(played);
		const parts p = played.now();
		check(p.save != base.save && p.record0 != base.record0 && p.record1 != base.record1);
	}
}

PBD_TEST(PbdSetupDigest, EachRecordIsComparedOnItsOwn)
{
	const memory fresh = first_checkpoint();
	const parts base = first_checkpoint().now();
	// The records are compared on their own: the save copy, the record head and the record tail.
	for (const u32 offset : {0u, 0xfu, record_save + 0x09, record_save + 0x0f, record_save + 0x33, record_save + 0x2d13,
			 record_save + 0x2d30, record_save + 0x1d8bf, record_save + 0x1d970, record_stride - 1})
	{
		memory changed = fresh;
		changed.table[offset] ^= 0x80;
		const parts p = changed.now();
		check(p.save == base.save && p.record0 != base.record0 && p.record1 == base.record1);
		changed = fresh;
		changed.table[record_stride + offset] ^= 0x80;
		const parts q = changed.now();
		check(q.save == base.save && q.record0 == base.record0 && q.record1 != base.record1);
	}
}

PBD_TEST(PbdSetupDigest, TheExcludedSpansEndAtTheirEdges)
{
	const memory fresh = first_checkpoint();
	const parts base = first_checkpoint().now();
	// The excluded spans end exactly at their edges in the image too.
	for (const u32 offset : {0x09u, 0x0fu, 0x2d13u, 0x2d30u, 0x1d8bfu, 0x1d970u, save_size - 1})
	{
		memory changed = fresh;
		changed.image[offset] ^= 0x80;
		check(changed.now().save != base.save);
	}
	for (const u32 offset : {0x0au, 0x0eu, 0x2d14u, 0x2d2fu, 0x1d8c0u, 0x1d96fu})
	{
		memory changed = fresh;
		changed.image[offset] ^= 0x80;
		check(same(changed.now(), base));
		changed = fresh;
		changed.table[record_save + offset] ^= 0x80;
		changed.table[record_stride + record_save + offset] ^= 0x80;
		check(same(changed.now(), base));
	}
}

PBD_TEST(PbdSetupDigest, TheFirstSegmentBindsTheEffectiveCodeTargetAndRequiresCompleteRecords)
{
	parts setup{1, 2, 3};
	const auto baseline = start_state(0x12345678, setup, "haswell");
	check(baseline == 0x8610f069u, "the existing first segment word changed");
	const auto other = start_state(0x12345678, setup, "skylake-avx512");
	check(other && other != baseline);
	setup.complete = false;
	check(!start_state(0x12345678, setup, "haswell"));
}

PBD_TEST(PbdSetupDigest, AStartDifferenceDoesNotIdentifyTheSave)
{
	pbd::peer_announcements::session_digests here;
	here.segment.take(1, 5);
	here.receive({.state_segment = 1, .state = 6});
	check(here.mismatch() && std::string_view(here.mismatch()) == "session_start_state_mismatch");
	check(std::string_view(segment_mismatch_guard(2)) == "session_segment_state_mismatch");
	check(std::string_view(segment_mismatch_guard(9)) == "session_segment_state_mismatch");
}

PBD_TEST(PbdSetupDigest, StartAgreementOnlyReportsWhatBothSidesSent)
{
	using pbd::peer_announcements::session_digests;
	session_digests here;
	here.options.take(session_digests::start_options_seq, 5);
	here.receive({.options_seq = session_digests::start_options_seq, .options = 5, .state_segment = 1, .state = 7});
	check(std::string_view(here.start_agreement()) == "Start options match. Start state was not compared.");
	here.segment.take(1, 7);
	check(std::string_view(here.start_agreement()) == "Start options and state match.");
	here.segment.take(1, 8);
	check(std::string_view(here.start_agreement()) == "Start options match. Start state differs." && here.mismatch());
}

PBD_TEST(PbdSetupDigest, TheSecondOfTwoDigestsIsComparedWhicheverPcWasFirst)
{
	using pbd::peer_announcements::session_digests;
	const auto message = [](u32 segment, u32 value)
	{
		return pbd::peer_message::digest_fields{.state_segment = segment, .state = value};
	};
	session_digests here;
	here.segment.take(1, 5);
	check(!here.segment.compared() && !here.mismatch(), "this PC is first");
	here.receive(message(2, 6));
	check(!here.segment.compared() && !here.mismatch(), "a segment this PC has not reached");
	here.receive(message(1, 5));
	check(here.segment.compared() && !here.mismatch(), "equal");
	here.segment.take(2, 7);
	check(std::string_view(here.mismatch()) == "session_segment_state_mismatch", "the other PC was first");

	session_digests options;
	options.options.take(session_digests::start_options_seq, 5);
	options.receive({.options_seq = session_digests::start_options_seq, .options = 6});
	check(std::string_view(options.mismatch()) == "session_options_mismatch");
	// A match start's options take the place of the session start's, and only equal numbers are compared.
	options.options.take(8, 6);
	check(!options.options.compared() && !options.mismatch());

	session_digests stage;
	stage.receive({.stage_match = 1, .stage = 5});
	stage.stage.take(1, 6);
	check(std::string_view(stage.mismatch()) == "session_stage_mismatch");
	const auto sent = stage.message();
	check(sent.stage_match == 1 && sent.stage == 6 && !sent.options_seq && !sent.state_segment);
}

// A digest never changes after it was sent. The first one of a number counts, however often and in which order they come.
PBD_TEST(PbdSetupDigest, TheFirstDigestOfANumberCounts)
{
	using pbd::peer_announcements::session_digests;
	const auto value = [](u32 number)
	{
		return number * 0x9e3779b1u;
	};
	session_digests here;
	const auto receive = [&](u32 number, u32 digest)
	{
		here.receive({.stage_match = number, .stage = digest, .options_seq = number, .options = digest, .state_segment = number, .state = digest});
	};
	const auto take = [&](u32 number)
	{
		for (auto* digest : {&here.segment, &here.options, &here.stage})
			digest->take(number, value(number));
	};
	// Every message comes twice and the one before it late. Either PC is the first to reach a number.
	for (u32 number = 1; number <= 40; ++number)
	{
		if (number % 2)
			take(number);
		for (const u32 heard : {number, number - 1, number})
			receive(heard, value(heard));
		if (number % 2 == 0)
			take(number);
		check(here.segment.compared() && here.options.compared() && here.stage.compared() && !here.mismatch(), "equal games were taken for different ones");
	}
	receive(41, value(41));
	receive(41, value(41) ^ 1);
	take(41);
	check(!here.mismatch(), "a later value took the first one's place");
}

PBD_TEST(PbdSetupDigest, ReorderedDigestsCannotReplaceTheFirstCurrentValue)
{
	using pbd::peer_announcements::session_digests;
	session_digests here;
	here.options.take(session_digests::start_options_seq, 5);
	here.receive({.options_seq = session_digests::start_options_seq, .options = 5});
	here.options.take(7, 6);
	here.stage.take(8, 9);
	here.segment.take(8, 9);
	// The peer is one ahead. Late opening options share slot zero with match eight.
	here.receive({.stage_match = 9, .stage = 17, .options_seq = 8, .options = 16, .state_segment = 9, .state = 18});
	here.receive({.stage_match = 1, .stage = 1, .options_seq = session_digests::start_options_seq, .options = 5, .state_segment = 1, .state = 1});
	here.options.take(8, 16);
	here.stage.take(9, 17);
	here.segment.take(9, 18);
	check(here.options.compared() && here.stage.compared() && here.segment.compared() && !here.mismatch());
	here.receive({.stage_match = 9, .stage = 3, .options_seq = 8, .options = 3, .state_segment = 9, .state = 3});
	check(!here.mismatch());
	here.stage.take(9, 3);
	check(here.mismatch() && std::string_view(here.mismatch()) == "session_stage_mismatch");
}

PBD_TEST(PbdSetupDigest, ADigestOfReadableMemoryIsComplete)
{
	memory m = installed();
	check(m.now().complete, "every chunk of the save image and both records was read");
}

PBD_TEST(PbdSetupDigest, FightMoneyNeverChangesPeerAgreement)
{
	memory m = installed();
	const auto before = m.now();
	for (const u32 base : {save_image, records + record_save, records + record_stride + record_save})
		for (u32 i = 0; i < 4; ++i)
		{
			*m.at(base + 0x408 + i) ^= 0xff;
			check(same(before, m.now()), "cosmetic money never changes a peer's setup digest");
		}
	for (const u32 offset : {0x407u, 0x40cu})
	{
		memory changed = installed();
		*changed.at(save_image + offset) ^= 0xff;
		check(changed.now().save != before.save, "the adjacent profile size and name remain checked");
	}
}

PBD_TEST(PbdSetupDigest, AnUnreadableChunkMarksTheDigestIncompleteWithItsOwnEndReason)
{
	memory m = installed();
	const parts base = m.now();
	m.hole = records + record_stride + 4096; // the second record's second chunk
	const parts p = m.now();
	check(!p.complete, "one unreadable chunk is enough");
	check(p.save == base.save && p.record0 == base.record0 && p.record1 != base.record1, "only the hash over the hole changes");
	m.hole = 0;
	m.readable = false;
	check(!m.now().complete, "nothing readable is incomplete too");
	check(std::string_view(setup_unreadable_guard) == "session_setup_unreadable" &&
			  std::string_view(setup_unreadable_guard) != segment_mismatch_guard(1),
		"an incomplete digest has its own end reason, not the setup mismatch");
}

PBD_TEST(PbdSetupDigest, AnIncompleteDigestStillLogsComparableValues)
{
	memory a = installed(), b = installed();
	a.readable = b.readable = false;
	const parts pa = a.now(), pb = b.now();
	check(same(pa, pb), "unreadable bytes hash as 0xee on every PC, so two logs can be compared");
	check(!same(pa, installed().now()), "and never as the readable values");
}
