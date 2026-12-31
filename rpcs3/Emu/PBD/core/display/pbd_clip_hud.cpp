#include "Emu/PBD/core/display/pbd_clip_hud.h"

#include <atomic>
#include <mutex>

namespace pbd::clips::hud
{
	namespace
	{
		struct shared_state
		{
			std::mutex mutex;
			settings clips;
			std::atomic<bool> available{false};
			toast latest;
		};

		shared_state& state()
		{
			static shared_state value;
			return value;
		}
	} // namespace

	legend legend_for(const settings& clips, const controllers::display& device)
	{
		if (!clips.available)
			return {};
		legend out{true, {false, false, clips.save_key}, {false, false, clips.record_key}, {}, {}};
		if (device.active && device.family != "keyboard" && !device.clip_button.empty())
		{
			out.save_button = {true, false, device.clip_button};
			out.record_button = {true, true, device.clip_button};
		}
		if (!clips.background)
		{
			out.save = {};
			out.save_button = {};
		}
		return out;
	}

	const keys& stop_keys(const legend& shown)
	{
		return shown.record_button.text.empty() ? shown.record : shown.record_button;
	}

	std::vector<std::string_view> key_parts(std::string_view text)
	{
		std::vector<std::string_view> out;
		while (!text.empty())
		{
			const auto plus = text.find('+');
			if (plus)
				out.push_back(text.substr(0, plus));
			if (plus == std::string_view::npos)
				break;
			text.remove_prefix(plus + 1);
		}
		return out;
	}

	std::string length_text(unsigned seconds)
	{
		if (seconds >= 60 && seconds % 60 == 0)
			return std::to_string(seconds / 60) + " min";
		return std::to_string(seconds) + " s";
	}

	std::string duration_text(std::uint64_t ms)
	{
		const std::uint64_t seconds = ms / 1000;
		const std::uint64_t part = seconds % 60;
		return std::to_string(seconds / 60) + (part < 10 ? ":0" : ":") + std::to_string(part);
	}

	std::string_view title(toast_kind kind)
	{
		switch (kind)
		{
		case toast_kind::clip_saved: return "CLIP SAVED";
		case toast_kind::recording: return "RECORDING";
		case toast_kind::recording_saved: return "RECORDING SAVED";
		case toast_kind::none: break;
		}
		return {};
	}

	frame frame_at(std::uint64_t elapsed_ms, bool under_turn)
	{
		if (elapsed_ms >= hold_ms + fade_out_ms)
			return {};
		frame out{true, 1.f, under_turn ? turn_drop : 0.f, elapsed_ms % 1000 < 500};
		if (elapsed_ms < fade_in_ms)
		{
			const float t = static_cast<float>(elapsed_ms) / fade_in_ms;
			out.alpha = t;
			out.offset -= static_cast<float>(rise) * (1.f - t);
		}
		else if (elapsed_ms >= hold_ms)
			out.alpha = 1.f - static_cast<float>(elapsed_ms - hold_ms) / fade_out_ms;
		return out;
	}

	events::result events::update(bool recording_now, std::string_view recorded_now, std::string_view saved_now, std::uint64_t now_ms)
	{
		result out;
		const bool started = recording_now && !recording, stopped = !recording_now && recording;
		if (stopped && !recorded_now.empty() && recorded_now != recorded)
			out = {toast_kind::recording_saved, now_ms - started_ms};
		else if (!saved_now.empty() && saved_now != saved && saved_now != recorded_now)
			out = {toast_kind::clip_saved, 0};
		if (started)
		{
			started_ms = now_ms;
			out = {toast_kind::recording, 0};
		}
		recording = recording_now;
		recorded = std::string(recorded_now);
		saved = std::string(saved_now);
		return out;
	}

	void publish(const settings& value)
	{
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		shared.clips = value;
		shared.available.store(value.available, std::memory_order_relaxed);
	}

	bool available() noexcept
	{
		return state().available.load(std::memory_order_relaxed);
	}

	settings load()
	{
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		return shared.clips;
	}

	void show(toast_kind kind, std::uint64_t now_ms, std::uint64_t length_ms)
	{
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		if (kind == toast_kind::none || !shared.clips.available)
			return;
		shared.latest = {kind, now_ms, length_ms, shared.clips.seconds, shared.latest.serial + 1};
	}

	toast current()
	{
		auto& shared = state();
		std::lock_guard lock(shared.mutex);
		return shared.latest;
	}

	bool toast_showing(std::uint64_t now_ms)
	{
		const auto value = current();
		return value.kind != toast_kind::none && now_ms >= value.at_ms && frame_at(now_ms - value.at_ms).shown;
	}
} // namespace pbd::clips::hud
