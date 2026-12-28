#include "Emu/PBD/core/practice/pbd_practice_lesson_channel.h"

#include "Emu/PBD/core/practice/pbd_practice_store.h"
#include "Emu/PBD/core/input/pbd_pad_bits.h"

#include <algorithm>
#include <array>
#include <fstream>

namespace pbd::practice::lesson
{
	void playback::stop()
	{
		words.clear();
		position = 0;
		pending = false;
	}

	void playback::observe(bool advanced)
	{
		if (pending && advanced && active())
			++position;
		pending = false;
	}

	std::uint16_t playback::input(std::uint32_t target, bool allowed)
	{
		if (!active() || !allowed || target != port)
			return 0;
		pending = true;
		return words[position];
	}

	std::optional<std::uint16_t> playback::override_for(std::uint32_t target, bool allowed)
	{
		if (!active() || (!demonstration && target != port))
			return {};
		return input(target, allowed);
	}

	void channel::input_capture::begin(const lesson_setup& requested)
	{
		*this = {};
		setup = requested;
		port = lesson_play_port(setup.side, true);
		active = started = true;
	}

	void channel::input_capture::check_setup(lesson_game observed)
	{
		// Pausing adds no inputs; changing the situation invalidates the whole take, including a full one.
		observed.paused = false;
		if (started && check_lesson(setup, observed) != lesson_check::ready)
			valid = active = false;
	}

	void channel::input_capture::observe(bool advanced, std::uint16_t word, std::optional<pbd::practice::movement::screen_side> side)
	{
		if (!active || !advanced)
			return;
		if (!side)
		{
			valid = active = false;
			return;
		}
		words.push_back(pbd::practice::movement::record_word(static_cast<std::uint16_t>(word & ~unsigned{pad_bits::select | pad_bits::start}), *side));
		if (words.size() == max_take_words)
		{
			active = false;
			limit_reached = true;
		}
	}

	std::optional<std::uint16_t> channel::input(std::uint32_t port, bool allowed, bool on_right)
	{
		if (!play.active())
			return {};
		const auto word = play.override_for(port, allowed && permitted);
		if (!word)
			return {};
		return on_right ? pbd::practice::movement::oriented(*word, pbd::practice::movement::screen_side::right) : *word;
	}

	void channel::invalidate_capture()
	{
		if (capture.started)
			capture.valid = capture.active = false;
	}

	void channel::refuse(std::string id, std::string reason)
	{
		rejected = std::move(id);
		rejection = std::move(reason);
	}

	void channel::finish(std::string result)
	{
		outcome = std::move(result);
		preparing.reset();
		reset = 0;
		play.stop();
	}

	namespace
	{
		// One of a setting's two words. False when the file has neither.
		template <class Setting>
		bool read_choice(const json::json_value* value, Setting first, Setting second, Setting& out)
		{
			if (!json::is(value, lesson_text(first)) && !json::is(value, lesson_text(second)))
				return false;
			out = json::is(value, lesson_text(second)) ? second : first;
			return true;
		}
		bool parse_setup(const json::json_value* value, lesson_setup& out)
		{
			using json::number32;
			const auto* characters = value ? value->find("characters") : nullptr;
			return characters && characters->kind == json::json_kind::array && characters->items.size() == 2 &&
			       number32(&characters->items[0], 0, supported_game::character_count - 1, out.characters[0]) &&
			       number32(&characters->items[1], 0, supported_game::character_count - 1, out.characters[1]) &&
			       number32(value->find("stage"), 0, 255, out.stage) &&
			       read_choice(value->find("side"), lesson_side::left, lesson_side::right, out.side) &&
			       read_choice(value->find("stance"), lesson_stance::standing, lesson_stance::crouching, out.stance) &&
			       read_choice(value->find("hitCondition"), lesson_hit_condition::normal, lesson_hit_condition::counter, out.hit_condition);
		}
		// A take to play: buttons only, and at least one of them.
		const char* parse_recording(const json::json_value& value, command& out)
		{
			if (!json::number32(value.find("port"), 0, 1, out.port) || !json::plain_text(value.find("words"), 1, max_take_words * 16 / 6))
				return "invalid_recording";
			auto words = practice_store::decode_words(value.find("words")->text);
			const auto presses_menu = [](auto word)
			{
				return (word & (pad_bits::select | pad_bits::start)) != 0;
			};
			if (!words || words->empty() || words->size() > max_take_words || std::any_of(words->begin(), words->end(), presses_menu))
				return "invalid_recording";
			if (std::count(words->begin(), words->end(), 0) == std::ssize(*words))
				return "empty_recording";
			out.words = std::move(*words);
			return nullptr;
		}
	} // namespace

