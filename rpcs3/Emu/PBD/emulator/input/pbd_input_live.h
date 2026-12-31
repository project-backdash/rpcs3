#pragma once

// Commands drive first-run checkpoint input one pad poll at a time and publish observations atomically.
// A checkpoint request is judged twice: in the pad poll that receives it, and again by the game's main thread at the
// frame boundary where the state is saved (pbd_setup_capture.h), which writes the verification record.

#include "Emu/PBD/core/input/pbd_input_command_model.h"
#include "Emu/PBD/core/session/pbd_setup_capture.h"

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace pbd
{
	namespace test
	{
		struct input_live_fixture;
	}

	class input_live : public input_command_model
	{
	public:
		static input_live& get();
		bool enabled() const
		{
			return m_enabled;
		}
		const std::string& refusal() const
		{
			return m_refusal;
		}

		// Called for port 0 on every non-intercepted pad poll. Returns the digital words to apply (sticks stay centred).
		std::pair<u16, u16> next(const pad_facts& pads);

		// Called when system input interception suppresses the poll: a press in progress is aborted.
		void note_intercepted();

	private:
		friend struct test::input_live_fixture;
		enum class phase
		{
			idle,
			pre,
			press,
			release,
			ack
		};
		bool m_enabled = false, m_started = false, m_active = false, m_finished = false;
		std::string m_refusal;
		std::filesystem::path m_dir, m_verify_path;
		std::string m_run_id, m_exe_sha, m_checkpoint_kind = "vs";
		u64 m_poll = 0, m_phase_poll = 0, m_cmd_poll = 0, m_last_command_poll = 0, m_deadman_polls = 3600;
		u32 m_seq = 1, m_stable = 0, m_intercepted = 0;
		u32 m_press_poll = 0, m_release_poll = 0;
		u32 m_pressed_polls = 0, m_released_polls = 0; // guest pad reads that returned the pressed / released sample (consumption)
		phase m_phase = phase::idle;
		command m_cmd;
		std::vector<std::pair<std::string, u64>> m_pre; // field values when the command started (for `changed`)
		std::vector<std::string> m_history;             // one compact JSON row per completed command (checkpoint record)
		bool m_history_ok = true;
		u64 m_scene_value = ~u64{0}, m_scene_since = 0; // guest scene and the poll it last changed
		// What the pad poll that accepted the checkpoint command saw, for the boundary that saves. Written before the
		// request is filed and not changed after it, so the main thread reads them without a lock.
		pad_facts m_capture_pads;
		u64 m_capture_scene = ~u64{0}, m_capture_stable = 0, m_capture_poll = 0;

		input_live();
		static std::optional<u64> read_field(const field_ref& f);
		std::vector<std::pair<std::string, std::optional<u64>>> read_all() const;
		static std::string to_json(const std::vector<std::pair<std::string, std::optional<u64>>>& values);
		void try_load_command();
		bool evaluate() const;
		std::pair<u16, u16> step(const pad_facts& pads);
		void complete(const std::string& status);
		void end_command();
		void write_observation(const command& cmd, const std::string& status, const std::vector<std::pair<std::string, std::optional<u64>>>& values,
			const std::vector<std::string>& dumps) const;

		struct checkpoint_reading
		{
			bool practice = false, prefs_read = false, keys_read = false, prefs_ok = false, keys_ok = false, fields_read = false;
			std::array<u8, 11> prefs{};
			std::array<u8, 16> keys{};
			std::optional<u64> scene, subscene, mode, source, mode_req, cursor1, cursor2;
			std::optional<u64> hand1, hand2, hand3, hand4, human, pad1, pad2, found1, found2, last1, last2;
			u64 stable_polls = 0;
		};
		struct check
		{
			const char* name;
			bool ok;
		};

		// `at_boundary`: the main thread is held at the frame boundary and this is the state that will be saved. Only
		// then are the saved characters set to the agreed pair; a pad poll runs beside the game and writes nothing.
		checkpoint_reading read_checkpoint(bool at_boundary);
		std::vector<check> checkpoint_checks(const checkpoint_reading& capture, const pad_facts& pads, bool at_boundary) const;

		// Builds the verification record and returns whether every check passed. `cia` and `lr` are where the saved
		// state holds the main thread; both zero in the record of a command refused before any boundary.
		setup_capture::boundary_result make_verification(const checkpoint_reading& capture, const std::vector<check>& checks,
			const pad_facts& pads, u64 poll, u32 cia, u32 lr) const;

		// The checkpoint command, in a pad poll. A state that already fails, or a game whose boundary cannot serve the
		// request, is refused here with its record. Otherwise the request is filed and the boundary decides.
		void checkpoint(const pad_facts& pads);

		// The game's main thread, held at the frame boundary before the state is saved: the same checks on the state
		// as it now stands, and the record, which names the held position. False keeps the state from being saved.
		setup_capture::boundary_result capture_at_boundary(u32 cia, u32 lr);
		void finish(bool save);
	};
} // namespace pbd
