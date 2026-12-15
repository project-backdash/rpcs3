std::optional<descriptor> inherited_descriptor()
{
	const auto path = configuration::current().find("PBD_PEER_AUTH_PIPE");
	const auto secret = configuration::current().find("PBD_PEER_AUTH_NONCE");
	const auto set_id = configuration::current().find("PBD_PEER_AUTH_SET_ID");
	if (!path || !secret || !set_id)
		return {};
	const std::string_view pipe(path), hex(secret), id(set_id);
	const auto name = pipe.substr(pipe.find_last_of('/') == pipe.npos ? 0 : pipe.find_last_of('/') + 1);
	constexpr std::string_view prefix = "pbd-peer-key-";
	if (!name.starts_with(prefix) || !name.ends_with(".sock") || name.size() != prefix.size() + 36 + 5 ||
		pipe.size() >= sizeof(sockaddr_un{}.sun_path) || hex.size() != 64 || id.empty() || id.size() > 64)
		return {};
	descriptor result{std::string(pipe), {}, {}};
	for (std::size_t i = 0; i < result.child_nonce.size(); ++i)
	{
		const auto digit = [](char c) -> int
		{
			return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 :
			                                                               -1;
		};
		const int high = digit(hex[2 * i]), low = digit(hex[2 * i + 1]);
		if (high < 0 || low < 0)
			return {};
		result.child_nonce[i] = static_cast<std::uint8_t>(high * 16 + low);
	}
	for (const char byte : id)
	{
		const auto c = static_cast<unsigned char>(byte);
		if (c < 0x21 || c > 0x7e)
			return {};
		result.initial_set_id += static_cast<char>(c);
	}
	return result;
}

bool install(peer_auth::state& state, const descriptor& pipe, std::uint32_t role,
	std::uint32_t transport_tag, std::string_view set_id)
{
	auto bytes = request(role, transport_tag, set_id, pipe.child_nonce);
	if (!bytes || pipe.path.empty() || pipe.path.size() >= sizeof(sockaddr_un{}.sun_path) ||
		pipe.path.find('\0') != std::string::npos)
		return false;
	const auto deadline = detail::clock::now() + std::chrono::seconds(2);
	detail::handle connection{::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0)};
	if (connection.value < 0)
		return false;
	sockaddr_un address{};
	address.sun_family = AF_UNIX;
	std::memcpy(address.sun_path, pipe.path.c_str(), pipe.path.size() + 1);
	if (::connect(connection.value, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) < 0)
	{
		if (errno != EINPROGRESS || !detail::ready(connection.value, POLLOUT, deadline))
			return false;
		int error = 0;
		socklen_t length = sizeof(error);
		if (::getsockopt(connection.value, SOL_SOCKET, SO_ERROR, &error, &length) < 0 || error)
			return false;
	}
	// The inherited endpoint already contains the launcher's runtime directory and UUID.
	return detail::exchange(state, connection.value, *bytes, role, deadline);
}