	json::result<command> parse(std::string_view text)
	{
		auto document = json::json_parser(text, 4096, 16384, 8192).parse();
		if (!document.value)
			return {{}, document.error};
		const auto& value = *document.value;
		using json::identifier, json::is, json::plain_text;
		command out;
		if (!is(value.find("schema"), "pbd-practice-lesson-command-1") || !identifier(value.find("id")) ||
			!identifier(value.find("generation")) || !plain_text(value.find("kind"), 1, 16))
			return {{}, "invalid_command"};
		out.id = value.find("id")->text;
		out.generation = value.find("generation")->text;
		out.kind = value.find("kind")->text;
		if (out.kind == "cancel" || out.kind == "record_end")
			return {std::move(out), {}};
		if (out.kind != "prepare" && out.kind != "play" && out.kind != "reset" && out.kind != "record_start")
			return {{}, "invalid_command"};
		if (!parse_setup(value.find("setup"), out.setup))
			return {{}, "invalid_setup"};
		if (!stage_rule::loadable(out.setup.stage))
			return {{}, "unsupported_stage"};
		if (out.kind == "play")
			if (const char* error = parse_recording(value, out))
				return {{}, error};
		return {std::move(out), {}};
	}

	std::optional<command> channel::read_command() const
	{
		const auto text = json::read_text(root / "command.json", 16384).value;
		if (!text)
			return {};
		auto parsed = parse(*text);
		if (!parsed.value || parsed.value->id == seen)
			return {};
		return std::move(parsed.value);
	}

	void channel::publish(std::chrono::steady_clock::time_point now, const std::string& status)
	{
		if (status == published && now < next_publish)
			return;
		std::ofstream output(root / "status.json", std::ios::binary | std::ios::trunc);
		if (output.write(status.data(), static_cast<std::streamsize>(status.size())))
		{
			published = status;
			next_publish = now + std::chrono::seconds(1);
		}
	}

	std::string capture_document(const channel::input_capture& capture, const std::string& id, const std::string& generation)
	{
		using json::json_value;
		const auto& setup = capture.setup;
		return json::serialize(json_value::object({{"schema", json_value::string("pbd-practice-lesson-capture-1")}, {"requestId", json_value::string(id)},
				   {"generation", json_value::string(generation)}, {"character", json_value::number(setup.characters[0])},
				   {"frames", json_value::number(capture.words.size())}, {"limitReached", json_value::boolean(capture.limit_reached)},
				   {"words", json_value::string(practice_store::encode_words(capture.words))},
				   {"setup", json_value::object(
								 {{"characters", json_value::array({json_value::number(setup.characters[0]), json_value::number(setup.characters[1])})},
									 {"stage", json_value::number(setup.stage)}, {"side", json_value::string(lesson_text(setup.side))},
									 {"stance", json_value::string(lesson_text(setup.stance))},
									 {"hitCondition", json_value::string(lesson_text(setup.hit_condition))}})}})) +
		       '\n';
	}

	void channel::end_capture(const std::string& id)
	{
		ack = id;
		capture.active = false;
		if (!capture.started || !capture.valid)
		{
			capture.started = false;
			outcome = "capture_unavailable";
			return;
		}
		const bool written = practice_store::commit_text(root / "capture.json", capture_document(capture, id, generation));
		if (written)
			capture.started = false;
		finish(written ? "complete" : "capture_unavailable");
	}

	const char* refusal(lesson_check result)
	{
		constexpr std::array names{"ready", "invalid_setup", "unsupported_stage", "not_practice", "not_ready",
			"wrong_fighters", "wrong_stage", "wrong_side", "wrong_stance", "wrong_hit_condition"};
		return names[static_cast<std::size_t>(result)];
	}
} // namespace pbd::practice::lesson
