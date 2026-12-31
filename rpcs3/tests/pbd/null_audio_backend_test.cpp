#include "pbd_test.h"
#include "Emu/Audio/Null/NullAudioBackend.h"

#include "Emu/Audio/AudioOutput.h"
#include <array>
#include <utility>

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

PBD_TEST(PbdNullAudioBackend, AFailedStreamStartReleasesTheCallbackLockBeforeClose)
{
	std::timed_mutex mutex;
	std::unique_lock lock(mutex);
	int closed = 0;
	const auto close = [&](int error)
	{
		check(!lock.owns_lock(), "cleanup must be able to acquire the callback lock");
		closed = error;
	};
	check(!audio_output::started(-1, lock, close) && closed == -1);
	lock.lock();
	check(audio_output::started(0, lock, close) && lock.owns_lock() && closed == -1);
}

PBD_TEST(PbdNullAudioBackend, ARejectedVoiceBufferDoesNotAcknowledgePlayback)
{
	pbd::held_presentation::lifecycle presentation(pbd::held_presentation::purpose::replay);
	check(presentation.bound());
	presentation.play(1234);
	presentation.picture(true);
	presentation.audio(0.5f);
	const float audible = 0.25f;
	audio_output::acknowledge(presentation, false, &audible, sizeof(audible), false);
	check(!presentation.ready(), "the voice refused the first buffer");
	const s16 silent = 0;
	audio_output::acknowledge(presentation, true, &silent, sizeof(silent), true);
	check(!presentation.ready(), "a silent buffer does not restore sound");
	audio_output::acknowledge(presentation, true, &audible, sizeof(audible), false);
	check(presentation.ready(), "the next audible submission counts");
}

PBD_TEST(PbdNullAudioBackend, ADeviceChangeDuringReopenReachesOnlyTheNewMixer)
{
	struct output
	{
		bool state = true, write = true, closed = false, changed = false;
		unsigned checks = 0;
		void SetStateCallback(std::nullptr_t) { state = false; }
		void SetWriteCallback(std::nullptr_t) { write = false; }
		void Close() { closed = !state && !write; }
		bool DefaultDeviceChanged() { ++checks; return std::exchange(changed, false); }
	} backend;

	audio_output::detach(backend);
	check(backend.closed);
	backend.changed = true;
	audio_output::device_watch replacement;
	check(replacement.changed(backend));
	check(!replacement.changed(backend) && backend.checks == 1);
	replacement.notify();
	check(!replacement.changed(backend) && backend.checks == 2);
}

PBD_TEST(PbdNullAudioBackend, AVoiceRecoversAfterConsecutiveRejections)
{
	audio_output::voice_submissions voice;
	check(!voice.needs_reset(true));
	check(!voice.needs_reset(false) && voice.refused == 1);
	check(!voice.needs_reset(true));
	check(!voice.needs_reset(false) && voice.refused == 2);
	check(voice.needs_reset(false) && voice.refused == 3);
}
