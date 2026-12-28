#pragma once

#include "Emu/PBD/emulator/rollback/pbd_boundary.h"
#include "Emu/PBD/emulator/practice/pbd_practice_control_steps.h"

namespace pbd::session_runtime
{
	struct practice_control_steps::native_menu : practice_control_steps
	{
		bool decision, remembered_ready, situation_ready;
		u32 timer_frames;
		bool r3_remembers;
		pbd::game_overlay::snapshot panel;
		std::vector<pbd::game_overlay::row> rows;
		const std::string busy = dummy_busy;
		u32 page = practice.menu.page;
		// A Yes / No question stands over the list.
		bool asking = false;

		void row(std::string label, std::string value, bool enabled, std::string help, bool is_default = false);
		void choice_row(u32 at);
		void restore_row(bool enabled, std::string help);
		void begin();
		void decision_rows();
		void training_rows();
		void offense_rows();
		void offense_header();
		void action_slot_rows();
		void defense_rows();
		void defense_header();
		void restart_rows();
		void display_rows();
		void selection_rows();
		void confirm_dialog();
		void set_name_editor();
		void open_dropdown(const choice_list& list);
		void list_prompts();
		void visible_rows();
		void move_list();
		void build();
	};
} // namespace pbd::session_runtime
