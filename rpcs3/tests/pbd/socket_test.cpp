#include "Emu/PBD/platform/pbd_socket.h"
#include "pbd_test.h"

#include "Emu/PBD/platform/pbd_peer_local_route.h"
#include <type_traits>
#include <array>
#include <cerrno>
#include <chrono>
#include <string_view>
#include <utility>

static_assert(!std::is_copy_constructible_v<pbd::peer_local_route::socket>);
static_assert(!std::is_copy_assignable_v<pbd::peer_local_route::socket>);

#ifdef _WIN32
#pragma comment(lib, "ws2_32.lib")
#endif

using pbd::test::check;

PBD_TEST(PbdSocket, MapsReceiveErrorsWithoutChangingAdmission)
{
	using namespace pbd::socket;
#ifdef _WIN32
	check(receive_error(WSAEWOULDBLOCK) == receive_status::nothing);
	check(receive_error(WSAEMSGSIZE) == receive_status::too_large);
	check(receive_error(WSAECONNRESET) == receive_status::peer_unavailable);
	check(receive_error(WSAEINVAL) == receive_status::failed);
#else
	check(receive_error(EAGAIN) == receive_status::nothing);
	check(receive_error(EWOULDBLOCK) == receive_status::nothing);
	check(receive_error(EINTR) == receive_status::nothing);
	check(receive_error(EMSGSIZE) == receive_status::too_large);
	check(receive_error(ECONNREFUSED) == receive_status::peer_unavailable);
	check(receive_error(ECONNRESET) == receive_status::peer_unavailable);
	check(receive_error(EINVAL) == receive_status::failed);
#endif
}

namespace
{
	struct udp_pair
	{
		bool started = pbd::socket::startup();
		pbd::socket::handle receiver = pbd::socket::invalid, sender = pbd::socket::invalid;
		sockaddr_in target{};
		~udp_pair()
		{
			if (receiver != pbd::socket::invalid)
				pbd::socket::close(receiver);
			if (sender != pbd::socket::invalid)
				pbd::socket::close(sender);
			if (started)
				pbd::socket::cleanup();
		}
		bool open()
		{
			if (!started)
				return false;
			receiver = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
			sender = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
			if (receiver == pbd::socket::invalid || sender == pbd::socket::invalid)
				return false;
			target.sin_family = AF_INET;
			target.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
			pbd::socket::address_length length = sizeof(target);
			return ::bind(receiver, reinterpret_cast<const sockaddr*>(&target), sizeof(target)) == 0 &&
			       ::getsockname(receiver, reinterpret_cast<sockaddr*>(&target), &length) == 0 && pbd::socket::nonblocking(receiver);
		}
		void send(std::string_view bytes)
		{
			check(::sendto(sender, bytes.data(), static_cast<int>(bytes.size()), 0, reinterpret_cast<const sockaddr*>(&target), sizeof(target)) ==
				  static_cast<int>(bytes.size()));
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
			while (!pbd::socket::readable(receiver, pbd::socket::invalid).direct)
				check(std::chrono::steady_clock::now() < deadline);
		}
	};
} // namespace

PBD_TEST(PbdSocket, EmptyQueueAndDatagramBoundariesRemainDistinct)
{
	using namespace pbd::socket;
	udp_pair pair;
	check(pair.open());
	sockaddr_storage source{};
	address_length length = sizeof(source);
	std::array<char, 8> bytes{};
	const auto empty = receive(pair.receiver, bytes.data(), bytes.size(), source, length, []
		{
#ifdef _WIN32
			WSASetLastError(WSAEINVAL);
#else
			errno = EINVAL;
#endif
		});
	check(empty.status == receive_status::nothing && empty.size < 0);
	pair.send("12345678");
	const auto exact = receive(pair.receiver, bytes.data(), bytes.size(), source, length);
	check(exact.status == receive_status::bytes && exact.size == 8 && std::string_view(bytes.data(), 8) == "12345678");
	pair.send("");
	const auto zero = receive(pair.receiver, bytes.data(), bytes.size(), source, length);
	check(zero.status == receive_status::bytes && zero.size == 0);
}

PBD_TEST(PbdSocket, OversizedDatagramIsRejectedAndConsumed)
{
	using namespace pbd::socket;
	udp_pair pair;
	check(pair.open());
	sockaddr_storage source{};
	address_length length = sizeof(source);
	std::array<char, 8> bytes{};
	pair.send("123456789");
	const auto large = receive(pair.receiver, bytes.data(), bytes.size(), source, length);
	check(large.status == receive_status::too_large && large.size < 0);
	check(source.ss_family == AF_INET);
	const auto next = receive(pair.receiver, bytes.data(), bytes.size(), source, length);
	check(next.status == receive_status::nothing);
}

PBD_TEST(PbdSocket, AWaitThatFailsNamesItsErrorAndTakesItsTime)
{
	using namespace pbd::socket;
	udp_pair pair;
	check(pair.open());
	const auto quiet = readable(pair.receiver, invalid);
	check(!quiet.error && !quiet.direct && !quiet.local);
	const auto closed = std::exchange(pair.receiver, invalid);
	pbd::socket::close(closed);
	const auto began = std::chrono::steady_clock::now();
	const auto broken = readable(closed, invalid);
	check(broken.error && !broken.direct && !broken.local, "a closed socket looked like a quiet one");
	check(std::chrono::steady_clock::now() - began >= std::chrono::milliseconds(wait_ms / 2), "a failed wait returned at once");
}

PBD_TEST(PbdSocket, SendErrorsUseTheNativeSocketResult)
{
#ifdef _WIN32
	WSASetLastError(WSAECONNRESET);
	pbd::test::check(pbd::socket::send_error(SOCKET_ERROR) == WSAECONNRESET);
#else
	errno = ECONNREFUSED;
	pbd::test::check(pbd::socket::send_error(-1) == ECONNREFUSED);
#endif
	pbd::test::check(pbd::socket::send_error(0) == 0);
	pbd::test::check(pbd::socket::send_error(120) == 0);
}
