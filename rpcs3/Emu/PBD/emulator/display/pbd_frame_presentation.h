#pragma once

#include "Emu/PBD/emulator/session/pbd_diagnostic_output.h"
#include "Emu/PBD/emulator/session/pbd_ordinary_metrics.h"
#include "pbd_present_identity.h"
#include "Emu/PBD/core/util/pbd_env_parse.h"

namespace pbd::frame_presentation
{
	// What this capture and those of a diagnostic build (pbd_exact_frame_capture.h) share: one instance for the process, a
	// file with a row for each frame, and the frames' images next to it.
	template <class Capture>
	class image_capture
	{
	protected:
		pbd::diagnostic_output output;
		std::filesystem::path directory;

		// `requested` is PBD_PRESENT_OUTPUT, whose folder every capture writes to.
		bool open_rows(const std::filesystem::path& requested, const char* name = nullptr)
		{
			if (!requested.is_absolute())
				return false;
			directory = requested.parent_path();
			return output.open(env::to_utf8(name ? directory / name : requested), fs::write_new + fs::isfile);
		}
		static bool valid_extent(const std::vector<u8>& pixels, u32 width, u32 height) noexcept
		{
			return width && height && width <= 4096 && height <= 4096 && pixels.size() == u64{width} * height * 4;
		}
		bool write_image(const std::string& name, const std::vector<u8>& pixels) const
		{
			pbd::diagnostic_output image(env::to_utf8(directory / name), fs::write_new + fs::isfile);
			return image && image.write(pixels.data(), pixels.size()) == pixels.size();
		}

	public:
		static std::unique_ptr<Capture>& slot() noexcept
		{
			static std::unique_ptr<Capture> value;
			return value;
		}
		static Capture& get() noexcept
		{
			auto& value = slot();
			if (!value)
				value.reset(new Capture);
			return *value;
		}
	};

	class capture : public image_capture<capture>
	{
		friend class image_capture<capture>;
		u32 count = 0;
		u64 bytes = 0;
		bool enabled = false;
		static constexpr u32 max_frames = 32;
		static constexpr u64 max_bytes = 512ull * 1024 * 1024;

		capture() noexcept;

	public:
		// Called only by the owning Vulkan renderer thread, on guest flips.
		bool wants_frame() const noexcept
		{
			return enabled && count < (pbd::ordinary_metrics::requested() ? 1u : max_frames) && bytes < max_bytes && pbd::ordinary_metrics::capture_allowed();
		}
		void append(const std::vector<u8>& pixels, u32 width, u32 height, bool bgra, u32 buffer, u64 flip) noexcept;
	};
} // namespace pbd::frame_presentation
