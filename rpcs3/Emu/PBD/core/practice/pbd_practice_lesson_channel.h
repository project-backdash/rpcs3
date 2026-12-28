#pragma once

#include "Emu/PBD/core/practice/pbd_movement_sequence.h"
#include "Emu/PBD/core/practice/pbd_practice_lesson.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pbd::practice::lesson
{
	struct command
	{
		std::string id, generation, kind;
		lesson_setup setup;
		std::uint32_t port = 0;
		std::vector<std::uint16_t> words;
	};
	json::result<command> parse(std::string_view text);

	struct playback
	{
		std::vector<std::uint16_t> words;
		std::uint32_t port = 0, position = 0;
		bool pending = false;
		bool demonstration = true;
		bool active() const
		{
			return position < words.size();
		}
		void stop();
		void observe(bool advanced);
		// Both ports' input reads share one prepared frame. A paused or withheld frame consumes no recording word.
		std::uint16_t input(std::uint32_t target, bool allowed);
		std::optional<std::uint16_t> override_for(std::uint32_t target, bool allowed);
	};
	struct channel
	{
		std::filesystem::path root;
		std::string generation, seen, ack, outcome, published, rejected, rejection;
		std::optional<command> preparing;
		playback play;
		struct input_capture
		{
			std::vector<std::uint16_t> words;
			lesson_setup setup;
			std::uint32_t port = 0;
			bool active = false, started = false, limit_reached = false, valid = true;
			void begin(const lesson_setup& requested);
			void check_setup(lesson_game observed);
			void observe(bool advanced, std::uint16_t word, std::optional<pbd::practice::movement::screen_side> side);
		} capture;
		std::uint32_t reset = 0;
		std::chrono::steady_clock::time_point deadline{}, next_poll{}, next_publish{};
		bool permitted = false;
		// A lesson step is being set up, played or reset, and is answered when it ends or its time runs out.
		bool running() const
		{
			return preparing || play.active() || reset;
		}
		// Looks for a new command twenty times a second.
		template <typename Apply>
		void poll(std::chrono::steady_clock::time_point now, Apply&& apply)
		{
			if (now < next_poll)
				return;
			next_poll = now + std::chrono::milliseconds(50);
			if (auto next = read_command())
				apply(std::move(*next));
		}
		// The command in the file, unless it was carried out before.
		std::optional<command> read_command() const;
		void publish(std::chrono::steady_clock::time_point now, const std::string& status);
		void end_capture(const std::string& id);
		bool controls_dummy() const
		{
			return play.active();
		}
		std::optional<std::uint16_t> input(std::uint32_t port, bool allowed, bool on_right);
		void invalidate_capture();
		void refuse(std::string id, std::string reason);
		void finish(std::string result);
	};
	std::string capture_document(const channel::input_capture& capture, const std::string& id, const std::string& generation);
	const char* refusal(lesson_check result);
} // namespace pbd::practice::lesson
