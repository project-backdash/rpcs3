#include "pbd_test.h"

#include "Emu/PBD/core/game/pbd_random_caller.h"

#include <map>
#include <utility>
#include <vector>

using pbd::test::check;

namespace
{
	struct memory
	{
		std::map<std::uint32_t, std::uint8_t> bytes;
		std::vector<std::pair<std::uint32_t, std::size_t>> reads;

		void put64(std::uint32_t at, std::uint64_t value)
		{
			for (std::uint32_t i = 0; i < 8; ++i)
				bytes[at + i] = static_cast<std::uint8_t>(value >> (56 - 8 * i));
		}

		template <typename Value>
		bool operator()(std::uint32_t at, Value& value)
		{
			reads.emplace_back(at, sizeof(value));
			value = 0;
			for (std::uint32_t i = 0; i < sizeof(value); ++i)
			{
				const auto it = bytes.find(at + i);
				if (it == bytes.end())
					return false;
				value = static_cast<Value>((value << 8) | it->second);
			}
			return true;
		}
	};
} // namespace

PBD_TEST(PbdRandomCaller, ReadsTheWholeBigEndianBackChain)
{
	for (const auto lr : {0x66b14u, 0x66db0u, 0x162204u, 0x1622bcu})
	{
		memory mem;
		mem.put64(0x1000, 0x2000);
		mem.put64(0x2010, 0x293320);
		check(pbd::random_caller::mt_caller(lr, 0x1000, mem) == 0x293320);
		check(mem.reads == std::vector<std::pair<std::uint32_t, std::size_t>>{{0x1000, 8}, {0x2010, 8}});
	}
}

PBD_TEST(PbdRandomCaller, DirectCallersDoNotReadMemory)
{
	for (const auto lr : {0x66b10u, 0x66db4u, 0x162200u, 0x1622c0u, 0x1234u})
	{
		memory mem;
		check(pbd::random_caller::mt_caller(lr, 0x1000, mem) == lr);
		check(mem.reads.empty());
	}
}

PBD_TEST(PbdRandomCaller, UnreadableOrNullFramesKeepTheWrapper)
{
	for (const auto back : {0ull, 0x2000ull})
	{
		memory mem;
		mem.put64(0x1000, back);
		check(pbd::random_caller::mt_caller(0x66b20, 0x1000, mem) == 0x66b20);
	}
	memory mem;
	check(pbd::random_caller::mt_caller(0x66b20, 0x1000, mem) == 0x66b20);
}

PBD_TEST(PbdRandomCaller, RejectsFramesOutsideGuestAddressSpace)
{
	memory mem;
	check(pbd::random_caller::mt_caller(0x66b20, 0xfffffff9, mem) == 0x66b20);
	check(mem.reads.empty());
	for (const auto back : {0x100002000ull, 0xffffffe9ull, 0xfffffff0ull, 0xffffffffffffffffull})
	{
		memory invalid;
		invalid.put64(0x1000, back);
		check(pbd::random_caller::mt_caller(0x66b20, 0x1000, invalid) == 0x66b20);
		check(invalid.reads == std::vector<std::pair<std::uint32_t, std::size_t>>{{0x1000, 8}});
	}
}

PBD_TEST(PbdRandomCaller, BothLinkageSlotsMustBeFullyReadable)
{
	for (const auto missing : {0x1007u, 0x2017u})
	{
		memory mem;
		mem.put64(0x1000, 0x2000);
		mem.put64(0x2010, 0x293320);
		mem.bytes.erase(missing);
		check(pbd::random_caller::mt_caller(0x66b20, 0x1000, mem) == 0x66b20);
	}
}

PBD_TEST(PbdRandomCaller, AllowsTheLastCompleteLinkageSlot)
{
	memory mem;
	mem.put64(0x1000, 0xffffffe8);
	mem.put64(0xfffffff8, 0x293320);
	check(pbd::random_caller::mt_caller(0x66b20, 0x1000, mem) == 0x293320);
	check(mem.reads == std::vector<std::pair<std::uint32_t, std::size_t>>{{0x1000, 8}, {0xfffffff8, 8}});
}
