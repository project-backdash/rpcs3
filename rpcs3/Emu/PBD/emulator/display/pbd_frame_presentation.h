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
		static Capture& get() noexcept
		{
			static Capture value;
			return value;
		}
	};

	class capture : public image_capture<capture>
	{
		friend class image_capture<capture>;
		u32 count = 0;
		std::shared_ptr<diagnostics::budget> allowance;
		u64 bytes = 0, previous_size = 0, max_bytes = 0;
		bool enabled = false;
		static constexpr u32 max_frames = 32;
		static u32 frame_limit() noexcept
		{
			return pbd::ordinary_metrics::requested() ? 1u : max_frames;
		}

		capture() noexcept;

	public:
		// Called only by the owning Vulkan renderer thread, on guest flips.
		bool wants_frame(u64 size = 0) const noexcept
		{
			if (!enabled || count >= frame_limit() || !pbd::ordinary_metrics::capture_allowed())
				return false;
			// Before readback the last extent is the best estimate. Recheck the actual bytes on append.
			const auto needed = size ? size : previous_size ? previous_size : 4;
			return needed <= max_bytes - bytes && needed <= diagnostics::file::binary_room(*allowance);
		}
		void append(const std::vector<u8>& pixels, u32 width, u32 height, bool bgra, u32 buffer, u64 flip) noexcept;
	};
} // namespace pbd::frame_presentation
