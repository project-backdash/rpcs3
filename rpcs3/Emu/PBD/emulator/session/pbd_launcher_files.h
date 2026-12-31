#pragma once

#include "Emu/PBD/core/util/pbd_numbered_files.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

// The files through which a game deals with the launcher. A held game reports that it is ready, looks for the file that
// names what it shall play, and says why it ended when none came.
namespace pbd::launcher_files
{
	// Writes the whole text beside `file` and moves it into place, so the launcher never reads half of it. An existing
	// file is never replaced.
	bool publish(const std::filesystem::path& file, std::string_view text);

	// A held game's overlay is still hidden. Mirror the assigned port's wait in this run's launcher records.
	void controller_wait(const std::filesystem::path& directory, std::uint64_t generation, std::uint32_t session,
		std::uint32_t role, bool wanted) noexcept;

	// Whether a held game looks again after a read that failed with `error`: while the file is absent or another program
	// holds it. The wait around it decides how long.
	bool look_again(std::string_view error) noexcept;

	// Only repeat the step that has not yet taken effect. The next poll also checks for STOP.
	bool continue_setup();

	template <typename Attempt, typename Retry, typename Wait, typename Now>
	auto setup_step(Attempt attempt, Retry retry, Wait wait, Now now)
	{
		pbd::numbered_files::denied_read grace;
		for (;;)
		{
			auto result = attempt();
			if (!retry(result) || grace.lasts(now()) || !wait())
				return result;
		}
	}

	template <typename Read, typename Wait = decltype(&continue_setup), typename Now = decltype(&std::chrono::steady_clock::now)>
	auto read_published(Read read, Wait wait = continue_setup, Now now = std::chrono::steady_clock::now)
	{
		return setup_step(read, [](const auto& result)
			{
				return !result.value && result.error == "read_failed";
			},
			wait, now);
	}

	// An absent directory is a setup error. A failed query leaves the directory unknown until cancellation or the grace expires.
	template <typename Probe, typename Wait = decltype(&continue_setup), typename Now = decltype(&std::chrono::steady_clock::now)>
	bool menu_directory(Probe probe, Wait wait = continue_setup, Now now = std::chrono::steady_clock::now)
	{
		std::error_code error;
		const bool directory = setup_step([&] { return probe(error); }, [&](bool) { return !!error; }, wait, now);
		return !error && directory;
	}

	// Start only the next worker while keeping the verified session and all earlier workers.
	// A half-constructed channel has joined its own workers and issued no serial.
	template <typename Start, typename Wait = decltype(&continue_setup), typename Now = decltype(&std::chrono::steady_clock::now)>
	auto start_workers(Start start, Wait wait = continue_setup, Now now = std::chrono::steady_clock::now)
	{
		pbd::numbered_files::denied_read grace;
		for (;;)
		{
			try
			{
				return start();
			}
			catch (const std::system_error& error)
			{
				if (error.code() != std::errc::resource_unavailable_try_again || grace.lasts(now()) || !wait())
					throw;
			}
		}
	}

	// A failed status query proves neither presence nor absence. Repeat the whole decision, including cancellation
	// and any competing file, under the same grace as a denied read. A lasting error keeps the caller's setup failure.
	template <typename Probe, typename Wait, typename Now = decltype(&std::chrono::steady_clock::now)>
	auto known_status(Probe probe, Wait wait, Now now = std::chrono::steady_clock::now)
	{
		pbd::numbered_files::denied_read grace;
		for (;;)
		{
			std::error_code error;
			const auto result = probe(error);
			if (!error)
				return result;
			if (grace.lasts(now()))
				throw std::system_error(error);
			wait();
		}
	}

	enum class held_choice
	{
		player,
		watch,
		conflict,
		cancelled
	};

	template <typename Cancel, typename Exists, typename Wait, typename Now = decltype(&std::chrono::steady_clock::now)>
	held_choice choose_bind(bool& watching, Cancel cancel, Exists exists, Wait wait, Now now = std::chrono::steady_clock::now)
	{
		const auto probe = [&](std::error_code& error)
		{
			if (cancel(error) || error)
				return held_choice::cancelled;
			if (!watching && !exists("spectator-session.json", error))
				return held_choice::player;
			// Once published, a missing or unreadable watch cannot silently turn into a player bind.
			watching = true;
			return exists("match-bind.json", error) ? held_choice::conflict : held_choice::watch;
		};
		return known_status(probe, wait, now);
	}

	// The report of a held game that ended before it was given a game.
	std::string ended_text(std::string_view schema, std::string_view reason, std::uint64_t waited_ms);

	// Its reason. A window that the player closed names no refusal.
	const char* end_reason(const char* reason, bool player_closed);
} // namespace pbd::launcher_files
