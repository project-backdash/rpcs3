#pragma once

// The hardware video encoder of pbd_clip_video_encoder.h on the recorder's graphics card, and its input frames.
#ifdef _WIN32
#include <windows.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <wrl/client.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfuuid.lib")

namespace pbd::clips
{
	template <class Buffer, class Copy>
	HRESULT copy_video_packet(Buffer& buffer, const Copy& copy)
	{
		BYTE* source = nullptr;
		DWORD size = 0;
		const HRESULT result = buffer.Lock(&source, nullptr, &size);
		if (FAILED(result))
			return result;
		struct unlock
		{
			Buffer& buffer;
			~unlock()
			{
				buffer.Unlock();
			}
		} lock{buffer};
		copy(source, size);
		return S_OK;
	}

	// A format change invalidates the output buffer requirements. Each read asks the encoder for them again.
	template <class Encoder, class Read>
	HRESULT read_video_frame(Encoder& encoder, bool& changed, const Read& read)
	{
		changed = false;
		// A driver that keeps rejecting its own format must not prevent recorder shutdown.
		constexpr unsigned max_changes = 8;
		for (unsigned changes = 0;; ++changes)
		{
			HRESULT result = read();
			if (result != MF_E_TRANSFORM_STREAM_CHANGE || changes == max_changes)
				return result;
			Microsoft::WRL::ComPtr<IMFMediaType> type;
			result = encoder.GetOutputAvailableType(0, 0, &type);
			if (FAILED(result))
				return result;
			result = encoder.SetOutputType(0, type.Get(), 0);
			if (FAILED(result))
				return result;
			changed = true;
		}
	}

	// An MP4 keeps its opening parameter sets. Finish that part before accepting a different stream.
	template <class Recent, class Recording, class Finish>
	void video_header(std::vector<std::uint8_t>& current, std::vector<std::uint8_t> next,
		Recent& recent, Recording& recording, std::int64_t since, Finish finish)
	{
		if (current == next)
			return;
		if (!current.empty())
		{
			recent.clear();
			if (recording.active())
			{
				if (auto part = recording.stop())
					finish(std::move(part));
				recording.start(since);
			}
		}
		current = std::move(next);
	}

	// Hardware H.264 encoders in Media Foundation's order, through `list` and `count` as MFTEnumEx returns them; the caller
	// releases each and frees the array. An encoder fed textures must sit on the card that made them, so only the encoders of
	// `device`'s card are listed (`on_card`). Every hardware encoder is listed when the card names none, or when Windows has no
	// MFTEnum2.
	HRESULT h264_encoders(ID3D11Device* device, IMFActivate*** list, UINT32* count, bool& on_card);

	// NV12 frames from a fixed pool. A frame goes back to the pool when the encoder releases it, so recording creates no
	// graphics memory per frame. Direct3D 11 destroys a released texture only once its device is flushed, and an encoder
	// need not flush it: with a new texture for every frame the game grew by about 80 MB a second on some drivers.
	class input_frames
	{
		template <class T>
		using ptr = Microsoft::WRL::ComPtr<T>;
		ptr<IMFVideoSampleAllocatorEx> m_pool;
		ptr<ID3D11DeviceContext> m_context;
		// Written in turn, so a frame never waits for the GPU to finish copying the one before.
		std::array<ptr<ID3D11Texture2D>, 2> m_uploads;
		unsigned m_upload = 0;
		UINT32 m_height = 0;

	public:
		// A low-latency encoder holds a few frames. The pool grows to what the encoder keeps, up to this many (22 MB at
		// 1280 x 720); a frame that finds none free waits in the recorder's queue until one comes back.
		static constexpr DWORD most = 16;

		input_frames() = default;
		input_frames(const input_frames&) = delete;
		input_frames& operator=(const input_frames&) = delete;
		~input_frames()
		{
			close();
		}

		// `manager` holds `device`; `type` is the encoder's NV12 input type.
		HRESULT open(IMFDXGIDeviceManager* manager, ID3D11Device* device, IMFMediaType* type);

		// Fills a free frame through write(luma, chroma, pitch), which writes `height` rows of luma and then height / 2
		// rows of interleaved chroma, each row `pitch` bytes after the last, and returns whether it did. It must not
		// throw. While the encoder holds every frame this returns MF_E_SAMPLEALLOCATOR_EMPTY without calling write.
		template <typename Write>
		HRESULT next(ptr<IMFSample>& frame, Write&& write)
		{
			frame.Reset();
			ptr<IMFSample> sample;
			HRESULT result = m_pool->AllocateSample(&sample);
			ptr<IMFMediaBuffer> buffer;
			ptr<IMFDXGIBuffer> surface;
			ptr<IMF2DBuffer> planes;
			ptr<ID3D11Texture2D> texture;
			UINT index = 0;
			DWORD length = 0;
			if (SUCCEEDED(result))
				result = sample->GetBufferByIndex(0, &buffer);
			if (SUCCEEDED(result))
				result = buffer.As(&surface);
			if (SUCCEEDED(result))
				result = surface->GetResource(IID_PPV_ARGS(&texture));
			if (SUCCEEDED(result))
				result = surface->GetSubresourceIndex(&index);
			// Encoders read the length an input buffer reports.
			if (SUCCEEDED(result))
				result = buffer.As(&planes);
			if (SUCCEEDED(result))
				result = planes->GetContiguousLength(&length);
			if (SUCCEEDED(result))
				result = buffer->SetCurrentLength(length);
			ID3D11Texture2D* const upload = m_uploads[m_upload].Get();
			D3D11_MAPPED_SUBRESOURCE mapped{};
			if (SUCCEEDED(result))
				result = m_context->Map(upload, 0, D3D11_MAP_WRITE, 0, &mapped);
			if (FAILED(result))
				return result;
			// An NV12 upload texture holds its chroma rows right after its `height` luma rows.
			auto* const luma = static_cast<std::uint8_t*>(mapped.pData);
			const std::size_t pitch = mapped.RowPitch;
			const bool written = write(luma, luma + pitch * m_height, pitch);
			m_context->Unmap(upload, 0);
			if (!written)
				return E_FAIL;
			m_upload ^= 1;
			m_context->CopySubresourceRegion(texture.Get(), index, 0, 0, 0, upload, 0, nullptr);
			// The copy reaches the GPU before the encoder learns of the frame, and the device frees what was released
			// since the last frame, whichever driver the encoder runs on.
			m_context->Flush();
			frame = std::move(sample);
			return S_OK;
		}

		// Samples the encoder still holds are freed when it releases them.
		void close();
	};
} // namespace pbd::clips
#endif
