// Decodes the packets of a file tools/atrac_failure_packet.py wrote (PBDATR01: rate, channels, block size, then each
// packet with the FFmpeg error logged for it) with a fresh FFmpeg ATRAC3plus decoder, without an emulator, and counts
// the packets whose result differs from the logged one. Needs the headers and libraries of FFmpeg 5.1 or newer:
//     g++ -std=c++20 -o atrac_au_replay tools/atrac_au_replay.cpp -lavcodec -lavutil
extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavutil/error.h>
}
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>

static bool read32(std::ifstream& in, std::uint32_t& value)
{
	std::array<unsigned char, 4> bytes{};
	if (!in.read(reinterpret_cast<char*>(bytes.data()), bytes.size()))
		return false;
	value = std::uint32_t{bytes[0]} | std::uint32_t{bytes[1]} << 8 | std::uint32_t{bytes[2]} << 16 | std::uint32_t{bytes[3]} << 24;
	return true;
}

int main(int argc, char** argv)
{
	if (argc != 2)
		return 2;
	std::ifstream in(argv[1], std::ios::binary);
	std::array<char, 8> magic{};
	std::uint32_t rate = 0, channels = 0, nbytes = 0;
	if (!in.read(magic.data(), magic.size()) || std::memcmp(magic.data(), "PBDATR01", 8) ||
		!read32(in, rate) || !read32(in, channels) || !read32(in, nbytes) ||
		(rate != 44100 && rate != 48000) || !channels || channels > 8 || !nbytes || nbytes > 8192)
		return 2;
	AVCodecContext* context = avcodec_alloc_context3(avcodec_find_decoder(AV_CODEC_ID_ATRAC3P));
	if (!context)
		return 2;
	context->sample_rate = rate;
	context->ch_layout.nb_channels = channels;
	context->block_align = nbytes;
	context->thread_type = FF_THREAD_SLICE;
	AVPacket* packet = av_packet_alloc();
	AVFrame* frame = av_frame_alloc();
	bool valid = packet && frame && avcodec_open2(context, context->codec, nullptr) == 0;
	unsigned count = 0, failures = 0;
	while (valid && in.peek() != std::char_traits<char>::eof())
	{
		std::uint32_t size = 0, expected = 0;
		if (!read32(in, size) || !read32(in, expected) || !size || size > 8192 || av_new_packet(packet, size) < 0 ||
			!in.read(reinterpret_cast<char*>(packet->data), size))
		{
			valid = false;
			break;
		}
		const int error = avcodec_send_packet(context, packet);
		std::printf("packet=%u send=0x%08x expected=0x%08x\n", ++count, static_cast<unsigned>(error), expected);
		if (static_cast<std::uint32_t>(error) != expected)
			++failures;
		if (!error && avcodec_receive_frame(context, frame))
			valid = false;
		av_frame_unref(frame);
		av_packet_unref(packet);
	}
	av_frame_free(&frame);
	av_packet_free(&packet);
	avcodec_free_context(&context);
	std::printf("packets=%u mismatches=%u ffmpeg=%u\n", count, failures, avcodec_version());
	return !valid || !count ? 2 : failures ? 1 :
	                                         0;
}
