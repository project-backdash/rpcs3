#include "Emu/PBD/emulator/replay/pbd_replay_standby.h"

#include "Emu/PBD/core/match/pbd_spectator_presentation.h"
#include "Emu/PBD/core/session/pbd_environment_snapshot.h"
#include "Emu/PBD/core/util/pbd_env.h"
#include "Emu/PBD/core/util/pbd_json.h"
#include "Emu/PBD/core/util/pbd_json_reader.h"
#include "Emu/PBD/core/util/pbd_small_file.h"
#include "Emu/PBD/emulator/session/pbd_launcher_files.h"
#include "Emu/PBD/emulator/session/pbd_optional_worker.h"

#include <charconv>
#include <chrono>

namespace pbd::replay_standby
{
	namespace
	{
		constexpr std::string_view schema = "pbd-replay-standby-bind-1";
		constexpr std::string_view presentation_file = "replay-standby-presentation.json";
		constexpr std::string_view picture_file = "replay-standby-picture.json";
		// A report the launcher's folder refuses for a moment is written later.
		constexpr std::chrono::seconds report_patience{60};

		// The fields every record about a bound recording starts with.
		pbd::json::object_writer binding_record(const bind_record& value, std::string_view record_schema, std::string_view type)
		{
			pbd::json::object_writer out;
			out.string("schema", record_schema)
				.string("type", type)
				.string("nativeGeneration", std::to_string(value.generation))
				.integer("seed", value.seed)
				.string("checkpointSha256", value.checkpoint)
				.string("emulatorSha256", value.emulator)
				.string("recipeSha256", value.recipe)
				.string("replaySha256", value.replay);
			return out;
		}
	} // namespace

	bool requested() noexcept
	{
		const char* value = pbd::configuration::current().find("PBD_REPLAY_STANDBY");
		return value && std::string_view(value) == "1";
	}

	bool shared() noexcept
	{
		const char* value = pbd::configuration::current().find("PBD_REPLAY_STANDBY_SHARED");
		return requested() && value && std::string_view(value) == "1";
	}

	std::string bound_text(const bind_record& value)
	{
		return binding_record(value, schema, "bound").line();
	}

	std::string picture_text(const bind_record& value, const pbd::held_presentation::lifecycle& presentation)
	{
		if (!presentation.can_show() || !presentation.picture_us())
			return {};
		return binding_record(value, picture_schema, "picture-ready")
		    .integer("startBoundary", presentation.boundary())
		    .integer("pictureElapsedUs", presentation.picture_us())
		    .line();
	}

	std::string presentation_text(const bind_record& value, const pbd::held_presentation::lifecycle& presentation)
	{
		if (!presentation.ready())
			return {};
		return binding_record(value, presentation_schema, "presentation-ready")
		    .integer("startBoundary", presentation.boundary())
		    .integer("pictureElapsedUs", presentation.picture_us())
		    .integer("audioElapsedUs", presentation.audio_us())
		    .fixed("outputGain", presentation.gain(), 6)
		    .line();
	}

	presentation_report& current_report()
	{
		static presentation_report value;
		return value;
	}

	std::shared_ptr<report_writer> start_reports()
	{
		return std::make_shared<report_writer>([](std::uint64_t, const std::pair<std::filesystem::path, std::string>& report)
			{
				return pbd::numbered_files::publication_result{pbd::launcher_files::publish(report.first, report.second)};
			},
			report_patience);
	}

	bool bind_presentation(const std::filesystem::path& root, const bind_record& binding,
		pbd::held_presentation::lifecycle& presentation, std::shared_ptr<report_writer> (*launch)())
	{
		if (!presentation.bound())
			return false;
		auto& report = current_report();
		report = {};
		report.lost = !pbd::start_optional_worker([&]
			{
				report.root = root;
				report.binding = binding;
				report.delivery = launch();
			});
		pbd::spectator::presentation live;
		live.active = false;
		pbd::spectator::publish_presentation(binding.generation, live);
		return true;
	}

	bool playback_publish_presentation(pbd::held_presentation::lifecycle& presentation)
	{
		auto& report = current_report();
		if (!report.binding)
			return !std::exchange(report.lost, false);
		if (!report.delivery || report.delivery->error())
			return std::exchange(report.failure_told, true);
		if (report.published)
			return true;
		if (!pbd::try_optional([&]
				{
					// The picture can become ready between the two reads. Queue it before reporting audio.
					if (!report.picture_published)
					{
						auto picture = picture_text(*report.binding, presentation);
						if (picture.empty())
							return;
						report.picture_published = report.delivery->submit(1, {report.root / picture_file, std::move(picture)});
						if (!report.picture_published)
							return;
					}
					auto text = presentation_text(*report.binding, presentation);
					if (!text.empty())
						report.published = report.delivery->submit(2, {report.root / presentation_file, std::move(text)});
				}))
			return std::exchange(report.failure_told, true);
		return true;
	}

	read_result parse(std::string_view text)
	{
		using namespace pbd::json;
		if (text.empty() || text.size() > 8192)
			return {};
		auto parsed = pbd::json::json_parser(text, 64).parse();
		if (!parsed.value || parsed.value->kind != json_kind::object || parsed.value->fields.size() != 8)
			return {};
		const auto& root = *parsed.value;
		if (!pbd::json::is(root.find("schema"), schema))
			return {};
		bind_record result;
		std::uint64_t seed = 0;
		const auto* generation = root.find("nativeGeneration");
		const auto* file = root.find("replayFile");
		if (!generation || generation->kind != json_kind::string || !file || file->kind != json_kind::string ||
			file->text.empty() || file->text.size() > 4096 || !pbd::json::valid_utf8(file->text) ||
			file->text.find('\0') != std::string::npos || !pbd::json::number(root.find("seed"), 1, 0xffffffffu, seed))
			return {};
		result.seed = static_cast<std::uint32_t>(seed);
		const auto token = std::from_chars(generation->text.data(), generation->text.data() + generation->text.size(), result.generation);
		if (token.ec != std::errc{} || token.ptr != generation->text.data() + generation->text.size() || !result.generation)
			return {};
		const auto digest = [&](const char* name, std::string& out)
		{
			const auto* value = root.find(name);
			if (!value || value->kind != json_kind::string || !pbd::json::is_sha256(value->text))
				return false;
			out = value->text;
			return true;
		};
		if (!digest("checkpointSha256", result.checkpoint) || !digest("emulatorSha256", result.emulator) ||
			!digest("recipeSha256", result.recipe) || !digest("replaySha256", result.replay))
			return {};
		result.file = pbd::env::from_utf8(file->text);
		if (!result.file.is_absolute() || result.file.extension() != ".pbdreplay")
			return {};
		return {std::move(result), ""};
	}

	read_result read(const std::filesystem::path& root)
	{
		const auto text = pbd::small_file::read(root / bind_file, pbd::json::max_file_bytes);
		return text.value ? parse(*text.value) : read_result{{}, text.error};
	}
} // namespace pbd::replay_standby
