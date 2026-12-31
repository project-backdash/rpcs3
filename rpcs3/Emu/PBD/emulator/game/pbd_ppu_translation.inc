// Included by PPUTranslator.cpp under LLVM_AVAILABLE. These member definitions use the
// translator's local instruction decoder and register helpers in the same translation unit.
int PPUTranslator::InputSlotAt(u32 at)
{
	const int slot = pbd::session_mode::rollback_input() ? pbd::executables::input_slot(m_info.pbd_profile, at) : -1;
	if (slot >= 0)
		m_hook_hits.push_back({at, pbd::ppu_object_name::hit_kind::input});
	return slot;
}

bool PPUTranslator::ObserveAt(u32 at)
{
	const bool found = pbd::fn_hook::observe_at(m_info.pbd_profile, at);
	if (found)
		m_hook_hits.push_back({at, pbd::ppu_object_name::hit_kind::observe});
	return found;
}

bool PPUTranslator::SkippableAt(u32 at)
{
	const bool found = pbd::fn_hook::skippable_at(m_info.pbd_profile, at);
	if (found)
		m_hook_hits.push_back({at, pbd::ppu_object_name::hit_kind::skippable});
	return found;
}

bool PPUTranslator::HookAt(u32 at)
{
	return InputSlotAt(at) >= 0 || ObserveAt(at) || SkippableAt(at);
}

void PPUTranslator::EmitSessionCall()
{
	const u32 here = static_cast<u32>(m_addr);
	const auto read_word = [&](u32 offset, u32& value)
	{
		const auto word = m_info.get_ptr<u32>(here + offset);
		if (!word)
			return false;
		value = *word;
		return true;
	};

	const int slot = InputSlotAt(here);
	if (slot < 0 || !pbd::rollback_session::slot_word_matches(slot, read_word))
		return;

	// The session reads and replaces the thread's registers, so they are stored first. r0 to r2 are arguments of the compiled
	// function, which FlushRegisters does not store. Every vector register in use is stored too. A change to this sequence
	// needs a new input tag (pbd_ppu_object_name.h run_tags).
	for (u32 reg = 0; reg < 3; reg++)
		RegStore(GetGpr(reg), m_gpr[reg]);
	for (u32 reg = 0; reg < 32; reg++)
		if (m_vr[reg])
			RegStore(GetVr(reg, VrType::vi32), m_vr[reg]);
	RegStore(m_ir->getInt32(here), m_cia);
	FlushRegisters();
	Call(GetType<void>(), pbd::ppu_import::update_latch, m_thread, m_ir->getInt32(here));

	// From here on every register is loaded again, also the LR loaded early for BLR and the r3 that may hold a new input.
	std::fill(std::begin(m_locals), std::end(m_locals), nullptr);
}

void PPUTranslator::EmitCopyLoop()
{
	const u32 here = static_cast<u32>(m_addr);
	// The object namer reads the same loop table: an object holding a loop head is named as holding the fast path.
	const auto copy_loop = pbd::executables::native_driver(m_info.pbd_profile) && pbd_jit_copy16_enabled() ? pbd::ppu_object_name::copy16_loop_at(here) : nullptr;
	if (!copy_loop)
		return;

	std::array<u32, 7> loop{};
	std::array<u8, 4 * loop.size()> bytes{};
	for (u32 i = 0; i < loop.size(); ++i)
	{
		// A relocation or probe needs the normal instruction path.
		const u32 at = here + i * 4;
		const auto word = m_info.get_ptr<u32>(at);
		if (!word || m_relocs.count(at) || HookAt(at))
			return;
		loop[i] = static_cast<u32>(*word);
		pbd::bytes::put_be32(bytes.data() + 4 * i, loop[i]);
	}
	if (!pbd::code_digest::matches(bytes, copy_loop->code))
		return;

	m_hook_hits.push_back({here, pbd::ppu_object_name::hit_kind::copy_loop});
	FlushRegisters();
	decltype(m_locals) saved_locals;
	decltype(m_globals) saved_globals;
	std::copy(std::begin(m_locals), std::end(m_locals), saved_locals);
	std::copy(std::begin(m_globals), std::end(m_globals), saved_globals);
	const auto fast = BasicBlock::Create(m_context, "pbd_copy16", m_function);
	const auto slow = BasicBlock::Create(m_context, "pbd_copy16_loop", m_function);
	m_ir->CreateCondBr(m_ir->CreateICmpEQ(RegLoad(m_ctr), m_ir->getInt64(16)), fast, slow);
	m_ir->SetInsertPoint(fast);
	const u64 saved_addr = m_addr;
	for (u32 iteration = 0; iteration < 16; iteration++)
	{
		for (u32 i = 0; i < 6; i++)
		{
			m_addr = here + i * 4;
			m_rel = nullptr;
			m_may_be_mmio = true;
			(this->*(s_ppu_decoder.decode(loop[i])))({loop[i]});
		}
	}
	RegStore(m_ir->getInt64(0), m_ctr);
	m_addr = saved_addr;
	FlushRegisters();
	CallFunction(copy_loop->end);
	std::copy(std::begin(saved_locals), std::end(saved_locals), m_locals);
	std::copy(std::begin(saved_globals), std::end(saved_globals), m_globals);
	m_ir->SetInsertPoint(slow);
	m_rel = nullptr;
	m_may_be_mmio = true;
}

