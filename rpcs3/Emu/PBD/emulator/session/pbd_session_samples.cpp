#include "Emu/PBD/emulator/session/pbd_session_samples.h"

namespace pbd::session_runtime
{
	u64 session_us(session_clock::time_point at)
	{
		return static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(at.time_since_epoch()).count());
	}

	owner_context read_context(const ppu_thread& ppu) noexcept
	{
		owner_context c;
		std::memcpy(c.gpr.data(), ppu.gpr, sizeof(ppu.gpr));
		std::memcpy(c.fpr.data(), ppu.fpr, sizeof(ppu.fpr));
		std::memcpy(c.vr.data(), ppu.vr, sizeof(ppu.vr));
		c.cr = ppu.cr.pack();
		c.vrsave = ppu.vrsave;
		c.lr = ppu.lr;
		c.ctr = ppu.ctr;
		c.xer = {u8{ppu.xer.so}, u8{ppu.xer.ov}, u8{ppu.xer.ca}, ppu.xer.cnt};
		return c;
	}

	void write_context(ppu_thread& ppu, const owner_context& c) noexcept
	{
		std::memcpy(ppu.gpr, c.gpr.data(), sizeof(ppu.gpr));
		std::memcpy(ppu.fpr, c.fpr.data(), sizeof(ppu.fpr));
		std::memcpy(ppu.vr, c.vr.data(), sizeof(ppu.vr));
		ppu.cr.unpack(c.cr);
		ppu.vrsave = c.vrsave;
		ppu.lr = c.lr;
		ppu.ctr = c.ctr;
		ppu.xer.so = c.xer[0] != 0;
		ppu.xer.ov = c.xer[1] != 0;
		ppu.xer.ca = c.xer[2] != 0;
		ppu.xer.cnt = c.xer[3];
	}

	std::string context_differences(const owner_context& a, const owner_context& b)
	{
		std::string out;
		const auto add = [&](const std::string& name)
		{
			if (!out.empty())
				out += ',';
			out += '"' + name + '"';
		};
		for (u32 i = 0; i < 32; i++)
		{
			if (a.gpr[i] != b.gpr[i])
				add(fmt::format("gpr%u", i));
			if (std::memcmp(&a.fpr[i], &b.fpr[i], sizeof(f64)))
				add(fmt::format("fpr%u", i));
			if (std::memcmp(&a.vr[i], &b.vr[i], sizeof(v128)))
				add(fmt::format("vr%u", i));
		}
		if (a.cr != b.cr)
			add("cr");
		if (a.vrsave != b.vrsave)
			add("vrsave");
		if (a.lr != b.lr)
			add("lr");
		if (a.ctr != b.ctr)
			add("ctr");
		if (a.xer != b.xer)
			add("xer");
		return out;
	}
} // namespace pbd::session_runtime
