#include "Emu/PBD/core/game/pbd_executable_profile.h"
#include "Emu/PBD/core/peer/pbd_peer_auth.h"
#include "Emu/PBD/core/peer/pbd_peer_key_pipe.h"
#include "Emu/PBD/core/replay/pbd_replay_checkpoint.h"
#include "Emu/PBD/core/replay/pbd_replay_pacing.h"
#include "Emu/PBD/core/session/pbd_fight_tape.h"
#include "Emu/PBD/core/session/pbd_emulator_identity.h"
#include "Emu/PBD/core/util/pbd_platform.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include <iostream>

namespace pbd::example
{
	bool relocated_mapping();
	bool correct_late_input(std::string_view title, std::string_view hash);
}

int main()
{
	const auto fail = [](int code, const char* test)
	{
		std::cerr << test << " failed\n";
		return code;
	};
	if (!pbd::example::relocated_mapping())
		return fail(8, "Relocated mapping pointer");
	const auto& known = pbd::executables::retail;
	if (!pbd::example::correct_late_input(known.title, known.ppu_hash) ||
		pbd::example::correct_late_input(known.title, "unknown") || pbd::example::correct_late_input("unknown", known.ppu_hash))
		return fail(7, "Checkpoint correction or profile admission");
	for (const auto service : {pbd::platform::service::peer_transport, pbd::platform::service::key_delivery,
			 pbd::platform::service::controller_stream, pbd::platform::service::raw_keyboard, pbd::platform::service::game_host,
			 pbd::platform::service::clip_encoding, pbd::platform::service::audio_identity})
		if (pbd::platform::query(service) != pbd::platform::availability::not_available)
			return fail(6, "Platform isolation");
	if (pbd::peer_key_pipe::available())
		return fail(6, "Platform isolation");
	const auto before = pbd::steady_ns();
	unsigned char hash[32]{};
	const unsigned char message[]{'a', 'b', 'c'};
	if (mbedtls_sha256_ret(message, sizeof(message), hash, 0) ||
		pbd::json::lower_hex(std::span(hash)) != "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")
		return fail(1, "SHA-256");
	pbd::peer_auth::key key{};
	if (!pbd::peer_auth::hmac_sha256(key, message))
		return fail(2, "HMAC");
	pbd::replay_checkpoint::block block;
	const std::vector<std::uint8_t> original(4096, 42);
	block.bytes = original;
	block.compress();
	std::vector<std::uint8_t> restored;
	if (!block.packed || !block.expand(restored) || restored != original)
		return fail(3, "Compression round trip");
	pbd::observe_fight_tape(1, 0, 0, 0, 0);
	if (pbd::fight_tape_enabled() || pbd::fight_tape_at(0, 1))
		return fail(4, "Fight tape isolation");
	pbd::replay_pacing::channel pacing;
	pacing.grant_now();
	if (pacing.credits.load() != 1 || pbd::steady_ns() < before)
		return fail(5, "Pacing or monotonic time");
	std::cout << "Core host, SHA-256, compression and external contracts passed\n";
	return 0;
}
