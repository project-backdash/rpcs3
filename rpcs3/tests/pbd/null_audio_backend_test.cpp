#include "pbd_test.h"
#include "Emu/Audio/Null/NullAudioBackend.h"

#include <array>

using pbd::test::check;

PBD_TEST(PbdNullAudioBackend, AutomaticLayoutIsConcreteBeforeMixing)
{
	NullAudioBackend backend;
	for (const auto channels : {AudioChannelCnt::STEREO, AudioChannelCnt::SURROUND_5_1, AudioChannelCnt::SURROUND_7_1})
	{
		check(backend.Open("", AudioFreq::FREQ_44K, AudioSampleSize::S16, channels, audio_channel_layout::automatic));
		check(backend.get_channel_layout() != audio_channel_layout::automatic);
		check(backend.get_channels() == static_cast<u32>(channels));
		check(backend.get_sampling_rate() == 44100);
		check(backend.get_sample_size() == sizeof(s16));
		check(AudioBackend::default_layout_channel_count(backend.get_channel_layout()) == backend.get_channels());
		std::array<float, 8> samples{};
		AudioBackend::downmix(1, 8, backend.get_channel_layout(), samples.data(), samples.data());
		backend.Play();
		check(backend.IsPlaying());
	}
}

PBD_TEST(PbdNullAudioBackend, ReopenUsesTheRequestedFormatAndConcreteLayout)
{
	NullAudioBackend backend;
	check(backend.Open("", AudioFreq::FREQ_44K, AudioSampleSize::S16, AudioChannelCnt::SURROUND_7_1, audio_channel_layout::automatic));
	backend.Play();
	check(backend.Open("", AudioFreq::FREQ_96K, AudioSampleSize::FLOAT, AudioChannelCnt::SURROUND_7_1, audio_channel_layout::stereo));
	check(!backend.IsPlaying());
	check(backend.get_channel_layout() == audio_channel_layout::stereo);
	check(backend.get_channels() == 2);
	check(backend.get_sampling_rate() == 96000);
	check(backend.get_sample_size() == sizeof(float));
	std::array<float, 8> samples{};
	AudioBackend::downmix(1, 8, backend.get_channel_layout(), samples.data(), samples.data());
}
