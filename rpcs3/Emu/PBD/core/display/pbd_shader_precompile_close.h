#pragma once

#include <atomic>

namespace pbd::shader_precompile_close
{
	enum class phase
	{
		idle,
		compiling,
		closing,
		abandoned
	};

	// The renderer's shader preload begins and finishes; the window's close asks it to stop; pipeline compiler workers read it.
	struct precompile
	{
		std::atomic<phase> state{phase::idle};
	};
	namespace detail
	{
		inline precompile shaders;
	}

	inline void begin() noexcept
	{
		detail::shaders.state.store(phase::compiling);
	}

	inline bool request_close() noexcept
	{
		auto expected = phase::compiling;
		return detail::shaders.state.compare_exchange_strong(expected, phase::closing);
	}

	inline bool exit_requested() noexcept
	{
		return detail::shaders.state.load() >= phase::closing;
	}

	inline bool finish() noexcept
	{
		auto expected = phase::compiling;
		return !detail::shaders.state.compare_exchange_strong(expected, phase::idle) && expected == phase::closing;
	}

	inline void abandon() noexcept
	{
		detail::shaders.state.store(phase::abandoned);
	}

	inline bool abandoned() noexcept
	{
		return detail::shaders.state.load() == phase::abandoned;
	}
} // namespace pbd::shader_precompile_close
