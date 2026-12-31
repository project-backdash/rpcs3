#include "stdafx.h"
#include "pbd_function_hook_event.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/session/pbd_setup_capture.h"
#include "Emu/PBD/core/session/pbd_setup_capture_record.h"
#include "Emu/PBD/core/util/pbd_steady_clock.h"
#include "Emu/PBD/emulator/session/pbd_memory_wait.h"
#include "Emu/System.h"
#include "Utilities/File.h"
#include "Emu/PBD/emulator/practice/pbd_practice_native.h"

#include <chrono>
#include <filesystem>
#include <thread>

namespace pbd::fn_hook::detail
{
	namespace
	{
		using namespace pbd::setup_capture;

		struct save_reply
		{
			boundary_result check;
			std::atomic<save_answer> answer{save_answer::pending};
			std::string open_hle;
		};

		// Writes the save's record beside the verification file, for scripted captures too, on the main window's thread so that
		// the held game waits for no disk. "admitted" says only that the boundary passed its checks; the setup still has to
		// see that the savestate was written.
		void capture_record(retry_budget snapshot, std::string open_hle, std::string status,
			std::optional<std::string> checked = {})
		{
			Emu.CallFromMainThread([snapshot, open_hle = std::move(open_hle), status = std::move(status),
				checked = std::move(checked)]()
				{
					const auto verification = pbd::configuration::current().path("PBD_FIRST_RUN_VERIFY_PATH");
					if (verification.empty())
						return;
					auto path = verification;
					path += ".setup-capture.json";
					const auto utf8 = pbd::env::to_utf8(path);
					const auto record = save_record(snapshot, open_hle, status);
					const auto text = pbd::json::serialize(record) + '\n';
					if (fs::file out(utf8, fs::rewrite); !out || out.write_checked(text.data(), text.size()) != text.size())
						pbd_fn_log.error("Setup checkpoint: could not write the save record.");
					if (status == "retry")
						return;
					// Only scripted captures use the verification previously written by the pad poll.
					const auto original = checked ? pbd::json::result<std::string>{} : pbd::json::read_text(verification);
					const auto& source = checked ? checked : original.value;
					if (!source || source->empty())
					{
						pbd_fn_log.error("Setup checkpoint: no verification for this boundary.");
						return;
					}
					const auto updated = verification_with_save_record(*source, record);
					if (!updated.value)
					{
						pbd_fn_log.error("Setup checkpoint: invalid verification record.");
						return;
					}
					fs::file out(pbd::env::to_utf8(verification), fs::rewrite);
					if (!out || out.write_checked(updated.value->data(), updated.value->size()) != updated.value->size())
						pbd_fn_log.error("Setup checkpoint: could not update the verification record.");
				});
		}
	} // namespace

	// Holds the main thread at the per-frame boundary for a setup checkpoint, so a fatal answer returns without running it
	// and a restored game meets the boundary first.
	std::optional<hook_action> hook_event::setup_save()
	{
		if (ppu.id != pbd::supported_game::main_ppu_id || ppu.cia != pbd::supported_game::boundary_pc ||
			ppu.lr != pbd::supported_game::boundary_lr || ppu.gpr[2] != pbd::supported_game::toc || pbd::practice::native::in_native_call() ||
			!pbd::setup_capture::take(static_cast<u64>(Emu.GetEmulationIdentifier())))
			return {};
		auto& budget = pbd::setup_capture::budget();
		const auto generation = static_cast<u64>(Emu.GetEmulationIdentifier());
		static std::string last_open_hle;
		auto reply = std::make_shared<save_reply>();
		reply->check.verification.emplace();
		const auto end_capture = [&](std::string_view failure)
		{
			capture_record(budget, last_open_hle, std::string(failure), std::move(reply->check.verification));
			pbd_fn_log.error("Setup checkpoint: %s; refusal %s; open HLE %s; boundaries %u; refusals %u.",
				failure, reason(budget.last_refusal), last_open_hle, budget.boundaries, budget.refusals);
			Emu.CallFromMainThread([]()
				{
					Emu.Kill(true, false);
				});
			return refuse();
		};
		if (!budget.begin(pbd::steady_ms()))
			return end_capture(budget.failure());
		if (budget.boundaries == 1)
			last_open_hle.clear();
		// Recheck every candidate boundary: the scene and options may have changed while the guest was released.
		reply->check = pbd::setup_capture::confirm(ppu.cia, static_cast<u32>(ppu.lr));
		if (!reply->check.valid)
			return end_capture("setup_checkpoint_boundary_check_failed");
		Emu.CallFromMainThread([reply, snapshot = budget, previous_hle = last_open_hle]()
			{
				// Setup stops after saving. Let no-GUI shutdown clear the reset object map before Qt exits.
				Emu.Kill(true, true, nullptr, [reply, snapshot, previous_hle](save_answer answer, std::string open_hle)
					{
						// The accepted record is queued before Kill schedules the actual stop and serialization.
						if (answer == save_answer::accepted)
							capture_record(snapshot, previous_hle, "admitted", std::move(reply->check.verification));
						reply->open_hle = std::move(open_hle);
						reply->answer.store(answer, std::memory_order_release);
					});
			});
		bool retrying = false;
		{
			const memory_wait away{ppu};
			while (!(ppu.state & (cpu_flag::exit + cpu_flag::again)) && !Emu.IsStopped())
			{
				const auto answer = reply->answer.load(std::memory_order_acquire);
				if (answer != save_answer::pending && answer != save_answer::accepted)
				{
					last_open_hle = reply->open_hle;
					const auto action = budget.answer(answer, pbd::steady_ms());
					if (action == save_action::fail)
						return end_capture(budget.failure());
					pbd_fn_log.warning("Setup checkpoint: released boundary %u after %s; open HLE %s; retry at a later boundary.",
						budget.boundaries, reason(answer), last_open_hle);
					capture_record(budget, last_open_hle, "retry");
					pbd::setup_capture::retry(generation);
					retrying = true;
					break;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			}
		}
		if (!retrying)
			return refuse(); // The save was accepted, and the thread stops here.
		// The guest runs on from here, so a suspension that arrived meanwhile comes first.
		if (ppu.test_stopped())
			return hook_action::fatal;
		return {};
	}
} // namespace pbd::fn_hook::detail
