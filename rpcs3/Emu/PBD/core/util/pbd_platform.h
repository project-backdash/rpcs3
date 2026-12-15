#pragma once
namespace pbd::platform
{
	enum class service
	{
		peer_transport,
		key_delivery,
		controller_stream,
		raw_keyboard,
		game_host,
		clip_encoding,
		audio_identity
	};
	enum class availability
	{
		available,
		not_available
	};
	// The host reports its linked implementations, independently of the compiler's target OS.
	availability query(service value) noexcept;
} // namespace pbd::platform
