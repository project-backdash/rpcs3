#include "Emu/PBD/core/session/pbd_session_mode.h"

#include <cstdio>
#include <string_view>

int main(int argc, char** argv)
{
	if (argc != 2)
		return 1;

	const std::string_view expected = argv[1];
	if (expected != "constant" && expected != "varying")
		return 1;
	if (pbd::session_mode::gpu_timestamps_constant() != (expected == "constant"))
	{
		std::fprintf(stderr, "Expected %s GPU timestamps\n", argv[1]);
		return 1;
	}
	return 0;
}
