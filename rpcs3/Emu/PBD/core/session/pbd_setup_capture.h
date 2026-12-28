#pragma once

#include "Emu/PBD/core/game/pbd_supported_game.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"

#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>

// Hold setup captures at a frame boundary, with the requesting game still active.
// See docs/design/session-boundaries.md.
namespace pbd::setup_capture
{
	// Setup's first run names a verification file (PBD_FIRST_RUN_VERIFY_PATH).
	inline bool verification_requested() noexcept
	{
		const auto* path = pbd::configuration::current().find_native("PBD_FIRST_RUN_VERIFY_PATH");
		return path && *path;
	}

	// Where the save path writes a savestate. A player's game and Setup use the ordinary place. A diagnostic build on
	// Windows can be given a file of its own (PBD_NATIVE_CHECKPOINT_OUTPUT, an absolute path): the file must not exist yet,
	// is compressed only when its name ends in .zst, and saving it removes no other savestate.
	struct save_destination
	{
		std::string file; // UTF-8; empty for the ordinary place

		bool ordinary() const noexcept
		{
			return file.empty();
		}
		bool compressed() const noexcept
		{
			return ordinary() || file.ends_with(".zst");
		}
	};
	inline save_destination savestate_destination()
	{
#if defined(_WIN32) && defined(PBD_DIAGNOSTIC_BUILD)
		if (const auto named = pbd::configuration::current().path("PBD_NATIVE_CHECKPOINT_OUTPUT"); named.is_absolute())
			return {pbd::env::to_utf8(named)};
#endif
		return {};
	}

#if defined(_WIN32) && defined(PBD_DIAGNOSTIC_BUILD)
	// The inspection probe names its file just before it saves.
	inline bool set_checkpoint_output(const wchar_t* path) noexcept
	{
		return pbd::env::set_wide("PBD_NATIVE_CHECKPOINT_OUTPUT", path);
	}
	// The inspection probe's savestate and evidence files (PBD_NATIVE_PROBE_OUTPUT, PBD_NATIVE_PROBE_EVIDENCE).
	inline const wchar_t* probe_output() noexcept
	{
		return pbd::configuration::current().find_wide("PBD_NATIVE_PROBE_OUTPUT");
	}
	inline const wchar_t* probe_evidence() noexcept
	{
		return pbd::configuration::current().find_wide("PBD_NATIVE_PROBE_EVIDENCE");
	}
#endif
	// The save path answers explicitly whether the capture may go on. Only an open guarded HLE call is transient here.
	enum class save_answer
	{
		pending,
		accepted,
		guarded_hle,
		spu_busy,
		vdec,
		starting,
		close_pending,
		stopped,
		prepare_aborted
	};
	enum class save_action
	{
		hold,
		retry,
		fail
	};

	constexpr std::string_view reason(save_answer answer)
	{
		switch (answer)
		{
		case save_answer::pending: return "pending";
		case save_answer::accepted: return "accepted";
		case save_answer::guarded_hle: return "guarded_hle_call_active";
		case save_answer::spu_busy: return "spu_threads_not_savestate_compatible";
		case save_answer::vdec: return "hle_vdec_context_exists";
		case save_answer::starting: return "emulator_starting";
		case save_answer::close_pending: return "emulator_close_pending";
		case save_answer::stopped: return "emulator_stopped";
		case save_answer::prepare_aborted: return "savestate_prepare_aborted";
		}
		return "unknown";
	}

	struct retry_budget
	{
		static constexpr std::uint32_t max_boundaries = 60;
		static constexpr std::uint64_t max_ms = 10'000;
		std::uint32_t boundaries = 0, refusals = 0;
		std::uint64_t started = 0;
		save_answer last_refusal = save_answer::pending;
		bool exhausted = false;

		constexpr bool begin(std::uint64_t now)
		{
			if (boundaries && (boundaries >= max_boundaries || now - started >= max_ms))
			{
				exhausted = true;
				return false;
			}
			if (!boundaries)
				started = now;
			++boundaries;
			return true;
		}

		constexpr save_action answer(save_answer result, std::uint64_t now)
		{
			if (result == save_answer::accepted || result == save_answer::pending)
				return save_action::hold;
			++refusals;
			last_refusal = result;
			if (result != save_answer::guarded_hle)
				return save_action::fail;
			exhausted = boundaries >= max_boundaries || now - started >= max_ms;
			return exhausted ? save_action::fail : save_action::retry;
		}

		constexpr std::string_view failure() const
		{
			return exhausted ? "setup_checkpoint_retry_exhausted" : "setup_checkpoint_save_refused";
		}
	};

	// The requester's check of the state at the boundary: false means the state must not be saved.
	using boundary_check = bool (*)(std::uint32_t cia, std::uint32_t lr);

	// The pad poll that accepts a recipe's checkpoint command files the request; the main PPU takes it at its next frame
	// boundary and saves there.
	struct request_state
	{
		retry_budget budget;
		// Whether this game's compiled code probes its frame boundary, set when the code is prepared. Without it a request
		// would wait forever, so the command that would make one is refused.
		std::atomic<bool> served{false};
		// The generation of the game whose checkpoint is asked for, plus one; zero when none is.
		std::atomic<std::uint64_t> pending{0};
		std::atomic<boundary_check> at_boundary_check{nullptr};
	};
	namespace detail
	{
		inline request_state shared;
	}

	inline retry_budget& budget() noexcept
	{
		return detail::shared.budget;
	}
	inline std::atomic<bool>& served() noexcept
	{
		return detail::shared.served;
	}

	// The recipe's checkpoint command: this game's next frame boundary saves, if `at_boundary` (when given) agrees.
	inline void request(std::uint64_t generation, boundary_check at_boundary = nullptr) noexcept
	{
		detail::shared.budget = {};
		detail::shared.at_boundary_check.store(at_boundary, std::memory_order_release);
		detail::shared.pending.store(generation + 1, std::memory_order_release);
	}

	// True once per request, for a boundary of the game that made it. A request of another game is dropped.
	inline bool take(std::uint64_t generation) noexcept
	{
		return detail::shared.pending.exchange(0, std::memory_order_acq_rel) == generation + 1;
	}

	// Re-arm only after a transient refusal, without resetting the check or its total retry budget.
	inline void retry(std::uint64_t generation) noexcept
	{
		detail::shared.pending.store(generation + 1, std::memory_order_release);
	}

	// Whether the main thread, at `cia` with return address `lr`, stands at the per-frame boundary.
	inline bool held_at_boundary(std::uint32_t cia, std::uint32_t lr) noexcept
	{
		return cia == pbd::supported_game::boundary_pc && lr == pbd::supported_game::boundary_lr;
	}

	// After take(), on the held main thread: whether the state may be saved. It may when the thread stands at the
	// boundary and the requester's check agrees again for every attempted save.
	inline bool confirm(std::uint32_t cia, std::uint32_t lr) noexcept
	{
		const auto at_boundary = detail::shared.at_boundary_check.load(std::memory_order_acquire);
		return held_at_boundary(cia, lr) && (!at_boundary || at_boundary(cia, lr));
	}
} // namespace pbd::setup_capture
