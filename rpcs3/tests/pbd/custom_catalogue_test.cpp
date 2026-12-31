#include "pbd_test.h"

#include "Emu/PBD/core/customs/pbd_custom_catalogue_format.h"
#include "Emu/PBD/core/game/pbd_code_digest.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

using pbd::test::check;

PBD_TEST(PbdCustomCatalogue, ReadsBigEndianRowsAndRejectsBadLayout)
{
	using namespace pbd::custom_catalogue;
	std::array<std::uint8_t, file_size> file{};
	std::copy(magic.begin(), magic.end(), file.begin());
	pbd::bytes::put_be32(file.data() + magic.size(), row_count);
	std::array<std::uint8_t, pairs_size> pairs{};
	pairs[1] = 6;
	pairs[3] = 1;
	file[header_size + 8] = 0x80;
	file[header_size + row_size - 3] = 3;
	file[header_size + row_size - 2] = 6;
	file[header_size + row_size - 1] = 2;
	const auto parsed = parse(file, pairs);
	check(parsed && (*parsed)[0].fighter == 6 && (*parsed)[0].costume == 1);
	check((*parsed)[0].dressable && (*parsed)[0].items[0][1] == (std::uint64_t{1} << 63));
	check((*parsed)[0].colours == std::array<std::uint8_t, 3>{3, 6, 2} && !parsed->back().dressable);
	check(!parse(std::span(file).first(file_size - 1), pairs), "short catalogue");
	check(!parse(file, std::span(pairs).first(pairs_size - 1)), "short pair table");
	file[header_size + row_size - 1] = 33;
	check(!parse(file, pairs), "colour count above 32");
	file[header_size + row_size - 1] = 2;
	pairs[2] = 1;
	check(!parse(file, pairs), "invalid pair entry");
	pairs[2] = 0;
	file[0] ^= 1;
	check(!parse(file, pairs), "wrong magic");
}
