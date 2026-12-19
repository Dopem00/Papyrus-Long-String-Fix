// Papyrus Long String Fix - SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE and NOTICE)
#pragma once
// The code the site jumps to. Shared by the plugin and the offline test (which disassembles it).
#include <xbyak/xbyak.h>
#include <cstdint>

namespace lsf
{
	// which registers hold what at the site
	enum class Layout
	{
		kAE,  // ID 104661 +0x296: list rsi, chunk rbp, length bx, index r12d
		kSE   // ID 97931 +0x107 (SE 1.5.97, VR 1.4.15): list r13, chunk rbx, length di, index esi
	};

	// AE: replaces the 33 bytes at 104661+0x296: rbp = a_reserve(rcx = rsi chunk list, rdx = rbp chunk, r8d = bx length,
	// r9d = r12d string index), then on to a_back (104661+0x2B7, "mov r14d, r12d"). rax, rcx, rdx and r8-r11 are free
	// here (the original's call to ID 104744 clobbers them too); rsp is 16-byte aligned inside 104661's body, so the
	// 0x20 shadow space keeps the call aligned.
	// SE/VR: replaces the 63 bytes at 97931+0x107 the same way with rbx = a_reserve(r13, rbx, di, esi), then on to
	// 97931+0x146 ("mov r9d, esi"), which sets rcx, rdx, r8 and r9 before it reads any of them; rax is not read before
	// the next call either. 97931's 5 pushes + sub rsp, 0x40 leave rsp 16-byte aligned in its body.
	struct Cave : Xbyak::CodeGenerator
	{
		Cave(std::uintptr_t a_reserve, std::uintptr_t a_back, Layout a_layout = Layout::kAE)
		{
			const bool ae = a_layout == Layout::kAE;
			sub(rsp, 0x20);
			mov(rcx, ae ? rsi : r13);
			mov(rdx, ae ? rbp : rbx);
			movzx(r8d, ae ? bx : di);
			mov(r9d, ae ? r12d : esi);
			mov(rax, a_reserve);
			call(rax);
			add(rsp, 0x20);
			mov(ae ? rbp : rbx, rax);
			mov(rax, a_back);
			jmp(rax);
		}
	};
}
