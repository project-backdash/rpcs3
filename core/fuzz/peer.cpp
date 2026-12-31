// A packet of a match. Anybody can send bytes to its port. The opponent also has the key, so a right signature says nothing
// about the values inside.
#include "require.h"
#include "Emu/PBD/core/peer/pbd_peer_auth_state.h"
#include "Emu/PBD/core/peer/pbd_peer_message.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <vector>

using pbd::fuzz::require;
namespace message = pbd::peer_message;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
	pbd::peer_auth::state link;
	link.install(pbd::peer_auth::key{}, 0);
	(void)link.receive({data, size});
	// The opponent signs whatever it likes. Signed once, the bytes come out unchanged, and a repeat is refused.
	pbd::peer_auth::state opponent;
	opponent.install(pbd::peer_auth::key{}, 1);
	std::array<std::uint8_t, pbd::peer_auth::maximum_bytes> packet;
	if (const auto length = opponent.send({data, size}, packet))
	{
		const auto signed_bytes = std::span<const std::uint8_t>(packet).first(length);
		const auto opened = link.receive(signed_bytes);
		require(opened && std::equal(opened->payload.begin(), opened->payload.end(), data, data + size));
		require(!link.receive(signed_bytes));
	}

	std::uint32_t boundary = 0, segment = 0;
	if (size < sizeof(boundary) + sizeof(segment))
		return 0;
	std::memcpy(&boundary, data, sizeof(boundary));
	std::memcpy(&segment, data + sizeof(boundary), sizeof(segment));
	boundary &= 0x1ffff;
	// An exact copy, so that the address checker sees a read of even one byte past the message.
	const std::vector<std::uint8_t> bytes(data + sizeof(boundary) + sizeof(segment), data + size);
	constexpr std::uint32_t role = 0, session = 7;
	constexpr std::uint32_t kept = 65535, end = 200000, pending = 64;
	const std::uint32_t first = boundary > kept ? boundary - kept : 0;

	const auto form = message::check_message_form(bytes, role, session);
	(void)message::read_end(bytes, role, session);
	message::input_message read;
	if (message::read_session_input(bytes, role, session, {first, end, boundary, pending, segment}, read) != message::input_check::valid)
		return 0;
	require(form == pbd::peer_diagnostics::rejection::none);
	(void)message::input_echo_us(bytes);
	require(read.role == 1 - role && read.sync.session == session && read.count <= message::max_inputs);
	const auto confirmed = static_cast<std::uint32_t>(read.confirmed);
	require(read.confirmed == -1 || (confirmed >= first && confirmed < end));
	require(read.segment.look_slot <= message::max_look_slot && read.segment.prev_look_slot <= message::max_look_slot);

	std::array<std::uint8_t, message::max_input_bytes> written;
	const auto length = message::encode_input(read, written);
	message::input_message again;
	require(length && message::read_input(std::span(written).first(length), role, session, again) == message::input_check::valid);
	require(again == read);
	return 0;
}
