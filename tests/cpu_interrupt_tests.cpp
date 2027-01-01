// SPDX-License-Identifier: GPL-2.0-or-later

#include "dosbox_test_fixture.h"

namespace {

class CpuInterruptTest : public DOSBoxTestFixture {};

TEST_F(CpuInterruptTest, DiscardedInterruptHandler)
{
	// A Win16 app can install an interrupt handler in a discardable
	// segment. Windows needs #NP at the INT instruction to reload it.
	uint16_t segment = 0;
	uint16_t blocks  = 64;
	ASSERT_TRUE(DOS_AllocateMemory(&segment, &blocks));
	const auto base       = PhysicalMake(segment, 0);
	const auto saved_cpu  = cpu;
	const auto saved_regs = cpu_regs;
	const auto saved_segs = Segs;

	cpu.pmode = true;
	cpu.cpl   = 3;
	cpu.gdt.SetBase(base);
	cpu.gdt.SetLimit(0x1f);
	cpu.idt.SetBase(base + 0x20);
	cpu.idt.SetLimit(0x10f);

	constexpr uint16_t caller = 0x0b;
	constexpr uint16_t target = 0x13;
	Descriptor code           = {};
	code.saved.seg.type       = DESC_CODE_R_NC_A;
	code.saved.seg.dpl        = 3;
	code.saved.seg.limit_0_15 = 0xffff;
	code.saved.seg.p          = 1;
	cpu.gdt.SetDescriptor(caller, code);
	code.saved.seg.p = 0;
	cpu.gdt.SetDescriptor(target, code);

	Descriptor gate             = {};
	gate.saved.gate.type        = DESC_286_INT_GATE;
	gate.saved.gate.dpl         = 3;
	gate.saved.gate.p           = 1;
	gate.saved.gate.selector    = target;
	gate.saved.gate.offset_0_15 = 0x67e;
	gate.Save(cpu.idt.GetBase() + 8 * 0x21);
	gate.saved.gate.selector    = caller;
	gate.saved.gate.offset_0_15 = 0x100;
	gate.Save(cpu.idt.GetBase() + 8 * EXCEPTION_NP);

	SegSet16(ss, segment);
	reg_esp       = 0x400;
	Segs.val[cs]  = caller;
	Segs.phys[cs] = 0;
	reg_eip       = 0x200;
	CPU_SW_Interrupt(0x21, reg_eip + 2);

	EXPECT_EQ(SegValue(cs), caller);
	EXPECT_EQ(reg_eip, 0x100u);
	EXPECT_EQ(reg_sp, 0x3f8);
	EXPECT_EQ(mem_readw(base + 0x3f8), target & 0xfffc);
	EXPECT_EQ(mem_readw(base + 0x3fa), 0x200); // Retry INT, not its successor

	cpu      = saved_cpu;
	cpu_regs = saved_regs;
	Segs     = saved_segs;
	EXPECT_TRUE(DOS_FreeMemory(segment));
}

} // namespace
