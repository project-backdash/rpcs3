#include "stdafx.h"
#include <gtest/gtest.h>

#include "Emu/IdManager.h"
#include "Emu/System.h"
#include "Emu/emu_callbacks.h"
#include "Emu/system_config.h"
#include "Emu/Cell/lv2/sys_rsx.h"
#include "Emu/Memory/vm.h"
#include "Emu/RSX/GSFrameBase.h"
#include "Emu/RSX/RSXFIFO.h"
#include "Emu/RSX/RSXThread.h"

namespace rsx::FIFO
{
	// The end of a command buffer as libgcm lays it out: 4 MB in segments of 32 KB. Each segment ends in a JUMP to the next
	// one, and the last one in a JUMP back to the start. The game has other data behind the buffer.
	class RSXFIFOBufferEnd : public ::testing::Test
	{
	protected:
		static constexpr u32 s_buffer_ea = 0x40100000;
		static constexpr u32 s_buffer_start = 0x1000;  // libgcm leaves the first 4 KB out
		static constexpr u32 s_buffer_last = 0x3ffffc; // The last word
		static constexpr u32 s_segment_size = 0x8000;

		static constexpr u32 s_jump = RSX_METHOD_OLD_JUMP_CMD | s_buffer_start;
		static constexpr u32 s_acquire_packets = s_buffer_last - 16;
		static constexpr u32 s_awaited = 0x2ee5;

		RsxDmaControl m_ctrl{};
		std::unique_ptr<FIFO_control> m_fifo;

		const video_renderer m_renderer_setting = g_cfg.video.renderer.get();
		const rsx_fifo_mode m_fifo_setting = g_cfg.core.rsx_fifo_accuracy.get();
		const decltype(emu_callbacks::get_gs_frame) m_get_gs_frame = g_emu_callbacks.get_gs_frame;

		void SetUp() override
		{
			Emu.SetTestMode();
			g_cfg.video.renderer.set(video_renderer::null);
			g_cfg.core.rsx_fifo_accuracy.set(rsx_fifo_mode::atomic);
			g_emu_callbacks.get_gs_frame = []() -> std::unique_ptr<GSFrameBase>
			{
				return {};
			};

			// Only the pages the test reads: the start of the buffer, its last 64 KB and the 64 KB behind it
			vm::init();
			map_pages(s_buffer_ea, 0x10000);
			map_pages(s_buffer_ea + 0x3f0000, 0x20000);

			// The renderer's thread is not started, so the test is the puller
			g_fxo->reset();
			const auto render = g_fxo->init<rsx::thread>(nullptr);
			ASSERT_TRUE(render);

			for (u32 mb : {0u, 3u, 4u})
			{
				render->iomap_table.ea[mb].release(s_buffer_ea + (mb << 20));
			}

			render->ctrl = &m_ctrl;
			m_fifo = std::make_unique<FIFO_control>(render);
		}

		void TearDown() override
		{
			m_fifo.reset();
			g_fxo->clear();
			vm::close();

			g_emu_callbacks.get_gs_frame = m_get_gs_frame;
			g_cfg.core.rsx_fifo_accuracy.set(m_fifo_setting);
			g_cfg.video.renderer.set(m_renderer_setting);
		}

		static void map_pages(u32 addr, u32 size)
		{
			ASSERT_TRUE(!!vm::map(addr, size, vm::block_size_64k));
			ASSERT_TRUE(!!vm::falloc(addr, size));
		}

		static void write(u32 offset, std::initializer_list<u32> words)
		{
			for (u32 word : words)
			{
				vm::write32(s_buffer_ea + offset, word);
				offset += 4;
			}
		}

		static constexpr u32 packet(u32 reg, u32 count)
		{
			return (count << 18) | (reg << 2);
		}

		// One packet from `first` on, then the wait for the game's next frame, then the JUMP in the buffer's last word.
		// The game is already past the JUMP: PUT is in the first segment.
		void write_buffer_end(u32 first)
		{
			write(first, {packet(NV4097_SET_TRANSFORM_CONSTANT, (s_acquire_packets - first) / 4 - 1)});
			write(s_acquire_packets, {packet(NV406E_SEMAPHORE_OFFSET, 1), 0xfd0, packet(NV406E_SEMAPHORE_ACQUIRE, 1), s_awaited});
			write(s_buffer_last, {s_jump});
			write(s_buffer_last + 4 + 0xc0, {0xffffffff}); // Not a method header
			write(s_buffer_start, {packet(NV406E_SET_REFERENCE, 1), 7});

			m_ctrl.put = s_buffer_start + 8;
			m_fifo->set_get(first);
		}

		// Reads one packet to its last argument, where the renderer runs the method
		register_pair read_packet()
		{
			register_pair command{};
			m_fifo->read(command);

			while (m_fifo->get_remaining_args_count())
			{
				m_fifo->read(command);
			}

			return command;
		}

		void end_packet()
		{
			m_fifo->inc_get(false);
			m_fifo->sync_get();
		}

		// libgcm's condition for the game to go on into a segment. It asks again until this holds, without a time limit.
		bool game_may_enter(u32 segment) const
		{
			const u32 get = m_ctrl.get;
			const u32 first = segment * s_segment_size;
			const u32 last = first + s_segment_size - 4;
			return get >= s_buffer_start && get <= s_buffer_last && (get < first || get > last);
		}

		void wait_at_buffer_end(u32 first)
		{
			write_buffer_end(first);
			read_packet();
			end_packet();
			read_packet();
			end_packet();

			const register_pair acquire = read_packet();
			ASSERT_EQ(acquire.reg >> 2, u32{NV406E_SEMAPHORE_ACQUIRE});
			ASSERT_EQ(acquire.value, s_awaited);

			// The renderer waits here until the game has written its next frame, which goes on in the second segment
			EXPECT_TRUE(game_may_enter(1)) << "GET is 0x" << std::hex << u32{m_ctrl.get};
			end_packet();
			EXPECT_TRUE(game_may_enter(1)) << "GET is 0x" << std::hex << u32{m_ctrl.get};

			// The JUMP is still followed
			register_pair command{};
			m_fifo->read(command);
			ASSERT_EQ(command.reg, s_jump);
			m_fifo->set_get(s_buffer_start, command.reg);
			EXPECT_EQ(u32{m_ctrl.get}, s_buffer_start);

			const register_pair reference = read_packet();
			EXPECT_EQ(reference.reg >> 2, u32{NV406E_SET_REFERENCE});
			EXPECT_EQ(reference.value, 7u);
			end_packet();

			m_fifo->read(command);
			EXPECT_EQ(command.reg, u32{FIFO_EMPTY});
		}
	};

	// The fetched block reaches past the buffer: the JUMP is the last word of the block's first line
	TEST_F(RSXFIFOBufferEnd, GetStaysInTheBufferWhenTheBlockReachesPastIt)
	{
		wait_at_buffer_end(s_buffer_last + 4 - 128);
	}

	// The fetched block ends with the buffer: the JUMP is the block's last word
	TEST_F(RSXFIFOBufferEnd, GetStaysInTheBufferWhenTheBlockEndsWithIt)
	{
		wait_at_buffer_end(s_buffer_last + 4 - 1024);
	}
} // namespace rsx::FIFO