void PPUTranslator::EmitFunctionProbe()
{
	const u32 here = static_cast<u32>(m_addr);
	const bool skippable = SkippableAt(here);
	if (!skippable && !ObserveAt(here))
		return;

	// The callback finds the registers stored, as in EmitSessionCall. Here the values already loaded are kept: the code goes on
	// in a new block below, and what is first loaded there does not reach the tail calls the translator makes for the
	// function's branch targets (LLVM: "Instruction does not dominate all uses", and the module does not load). For the same
	// reason LR and a register the callback replaces are loaded in this block.
	for (u32 reg = 0; reg < 3; reg++)
		RegStore(GetGpr(reg), m_gpr[reg]);
	RegStore(m_ir->getInt32(here), m_cia);
	const auto link = skippable ? RegLoad(m_lr) : nullptr;
	FlushRegisters();
	const auto answer = Call(GetType<u32>(), pbd::ppu_import::function_probe, m_thread, m_ir->getInt32(here));
	if (m_info.pbd_profile && here == m_info.pbd_profile->sites.gpu_load_probe)
	{
		// The callback replaces the GPU time the game has measured (rollback_session::gpu_elapsed_time).
		m_gpr[3] = nullptr;
		RegLoad(m_gpr[3]);
	}
	// The sites that shape the picture replace one register each (pbd_display_shape.h).
	switch (pbd::display_shape::replaced_register(here))
	{
	case pbd::display_shape::replaced::gpr0:
		m_gpr[0] = nullptr;
		RegLoad(m_gpr[0]);
		break;
	case pbd::display_shape::replaced::fpr10:
		m_fpr[10] = nullptr;
		RegLoad(m_fpr[10]);
		break;
	case pbd::display_shape::replaced::none:
		break;
	}

	const auto fatal_block = BasicBlock::Create(m_context, "pbd_fn_fatal", m_function);
	const auto answer_block = BasicBlock::Create(m_context, "pbd_fn_answer", m_function);
	m_ir->CreateCondBr(m_ir->CreateICmpEQ(answer, m_ir->getInt32(static_cast<u32>(pbd::fn_hook::hook_action::fatal))),
		fatal_block, answer_block);

	// The callback has told the thread to stop, which TestAborted does. The return after it makes sure that the game's code
	// does not go on in any case.
	m_ir->SetInsertPoint(fatal_block);
	TestAborted();
	m_ir->CreateRetVoid();

	m_ir->SetInsertPoint(answer_block);
	if (skippable)
	{
		// When the callback answers skip, the routine is not run: control goes back to its caller with the registers as they
		// are.
		const auto skip_block = BasicBlock::Create(m_context, "pbd_fn_skip", m_function);
		const auto keep_block = BasicBlock::Create(m_context, "pbd_fn_keep", m_function);
		m_ir->CreateCondBr(m_ir->CreateICmpEQ(answer, m_ir->getInt32(static_cast<u32>(pbd::fn_hook::hook_action::skip))),
			skip_block, keep_block);
		m_ir->SetInsertPoint(skip_block);
		CallFunction(0, link);
		m_ir->SetInsertPoint(keep_block);
	}
}
