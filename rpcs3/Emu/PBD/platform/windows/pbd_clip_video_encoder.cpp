#include "stdafx.h"
#ifdef _WIN32
#include "Emu/PBD/platform/windows/pbd_clip_video_encoder.h"
#include "Emu/PBD/core/util/pbd_exception_text.h"
#include "Emu/PBD/platform/display/pbd_clip_checks.h"
#include "Emu/PBD/platform/display/pbd_clip_colours.h"
#include "Utilities/StrUtil.h"

#include <algorithm>
#include <limits>
#include <memory>
#include <source_location>
#include <stdexcept>
#include <utility>

extern "C"
{
#include <libavutil/pixfmt.h>
#include <libswscale/swscale.h>
}

#include <d3d10.h>
#include <strmif.h>
#include <codecapi.h>
#include <objbase.h>
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")

LOG_CHANNEL(clips_log, "PBD Clips");

namespace pbd::clips
{
	namespace
	{
		constexpr LONGLONG unstamped = std::numeric_limits<LONGLONG>::min();

		void check_windows(HRESULT result, std::source_location call = std::source_location::current())
		{
			if (FAILED(result))
				throw std::runtime_error(fmt::format("Windows error 0x%08x at %s", static_cast<u32>(result), check_place(call)));
		}

		std::string text(IMFAttributes* from, const GUID& key)
		{
			WCHAR* value = nullptr;
			UINT32 length = 0;
			if (FAILED(from->GetAllocatedString(key, &value, &length)))
				return "unknown";
			const std::unique_ptr<void, decltype(&CoTaskMemFree)> owner(value, &CoTaskMemFree);
			return wchar_to_utf8({value, length});
		}

