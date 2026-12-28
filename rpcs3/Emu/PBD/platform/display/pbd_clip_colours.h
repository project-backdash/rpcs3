#pragma once

// The colours of a clip: BT.709 in limited range, which players expect of its 720 lines. The pictures are converted to them, and
// the encoder's format and the file both name them, so that no player has to guess.
extern "C"
{
#include <libavcodec/codec_par.h>
#include <libswscale/swscale.h>
}

namespace pbd::clips
{
	// Without this a scaler uses BT.601. False when it cannot convert that way.
	inline bool convert_to_clip_colours(SwsContext& scaler)
	{
		const int* bt709 = sws_getCoefficients(SWS_CS_ITU709);
		constexpr int full_range = 1, limited_range = 0, brightness = 0, contrast = 1 << 16, saturation = 1 << 16;
		return sws_setColorspaceDetails(&scaler, bt709, full_range, bt709, limited_range, brightness, contrast, saturation) >= 0;
	}

	inline void name_clip_colours(AVCodecParameters& video)
	{
		video.color_range = AVCOL_RANGE_MPEG; // limited
		video.color_primaries = AVCOL_PRI_BT709;
		video.color_trc = AVCOL_TRC_BT709;
		video.color_space = AVCOL_SPC_BT709;
	}
} // namespace pbd::clips
