#include "Emu/PBD/core/peer/pbd_peer_auth.h"
#include "Emu/PBD/core/peer/pbd_peer_key_pipe.h"
#include "Emu/PBD/core/replay/pbd_replay_checkpoint.h"
#include "Emu/PBD/core/replay/pbd_replay_pacing.h"
#include "Emu/PBD/core/rollback/pbd_owner_timeline.h"
#include "Emu/PBD/core/session/pbd_fight_tape.h"
#include "Emu/PBD/core/session/pbd_emulator_identity.h"
#include "Emu/PBD/core/util/pbd_platform.h"
#include <iostream>

int main()
{
	for (const auto service : {pbd::platform::service::peer_transport, pbd::platform::service::key_delivery,
			 pbd::platform::service::controller_stream, pbd::platform::service::raw_keyboard, pbd::platform::service::game_host,
			 pbd::platform::service::clip_encoding, pbd::platform::service::audio_identity})
		if (pbd::platform::query(service) != pbd::platform::availability::not_available)
			return 6;
	if (pbd::peer_key_pipe::available())
		return 6;
	const auto before = pbd::owner_timeline::now_ns();
	unsigned char hash[32]{};
	const unsigned char message[]{'a', 'b', 'c'};
	if (mbedtls_sha256_ret(message, sizeof(message), hash, 0) ||
		pbd::json::lower_hex(std::span(hash)) != "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")
		return 1;
	pbd::peer_auth::key key{};
	if (!pbd::peer_auth::authenticate_full(key, message))
		return 2;
	pbd::replay_checkpoint::block block;
	const std::vector<std::uint8_t> original(4096, 42);
	block.bytes = original;
	block.compress();
	std::vector<std::uint8_t> restored;
	if (!block.packed || !block.expand(restored) || restored != original)
		return 3;
	pbd::observe_fight_tape(1, 0, 0, 0, 0);
	if (pbd::fight_tape_enabled() || pbd::fight_tape_at(0, 1))
		return 4;
	(void)pbd::owner_timeline::thread_cycles();
	pbd::replay_pacing::channel pacing;
	pacing.grant_now();
	if (pacing.credits.load() != 1 || pbd::owner_timeline::now_ns() < before)
		return 5;
	std::cout << "Core host, SHA-256, compression and external contracts passed\n";
	return 0;
}
