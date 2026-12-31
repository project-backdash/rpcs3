#pragma once

// Which of the game's memory a rollback puts back: the pages every checkpoint copies, the bytes no rewind may touch and
// where undo capture may protect pages.

#include "Emu/PBD/core/game/pbd_game_addresses.h"

#include <array>
#include <utility>

namespace pbd::game_address
{
	// First byte and the byte after the last.
	using checkpoint_span = std::pair<u32, u32>;

	// The pages every checkpoint copies.
	inline constexpr std::array<checkpoint_span, 135> static_ranges{{
		{0x10052000, 0x10054000},
		{0x10065000, 0x10066000},
		{0x10068000, 0x10069000},
		{0x10082000, 0x10083000},
		{0x1008e000, 0x10097000},
		{0x10098000, 0x1009b000},
		{0x1009d000, 0x100a2000},
		{0x100a3000, 0x100a5000},
		{0x100b0000, 0x100b1000},
		{0x1041c000, 0x1041d000},
		{0x10420000, 0x10424000},
		{0x10425000, 0x10459000},
		{0x104cb000, 0x104cd000},
		{0x104eb000, 0x104ec000},
		{0x104ed000, 0x104ee000},
		{0x10509000, 0x1050a000},
		{0x10532000, 0x10533000},
		{0x10539000, 0x1053a000},
		{0x10546000, 0x10548000},
		{0x1054a000, 0x1054b000},
		{0x10612000, 0x10613000},
		{0x1061f000, 0x10620000},
		{0x10622000, 0x10623000},
		{0x10624000, 0x10628000},
		{0x1062c000, 0x1062f000},
		{0x10631000, 0x10632000},
		{0x10633000, 0x10635000},
		{0x10638000, 0x1063b000},
		{0x1063d000, 0x1063f000},
		{0x10640000, 0x10642000},
		{0x10644000, 0x10645000},
		{0x10649000, 0x1064f000},
		{0x10652000, 0x10658000},
		{0x1065b000, 0x1065c000},
		{0x10660000, 0x1066a000},
		{0x1066e000, 0x1066f000},
		{0x10672000, 0x10673000},
		{0x10677000, 0x10678000},
		{0x1067b000, 0x1067c000},
		{0x106c8000, 0x106ca000},
		{0x106cd000, 0x106cf000},
		{0x106d1000, 0x106d3000},
		{0x106d4000, 0x106d5000},
		{0x1073d000, 0x1073e000},
		{0x1073f000, 0x10740000},
		{0x10742000, 0x10747000},
		{0x10748000, 0x1074c000},
		{0x1074d000, 0x1074e000},
		{0x1074f000, 0x10750000},
		{0x10752000, 0x10754000},
		{0x20000000, 0x20001000},
		{0x20010000, 0x20011000},
		{0x40000000, 0x40001000},
		{0x4000a000, 0x4000b000},
		{0x4000d000, 0x4000e000},
		{0x40011000, 0x40012000},
		{0x4001a000, 0x4001c000},
		{0x4002d000, 0x4002e000},
		{0x40049000, 0x4004a000},
		{0x400ca000, 0x400db000},
		{0x40766000, 0x4076e000},
		{0x40790000, 0x40791000},
		{0x40792000, 0x40793000},
		{0x40797000, 0x40798000},
		{0x4079b000, 0x4079d000},
		{0x415c3000, 0x415c4000},
		{0x41605000, 0x41606000},
		{0x41a04000, 0x41a06000},
		{0x41a4a000, 0x41a4f000},
		{0x41a50000, 0x41a53000},
		{0x41a54000, 0x41a56000},
		{0x41a60000, 0x41a61000},
		{0x41b4a000, 0x41b4c000},
		{0x41b50000, 0x41b56000},
		{0x41cea000, 0x41cec000},
		{0x41d39000, 0x41d3e000},
		{0x41d3f000, 0x41d43000},
		{0x41d45000, 0x41d47000},
		{0x41d50000, 0x41d53000},
		{0x41e74000, 0x41e76000},
		{0x41e79000, 0x41e7f000},
		{0x421fc000, 0x421fe000},
		{0x42203000, 0x42207000},
		{0x4226f000, 0x42270000},
		{0x422b5000, 0x422b7000},
		{0x422cb000, 0x422ce000},
		{0x42385000, 0x42387000},
		{0x4238e000, 0x42390000},
		{0x42393000, 0x42395000},
		{0x42397000, 0x42398000},
		{0x42399000, 0x4239b000},
		{0x423a4000, 0x423a8000},
		{0x425dd000, 0x425de000},
		{0x425e3000, 0x425e6000},
		{0x42633000, 0x42637000},
		{0x4272f000, 0x42730000},
		{0x42c3b000, 0x42c3c000},
		{0x43b3d000, 0x43b3e000},
		{0x43b4c000, 0x43b4e000},
		{0x43baa000, 0x43bab000},
		{0x43d00000, 0x43d01000},
		{0x43d08000, 0x43d09000},
		{0x43d10000, 0x43d20000},
		{0x43d21000, 0x43d23000},
		{0x43d26000, 0x43d6f000},
		{0x43d73000, 0x43d78000},
		{0x43d7c000, 0x43d81000},
		{0x43d85000, 0x43d8a000},
		{0x43d8f000, 0x43d90000},
		{0x43ea0000, 0x43ea1000},
		{0x43ea8000, 0x43ea9000},
		{0x43eb0000, 0x43ec0000},
		{0x43ec1000, 0x43ec3000},
		{0x43ec6000, 0x43f0f000},
		{0x43f13000, 0x43f18000},
		{0x43f1c000, 0x43f21000},
		{0x43f25000, 0x43f2a000},
		{0x43f2e000, 0x43f30000},
		{0x444f9000, 0x4450f000},
		{0x44510000, 0x44525000},
		{0x44526000, 0x44528000},
		{0x44529000, 0x4452a000},
		{0x4452b000, 0x4452c000},
		{0x4452d000, 0x4452e000},
		{0x4452f000, 0x44530000},
		{0x44531000, 0x44532000},
		{0x44533000, 0x44535000},
		{0x44537000, 0x44542000},
		{0x44543000, 0x44547000},
		{0x44548000, 0x4454a000},
		{0x4454b000, 0x44561000},
		{0x44562000, 0x44565000},
		{0x44566000, 0x44567000},
		{0x445f8000, 0x44602000},
		{0xd001d000, 0xd0021000},
	}};
	// Every checkpoint and rewind leaves these bytes as they are: other threads own them, and those threads are not rewound.
	inline constexpr std::array<checkpoint_span, 34> checkpoint_exclusions{{
		// The sound library's threads. The first holds the music decoder's position in its stream: rewound, the decoder gets the
		// same bytes twice and the music stops.
		{0x4000d010, 0x4000d1f0},
		{0x40011a00, 0x40011cc0},
		{0x4001ad50, 0x4001b390},
		{0x4002d560, 0x4002d7a0},
		// The frame counter the game and the RSX pass between them. Rewound, the RSX waits for a frame that never comes.
		{rsx_handshake, rsx_handshake + 4},
		// The pad record that the pad reading thread copies; a match's inputs do not come from it.
		{0x10099f38, 0x10099f6c},
		// The SPURS kernel's control block. An SPU halts when it finds this in an earlier state.
		{0x10752b80, 0x10754b80},
		// The locks: the kernel keeps its own half of each. The main thread holds none of them at a boundary.
		{lwmutexes[0], lwmutexes[0] + lwmutex_bytes},
		{lwmutexes[1], lwmutexes[1] + lwmutex_bytes},
		{lwmutexes[2], lwmutexes[2] + lwmutex_bytes},
		{lwmutexes[3], lwmutexes[3] + lwmutex_bytes},
		{lwmutexes[4], lwmutexes[4] + lwmutex_bytes},
		{lwmutexes[5], lwmutexes[5] + lwmutex_bytes},
		{lwmutexes[6], lwmutexes[6] + lwmutex_bytes},
		{lwmutexes[7], lwmutexes[7] + lwmutex_bytes},
		{lwmutexes[8], lwmutexes[8] + lwmutex_bytes},
		{lwmutexes[9], lwmutexes[9] + lwmutex_bytes},
		{lwmutexes[10], lwmutexes[10] + lwmutex_bytes},
		{lwmutexes[11], lwmutexes[11] + lwmutex_bytes},
		{lwmutexes[12], lwmutexes[12] + lwmutex_bytes},
		{lwmutexes[13], lwmutexes[13] + lwmutex_bytes},
		{lwmutexes[14], lwmutexes[14] + lwmutex_bytes},
		{0x104cb5c8, 0x104cb5e0}, // the pad reading thread's lock
		// The rest of the effect pool's last page: a table that never changes.
		{0x4078aec0, 0x4078b000},
		// The sound library's voices, which its threads rewrite all the time.
		{0x4000d1f0, 0x4000e000},
		{0x400119c0, 0x40011a00},
		{0x40011cc0, 0x40012000},
		{0x4001a8a0, 0x4001abc0},
		{0x4001b390, 0x4001c000},
		{0x4002d4e8, 0x4002d560},
		{0x4002d7a0, 0x4002e000},
		// The end of the file requests' free list, used by the thread that reads files.
		{0x10752000, 0x10752034},
		// The sound library's handles and its count of voices in use. A voice taken in a pass that is rewound stays taken, and a
		// rewound handle could not give it back.
		{0x4000a7d4, 0x4000b000},
		{0x106d4608, 0x106d4610},
	}};
	// libgcm's data segment is denied too; it moves with the firmware load order, so the session reads it from the loaded
	// module.
	inline constexpr std::array<checkpoint_span, 2> undo_deny{{
		{0x50000000, 0x60000000},
		{0x40000000, 0x40100000},
	}};
	inline constexpr std::array<checkpoint_span, 4> checkpoint_io_allowed{{
		{0x40500000, 0x42c3c000},
		{0x42cc1000, 0x4313c000},
		{0x431c1000, 0x4363c000},
		{0x436c1000, 0x45c00000},
	}};
	// Every rewind leaves these bytes live. The graphics worker can still follow the links in its queue.
	inline constexpr std::array<checkpoint_span, 8> write_exclusions{{
		{input_ring - 4, input_counter},
		{0x1062474c, 0x10624750},
		{0x106d4554, 0x106d4608},
		{geometry_manager, 0x10749948},
		{0x107520b0, 0x107520e0},
		{0x107521d4, 0x107521e0},
		{0x40011700, 0x400119c0},
		{0x4002d320, 0x4002d4e8},
	}};

	namespace detail
	{
		constexpr bool in_order(const auto& spans)
		{
			for (std::size_t i = 0; i < spans.size(); ++i)
				if (spans[i].first >= spans[i].second || (i && spans[i - 1].second > spans[i].first))
					return false;
			return true;
		}
		constexpr bool whole_pages(const auto& spans)
		{
			for (const auto& [begin, end] : spans)
				if ((begin | end) & 0xfff)
					return false;
			return true;
		}
	} // namespace detail
	static_assert(detail::in_order(static_ranges) && detail::whole_pages(static_ranges));
	static_assert(detail::whole_pages(undo_deny) && detail::in_order(checkpoint_io_allowed) && detail::whole_pages(checkpoint_io_allowed));
} // namespace pbd::game_address