		// A video format of whole pictures, 60 a second, with square pixels and the colours of pbd_clip_colours.h.
		Microsoft::WRL::ComPtr<IMFMediaType> video_type(const GUID& format, const display_shape::clip_size& size)
		{
			Microsoft::WRL::ComPtr<IMFMediaType> type;
			check_windows(MFCreateMediaType(&type));
			check_windows(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video));
			check_windows(type->SetGUID(MF_MT_SUBTYPE, format));
			check_windows(type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive));
			check_windows(MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, size.width, size.height));
			check_windows(MFSetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, 60, 1));
			check_windows(MFSetAttributeRatio(type.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1));
			check_windows(type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235));
			check_windows(type->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709));
			check_windows(type->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709));
			check_windows(type->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709));
			return type;
		}
	} // namespace

	void media_foundation::start()
	{
		// Windows editions without the Media Feature Pack must still be able to play.
		static const auto module = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
		require(module != nullptr);
		check_windows(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
		m_com = true;
		check_windows(MFStartup(MF_VERSION, MFSTARTUP_LITE));
		m_started = true;
	}
	media_foundation::~media_foundation()
	{
		if (m_started)
			MFShutdown();
		if (m_com)
			CoUninitialize();
	}

	video_encoder::~video_encoder()
	{
		close();
	}
	void video_encoder::release()
	{
		if (m_encoder)
		{
			ptr<IMFShutdown> shutdown;
			if (SUCCEEDED(m_encoder.As(&shutdown)))
				shutdown->Shutdown();
		}
		m_events.Reset();
		m_encoder.Reset();
		m_surfaces.close();
		m_output.Reset();
		m_input_credit = 0;
		m_encoding = 0;
		m_draining = false;
	}
	void video_encoder::close()
	{
		release();
		m_manager.Reset();
		m_context.Reset();
		m_device.Reset();
		sws_freeContext(m_scaler);
		m_scaler = nullptr;
	}

	void video_encoder::property(const GUID& key, unsigned value)
	{
		ptr<ICodecAPI> api;
		if (SUCCEEDED(m_encoder.As(&api)))
		{
			VARIANT option{};
			option.vt = VT_UI4;
			option.ulVal = value;
			api->SetValue(&key, &option);
		}
	}
	void video_encoder::force_keyframe()
	{
		property(CODECAPI_AVEncVideoForceKeyFrame, 1);
	}

	void video_encoder::open(const display_shape::clip_size& size)
	{
		m_size = size;
		check_windows(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
			D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
			D3D11_SDK_VERSION, &m_device, nullptr, &m_context));
		ptr<ID3D10Multithread> multithread;
		if (SUCCEEDED(m_device.As(&multithread)))
			multithread->SetMultithreadProtected(TRUE);
		UINT token = 0;
		check_windows(MFCreateDXGIDeviceManager(&token, &m_manager));
		check_windows(m_manager->ResetDevice(m_device.Get(), token));
		// A report needs both the card and the encoder to tell a driver problem from a mismatch.
		std::string card = "unknown";
		DXGI_ADAPTER_DESC adapter{};
		ptr<IDXGIDevice> graphics;
		ptr<IDXGIAdapter> display;
		if (SUCCEEDED(m_device.As(&graphics)) && SUCCEEDED(graphics->GetAdapter(&display)) && SUCCEEDED(display->GetDesc(&adapter)))
			card = wchar_to_utf8(adapter.Description);
		IMFActivate** list = nullptr;
		UINT32 count = 0;
		bool on_card = false;
		check_windows(h264_encoders(m_device.Get(), &list, &count, on_card));
		const auto free_list = [count](IMFActivate** entries)
		{
			for (UINT32 i = 0; i < count; ++i)
				if (entries[i])
					entries[i]->Release();
			CoTaskMemFree(entries);
		};
		std::unique_ptr<IMFActivate*, decltype(free_list)> owner(list, free_list);
		std::vector<ptr<IMFActivate>> choices(count);
		for (UINT32 i = 0; i < count; ++i)
			choices[i].Attach(std::exchange(list[i], nullptr));
		owner.reset();
		clips_log.notice("Clip recorder: graphics card \"%s\" (vendor 0x%04x, device 0x%04x), H.264 encoders: %u %s",
			card, adapter.VendorId, adapter.DeviceId, count, on_card ? "on this card" : "with no card matched");
		require(start_first(choices, [&](const ptr<IMFActivate>& choice)
			{
				start(*choice.Get(), on_card);
			},
			[this]
			{
				clips_log.warning("Clip recorder: that encoder did not start: %s", pbd::current_exception_text());
				release();
			}));
	}

	void video_encoder::start(IMFActivate& choice, bool on_card)
	{
		const HRESULT made = choice.ActivateObject(IID_PPV_ARGS(m_encoder.ReleaseAndGetAddressOf()));
		ptr<IMFAttributes> attributes;
		UINT32 asynchronous = 0, aware = 0;
		if (SUCCEEDED(made) && SUCCEEDED(m_encoder->GetAttributes(&attributes)))
		{
			attributes->GetUINT32(MF_TRANSFORM_ASYNC, &asynchronous);
			attributes->GetUINT32(MF_SA_D3D11_AWARE, &aware);
		}
		clips_log.notice("Clip recorder: H.264 encoder \"%s\" (%s, %s, reads %s)", text(&choice, MFT_FRIENDLY_NAME_Attribute),
			text(&choice, MFT_ENUM_HARDWARE_VENDOR_ID_Attribute), asynchronous ? "asynchronous" : "synchronous", aware ? "textures" : "memory");
		check_windows(made);
		require(attributes && asynchronous != 0);
		check_windows(attributes->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE));
		const auto raw = video_type(MFVideoFormat_NV12, m_size);
		// Textures go only to an encoder on the device's card, and only from the frame pool; otherwise frames go in system
		// memory, as they do for an encoder that reads no textures.
		m_gpu_input = aware != 0 && on_card;
		if (m_gpu_input)
		{
			if (const HRESULT pool = m_surfaces.open(m_manager.Get(), m_device.Get(), raw.Get()); FAILED(pool))
			{
				clips_log.warning("Clip recorder: no texture frames for the encoder (0x%08x); frames go through system memory", static_cast<u32>(pool));
				m_gpu_input = false;
			}
		}
		if (m_gpu_input)
			check_windows(m_encoder->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, reinterpret_cast<ULONG_PTR>(m_manager.Get())));
		check_windows(m_encoder.As(&m_events));
		property(CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_CBR);
		property(CODECAPI_AVEncCommonMeanBitRate, 8'000'000);
		property(CODECAPI_AVEncMPVGOPSize, 60);
		property(CODECAPI_AVEncMPVDefaultBPictureCount, 0);
		ptr<ICodecAPI> api;
		if (SUCCEEDED(m_encoder.As(&api)))
		{
			VARIANT low{};
			low.vt = VT_BOOL;
			low.boolVal = VARIANT_TRUE;
			api->SetValue(&CODECAPI_AVLowLatencyMode, &low);
		}
		const auto encoded = video_type(MFVideoFormat_H264, m_size);
		check_windows(encoded->SetUINT32(MF_MT_AVG_BITRATE, 8'000'000));
		check_windows(encoded->SetUINT32(MF_MT_MPEG2_PROFILE, 66)); // H.264 Baseline forbids reordered B pictures.
		check_windows(m_encoder->SetOutputType(0, encoded.Get(), 0));
		check_windows(m_encoder->SetInputType(0, raw.Get(), 0));
		property(CODECAPI_AVEncMPVGOPSize, 60);
		property(CODECAPI_AVEncMPVDefaultBPictureCount, 0);
		check_windows(m_encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0));
		check_windows(m_encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0));
	}

	bool video_encoder::submit(const utils::video_sink::encoder_frame& value)
	{
		if (!m_input_credit)
			return false;
		m_scaler = sws_getCachedContext(m_scaler, value.width, value.height, static_cast<AVPixelFormat>(value.av_pixel_format),
			m_size.width, m_size.height, AV_PIX_FMT_NV12, SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
		require(m_scaler && convert_to_clip_colours(*m_scaler));
		const u8* source[]{value.data.data(), nullptr, nullptr, nullptr};
		const int stride[]{static_cast<int>(value.pitch), 0, 0, 0};
		// Scales straight into the encoder's frame.
		const auto scale = [&](u8* luma, u8* chroma, std::size_t pitch)
		{
			u8* target[]{luma, chroma, nullptr, nullptr};
			const int pitches[]{static_cast<int>(pitch), static_cast<int>(pitch), 0, 0};
			return sws_scale(m_scaler, source, stride, 0, value.height, target, pitches) == static_cast<int>(m_size.height);
		};
		ptr<IMFSample> sample;
		if (m_gpu_input)
		{
			const HRESULT result = m_surfaces.next(sample, scale);
			if (result == MF_E_SAMPLEALLOCATOR_EMPTY)
				return false;
			check_windows(result);
		}
		else
		{
			const DWORD size = m_size.width * m_size.height * 3 / 2;
			ptr<IMFMediaBuffer> bytes;
			check_windows(MFCreateMemoryBuffer(size, &bytes));
			BYTE* data = nullptr;
			check_windows(bytes->Lock(&data, nullptr, nullptr));
			const bool scaled = scale(data, data + m_size.width * m_size.height, m_size.width);
			bytes->Unlock();
			require(scaled);
			check_windows(bytes->SetCurrentLength(size));
			check_windows(MFCreateSample(&sample));
			check_windows(sample->AddBuffer(bytes.Get()));
		}
		if (!m_keyframe_ms || value.timestamp_ms - *m_keyframe_ms >= 1000)
		{
			property(CODECAPI_AVEncVideoForceKeyFrame, 1);
			m_keyframe_ms = value.timestamp_ms;
		}
		check_windows(sample->SetSampleTime(static_cast<LONGLONG>(value.timestamp_ms) * 10'000));
		check_windows(sample->SetSampleDuration(10'000'000 / 60));
		check_windows(m_encoder->ProcessInput(0, sample.Get(), 0));
		--m_input_credit;
		++m_encoding;
		return true;
	}

	HRESULT video_encoder::read_sample(ptr<IMFSample>& sample)
	{
		MFT_OUTPUT_STREAM_INFO info{};
		check_windows(m_encoder->GetOutputStreamInfo(0, &info));
		const bool own = !(info.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES);
		if (own)
		{
			// One sample with one buffer takes every packet, whose bytes are copied out before the next. What the last
			// packet left on it, its keyframe mark and time above all, is cleared first.
			const DWORD size = std::max<DWORD>(info.cbSize, 2 * 1024 * 1024);
			DWORD buffers = 0;
			if (!m_output || m_output_size < size || FAILED(m_output->GetBufferCount(&buffers)) || buffers != 1)
			{
				ptr<IMFMediaBuffer> data;
				check_windows(MFCreateMemoryBuffer(size, &data));
				ptr<IMFSample> fresh;
				check_windows(MFCreateSample(&fresh));
				check_windows(fresh->AddBuffer(data.Get()));
				m_output = std::move(fresh);
				m_output_size = size;
			}
			ptr<IMFMediaBuffer> data;
			check_windows(m_output->GetBufferByIndex(0, &data));
			check_windows(data->SetCurrentLength(0));
			check_windows(m_output->DeleteAllItems());
			check_windows(m_output->SetSampleTime(unstamped));
			check_windows(m_output->SetSampleDuration(10'000'000 / 60));
		}
		MFT_OUTPUT_DATA_BUFFER output{};
		output.pSample = own ? m_output.Get() : nullptr;
		DWORD flags = 0;
		const auto result = m_encoder->ProcessOutput(0, 1, &output, &flags);
		// Owned from here, so a failure below releases them.
		ptr<IMFCollection> unused;
		unused.Attach(output.pEvents);
		if (own)
			sample = m_output;
		else
			sample.Attach(output.pSample);
		return result;
	}

	std::vector<u8> video_encoder::header() const
	{
		std::vector<u8> bytes;
		ptr<IMFMediaType> type;
		check_windows(m_encoder->GetOutputCurrentType(0, &type));
		UINT32 size = 0;
		if (SUCCEEDED(type->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &size)) && size && size < 65536)
		{
			bytes.resize(size);
			check_windows(type->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, bytes.data(), size, nullptr));
		}
		return bytes;
	}

	packet_ptr video_encoder::read_packet()
	{
		ptr<IMFSample> sample;
		check_windows(read_video_frame(*m_encoder.Get(), m_output_changed, [&]
			{
				sample.Reset();
				return read_sample(sample);
			}));
		require(sample);
		LONGLONG time = 0, duration = 10'000'000 / 60;
		UINT32 key = 0;
		check_windows(sample->GetSampleTime(&time));
		require(time != unstamped);
		sample->GetSampleDuration(&duration);
		sample->GetUINT32(MFSampleExtension_CleanPoint, &key);
		ptr<IMFMediaBuffer> data;
		check_windows(sample->ConvertToContiguousBuffer(&data));
		std::shared_ptr<packet> value;
		check_windows(copy_video_packet(*data.Get(), [&](const BYTE* source, DWORD size)
			{
				value = std::make_shared<packet>();
				value->bytes.assign(source, source + size);
			}));
		value->time_us = time / 10;
		value->duration_us = duration / 10;
		value->keyframe = key != 0;
		return value;
	}

	void video_encoder::drain()
	{
		if (m_encoding && !m_draining)
		{
			check_windows(m_encoder->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0));
			m_draining = true;
			m_input_credit = 0;
		}
	}

	void video_encoder::pump(const std::function<void(packet_ptr)>& deliver)
	{
		for (unsigned count = 0; count < 32; ++count)
		{
			ptr<IMFMediaEvent> event;
			const auto result = m_events->GetEvent(MF_EVENT_FLAG_NO_WAIT, &event);
			if (result == MF_E_NO_EVENTS_AVAILABLE)
				return;
			check_windows(result);
			MediaEventType type{};
			check_windows(event->GetType(&type));
			HRESULT event_status = S_OK;
			check_windows(event->GetStatus(&event_status));
			check_windows(event_status);
			if (type == METransformDrainComplete)
			{
				// A picture the encoder skipped never comes; the ones it made are all here.
				m_encoding = 0;
				m_draining = false;
				check_windows(m_encoder->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0));
			}
			if (type == METransformNeedInput && !m_draining)
				m_input_credit = std::min(m_input_credit + 1, 8u);
			if (type == METransformHaveOutput)
			{
				if (m_encoding)
					--m_encoding;
				deliver(read_packet());
			}
		}
	}
} // namespace pbd::clips
#endif
