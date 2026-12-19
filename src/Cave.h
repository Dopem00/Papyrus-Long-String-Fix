// Papyrus Long String Fix - SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE and NOTICE)
#pragma once
// The code the site jumps to. Shared by the plugin and the offline test (which disassembles it).
#include <xbyak/xbyak.h>
#include <cstdint>

namespace lsf
{
	// replaces the 33 bytes at 104661+0x296: rbp = a_reserve(rcx = rsi chunk list, rdx = rbp chunk, r8d = bx length,
	// r9d = r12d string index), then on to a_back (104661+0x2B7, "mov r14d, r12d"). rax, rcx, rdx and r8-r11 are free
	// here (the original's call to ID 104744 clobbers them too); rsp is 16-byte aligned inside 104661's body, so the
	// 0x20 shadow space keeps the call aligned.
	struct Cave : Xbyak::CodeGenerator
	{
		Cave(std::uintptr_t a_reserve, std::uintptr_t a_back)
		{
			sub(rsp, 0x20);
			mov(rcx, rsi);
			mov(rdx, rbp);
			movzx(r8d, bx);
			mov(r9d, r12d);
			mov(rax, a_reserve);
			call(rax);
			add(rsp, 0x20);
			mov(rbp, rax);
			mov(rax, a_back);
			jmp(rax);
		}
	};
}
