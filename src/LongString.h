// Papyrus Long String Fix - SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE and NOTICE)
#pragma once
// The part of the fix that does not need the game: the chunk layout, the reserve decision, the shadow pool and the
// patch-site check. Shared by the plugin (main.cpp) and the offline unit test (tests/test_longstring.cpp).
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <vector>

namespace lsf
{
	// a string chunk of ID 104744: alloc(0x1018) = 0x1000 data bytes, cur at +0x1000, end at +0x1008 (= data + 0x1000),
	// the list link at +0x1010
	inline constexpr std::size_t kChunkData = 0x1000;
	inline constexpr std::size_t kCurOffset = 0x1000;
	inline constexpr std::size_t kEndOffset = 0x1008;
	inline constexpr std::size_t kChunkSize = 0x1018;

	// true when a string of a_len characters plus its terminator fits a fresh vanilla chunk
	constexpr bool FitsChunk(std::uint32_t a_len) { return static_cast<std::uint64_t>(a_len) + 1 <= kChunkData; }

	enum class Step
	{
		kKeep,   // the string fits the current chunk: keep rbp (vanilla)
		kFresh,  // take a fresh chunk from ID 104744 (vanilla, or the chunk after a shadow)
		kBig     // too long for any chunk: fresh chunk for the bookkeeping, then a shadow chunk over a heap buffer
	};

	// a_cur / a_end are the current chunk's +0x1000 / +0x1008, read only when the chunk is a vanilla one
	constexpr Step Decide(std::uint32_t a_len, std::uint64_t a_cur, std::uint64_t a_end, bool a_shadow)
	{
		if (!FitsChunk(a_len)) {
			return Step::kBig;
		}
		if (a_shadow) {
			return Step::kFresh;
		}
		// the game's own test at 104661+0x296: rcx = len + 1 + cur; cmp rcx, end; jbe keep
		return static_cast<std::uint64_t>(a_len) + 1 + a_cur <= a_end ? Step::kKeep : Step::kFresh;
	}

	// shadow chunks and their text buffers; owned here until Clear (next kPreLoadGame / kNewGame)
	class ShadowPool
	{
	public:
		// a shadow chunk whose cur/end frame a buffer of a_len + 1 bytes; 0 when out of memory. a_index = the string's
		// index in the save's string table (1.2.0: for the report after the load)
		std::uintptr_t MakeBig(std::uint32_t a_len, std::uint32_t a_index = 0)
		{
			const std::size_t size = static_cast<std::size_t>(a_len) + 1;
			Entry e;
			e.index = a_index;
			e.length = a_len;
			e.shadow.reset(new (std::nothrow) std::uint8_t[kChunkSize]());
			e.text.reset(new (std::nothrow) std::uint8_t[size]());
			if (!e.shadow || !e.text) {
				return 0;
			}
			const auto shadow = reinterpret_cast<std::uintptr_t>(e.shadow.get());
			const auto cur = reinterpret_cast<std::uintptr_t>(e.text.get());
			const auto end = cur + size;
			std::memcpy(e.shadow.get() + kCurOffset, &cur, sizeof(cur));
			std::memcpy(e.shadow.get() + kEndOffset, &end, sizeof(end));
			std::lock_guard l{ lock_ };
			try {
				entries_.push_back(std::move(e));
			} catch (...) {
				return 0;
			}
			return shadow;
		}

		bool IsShadow(std::uintptr_t a_chunk) const
		{
			std::lock_guard l{ lock_ };
			for (const auto& e : entries_) {
				if (reinterpret_cast<std::uintptr_t>(e.shadow.get()) == a_chunk) {
					return true;
				}
			}
			return false;
		}

		// frees every buffer; returns how many long strings they held
		std::size_t Clear()
		{
			std::lock_guard l{ lock_ };
			const auto n = entries_.size();
			entries_.clear();
			entries_.shrink_to_fit();
			return n;
		}

		std::size_t Size() const
		{
			std::lock_guard l{ lock_ };
			return entries_.size();
		}

		// 1.2.0: the long strings of the last load, in load order. text points into the pool's own buffer (len + 1 bytes,
		// filled and ended by the game's reader once the load is done) and stays valid until Clear.
		struct Info
		{
			std::uint32_t       index;
			std::uint32_t       length;
			const std::uint8_t* text;
		};

		std::vector<Info> Snapshot() const
		{
			std::lock_guard   l{ lock_ };
			std::vector<Info> out;
			out.reserve(entries_.size());
			for (const auto& e : entries_) {
				out.push_back({ e.index, e.length, e.text.get() });
			}
			return out;
		}

	private:
		struct Entry
		{
			std::unique_ptr<std::uint8_t[]> shadow;
			std::unique_ptr<std::uint8_t[]> text;
			std::uint32_t                   index = 0;
			std::uint32_t                   length = 0;
		};

		mutable std::mutex lock_;
		std::vector<Entry> entries_;
	};

	// the cave's body: rsi = the chunk list, rbp = the current chunk, bx = the length; returns the new rbp.
	// a_newChunk(list) is ID 104744. a_big is set when the string got a shadow chunk. a_index = the string's index in
	// the table, kept with its buffer.
	template <class NewChunk>
	std::uintptr_t Reserve(ShadowPool& a_pool, std::uintptr_t a_list, std::uintptr_t a_chunk, std::uint32_t a_len, NewChunk&& a_newChunk, bool& a_big,
		std::uint32_t a_index = 0)
	{
		a_big = false;
		const bool    shadow = a_pool.IsShadow(a_chunk);
		std::uint64_t cur = 0;
		std::uint64_t end = 0;
		if (!shadow && FitsChunk(a_len)) {
			std::memcpy(&cur, reinterpret_cast<const void*>(a_chunk + kCurOffset), sizeof(cur));
			std::memcpy(&end, reinterpret_cast<const void*>(a_chunk + kEndOffset), sizeof(end));
		}
		switch (Decide(a_len, cur, end, shadow)) {
		case Step::kKeep:
			return a_chunk;
		case Step::kFresh:
			return a_newChunk(a_list);
		case Step::kBig:
		default:
			{
				// a fresh vanilla chunk first, so the list and its count move exactly as the game would move them
				const auto fresh = a_newChunk(a_list);
				const auto big = a_pool.MakeBig(a_len, a_index);
				if (!big) {
					return fresh;  // out of memory: the game's own path
				}
				a_big = true;
				return big;
			}
		}
	}

	// ID 104661 +0x296 (AE 1.7.104 0x1414AA796 .. 0x1414AA7B7, 33 bytes):
	//   0f b7 cb              movzx ecx, bx
	//   48 ff c1              inc   rcx
	//   48 03 8d 00 10 00 00  add   rcx, [rbp+0x1000]
	//   48 3b 8d 08 10 00 00  cmp   rcx, [rbp+0x1008]
	//   76 0b                 jbe   +0x0b (the end of the site)
	//   48 8b ce              mov   rcx, rsi
	//   e8 xx xx xx xx        call  ID 104744
	//   48 8b e8              mov   rbp, rax
	inline constexpr std::size_t kSiteOffset = 0x296;
	inline constexpr std::size_t kSiteSize = 0x21;
	inline constexpr std::size_t kCallOffset = 0x19;  // the e8 inside the site
	inline constexpr std::array<std::uint8_t, kSiteSize> kSiteBytes{
		0x0F, 0xB7, 0xCB,
		0x48, 0xFF, 0xC1,
		0x48, 0x03, 0x8D, 0x00, 0x10, 0x00, 0x00,
		0x48, 0x3B, 0x8D, 0x08, 0x10, 0x00, 0x00,
		0x76, 0x0B,
		0x48, 0x8B, 0xCE,
		0xE8, 0x00, 0x00, 0x00, 0x00,
		0x48, 0x8B, 0xE8
	};

	// a_code = the site's bytes as found at a_site; true only when every byte but the call's rel32 is the expected one
	// and the rel32 lands on a_newChunk (ID 104744)
	inline bool MatchSite(const std::uint8_t* a_code, std::uintptr_t a_site, std::uintptr_t a_newChunk)
	{
		for (std::size_t i = 0; i < kSiteSize; ++i) {
			if (i > kCallOffset && i < kCallOffset + 5) {
				continue;
			}
			if (a_code[i] != kSiteBytes[i]) {
				return false;
			}
		}
		std::int32_t rel = 0;
		std::memcpy(&rel, a_code + kCallOffset + 1, sizeof(rel));
		return a_site + kCallOffset + 5 + static_cast<std::intptr_t>(rel) == a_newChunk;
	}

	// ---- SE 1.5.97 / VR 1.4.15 ----
	//
	// SE ID 97931 (1.5.97 0x141250FF0, 0x1D0 bytes) is AE 104661: the same loop over the same chunk list, read from the
	// real 1.5.97 exe. Registers differ (chunk rbx, length di, list r13, index esi), and SE's ID 98028 (= AE 104744)
	// returns the chunk without setting its cur/end: the caller does that inline after the call. The string itself is
	// read by ID 97939 (0x141251590): len bytes at cur, terminator at cur + len, cur += len + 1, no length check, so a
	// 4096+ string faults there (SkyrimSE.exe+12515D4 on 1.5.97). VR 1.4.15 has all three IDs at the same sizes.

	// what SE's caller does after ID 98028: cur = data, end = data + 0x1000 (AE's 104744 does it itself)
	inline std::uintptr_t InitChunk(std::uintptr_t a_chunk)
	{
		if (a_chunk) {
			const std::uintptr_t end = a_chunk + kChunkData;
			std::memcpy(reinterpret_cast<void*>(a_chunk + kCurOffset), &a_chunk, sizeof(a_chunk));
			std::memcpy(reinterpret_cast<void*>(a_chunk + kEndOffset), &end, sizeof(end));
		}
		return a_chunk;
	}

	inline constexpr std::size_t kSeFunctionSize = 0x1D0;

	// +0x000, the prologue: 5 pushes + sub rsp, 0x40, so rsp is 16-byte aligned inside the body (the cave's call)
	inline constexpr std::size_t                   kSePrologueOffset = 0x0;
	inline constexpr std::array<std::uint8_t, 0xC> kSePrologueBytes{
		0x40, 0x53,              // push rbx
		0x55,                    // push rbp
		0x57,                    // push rdi
		0x41, 0x56,              // push r14
		0x41, 0x57,              // push r15
		0x48, 0x83, 0xEC, 0x40   // sub  rsp, 0x40
	};

	// +0x107 .. +0x146 (1.5.97 0x1412510F7 .. 0x141251136, 63 bytes), the reserve step:
	//   0f b7 cf              movzx ecx, di
	//   48 ff c1              inc   rcx
	//   48 03 8b 00 10 00 00  add   rcx, [rbx+0x1000]
	//   48 3b 8b 08 10 00 00  cmp   rcx, [rbx+0x1008]
	//   76 29                 jbe   +0x29 (the end of the site)
	//   49 8b cd              mov   rcx, r13
	//   e8 xx xx xx xx        call  ID 98028
	//   48 89 44 24 20        mov   [rsp+0x20], rax (never read again)
	//   48 8b d8              mov   rbx, rax
	//   48 85 c0              test  rax, rax
	//   74 12                 je    +0x12 (xor ebx, ebx)
	//   48 05 00 10 00 00     add   rax, 0x1000
	//   48 89 83 08 10 00 00  mov   [rbx+0x1008], rax
	//   48 89 18              mov   [rax], rbx
	//   eb 02                 jmp   +0x02 (the end of the site)
	//   33 db                 xor   ebx, ebx
	inline constexpr std::size_t kSeSiteOffset = 0x107;
	inline constexpr std::size_t kSeSiteSize = 0x3F;
	inline constexpr std::size_t kSeCallOffset = 0x19;  // the e8 inside the site
	inline constexpr std::array<std::uint8_t, kSeSiteSize> kSeSiteBytes{
		0x0F, 0xB7, 0xCF,
		0x48, 0xFF, 0xC1,
		0x48, 0x03, 0x8B, 0x00, 0x10, 0x00, 0x00,
		0x48, 0x3B, 0x8B, 0x08, 0x10, 0x00, 0x00,
		0x76, 0x29,
		0x49, 0x8B, 0xCD,
		0xE8, 0x00, 0x00, 0x00, 0x00,
		0x48, 0x89, 0x44, 0x24, 0x20,
		0x48, 0x8B, 0xD8,
		0x48, 0x85, 0xC0,
		0x74, 0x12,
		0x48, 0x05, 0x00, 0x10, 0x00, 0x00,
		0x48, 0x89, 0x83, 0x08, 0x10, 0x00, 0x00,
		0x48, 0x89, 0x18,
		0xEB, 0x02,
		0x33, 0xDB
	};

	// +0x146 .. +0x161, right after the site: the chunk in rbx goes to the reader ID 97939 as its rcx
	//   44 8b ce              mov   r9d, esi
	//   49 8b d6              mov   rdx, r14
	//   49 c1 e1 04           shl   r9, 4
	//   48 8b cb              mov   rcx, rbx
	//   4d 03 4c 24 08        add   r9, [r12+8]
	//   44 0f b7 c7           movzx r8d, di
	//   e8 xx xx xx xx        call  ID 97939
	inline constexpr std::size_t kSeReadOffset = 0x146;
	inline constexpr std::size_t kSeReadCallOffset = 0x16;
	inline constexpr std::array<std::uint8_t, 0x1B> kSeReadBytes{
		0x44, 0x8B, 0xCE,
		0x49, 0x8B, 0xD6,
		0x49, 0xC1, 0xE1, 0x04,
		0x48, 0x8B, 0xCB,
		0x4D, 0x03, 0x4C, 0x24, 0x08,
		0x44, 0x0F, 0xB7, 0xC7,
		0xE8, 0x00, 0x00, 0x00, 0x00
	};

	// SE: the three Address Library IDs, in the order {loader, new chunk, reader}
	inline constexpr std::array<std::uint64_t, 3> kSeIDs{ 97931, 98028, 97939 };

	// VR 1.4.15: none of the three IDs is in the VR Address Library's shipped database.csv (only in its addrlib.csv
	// source table), and CommonLib ends the game on a missing ID. So VR uses fixed offsets from the image base (from
	// addrlib.csv: 0x1412ABA50, 0x1412B0070, 0x1412ABFF0), on 1.4.15.0 only (VR has one build). A wrong offset can
	// only mean "not applied" plus the dump: the byte check proves the function and both call targets.
	inline constexpr std::array<std::uint64_t, 3>  kVROffsets{ 0x12ABA50, 0x12B0070, 0x12ABFF0 };
	inline constexpr std::array<std::uint16_t, 4> kVRVersion{ 1, 4, 15, 0 };

	// 1.2.0, the report only (never the fix): the game's DebugNotification and SkyrimVM's singleton pointer
	// (CommonLib's RELOCATION_IDs; VR from the VR Address Library's database.csv rows 52050 and 514315)
	inline constexpr std::array<std::uint64_t, 2> kAEReportIDs{ 52933, 400475 };
	inline constexpr std::array<std::uint64_t, 2> kSeReportIDs{ 52050, 514315 };
	inline constexpr std::array<std::uint64_t, 2> kVRReportOffsets{ 0x908170, 0x1F889D8 };

	// the offsets of a_ids in an (id, offset) table such as REL::Offset2ID; 0 = not in the table. Reading such a table
	// never fails on a missing ID, REL::ID does.
	template <class Table, std::size_t N>
	std::array<std::uint64_t, N> FindIDs(const Table& a_table, const std::array<std::uint64_t, N>& a_ids)
	{
		std::array<std::uint64_t, N> found{};
		for (const auto& entry : a_table) {
			for (std::size_t i = 0; i < N; ++i) {
				if (entry.id == a_ids[i] && entry.offset != 0) {
					found[i] = entry.offset;
				}
			}
		}
		return found;
	}

	// a_code = ID 97931's bytes as found at a_func; each part is true only when every byte but the calls' rel32 is the
	// expected one and the rel32s land on ID 98028 / ID 97939
	struct SeMatch
	{
		bool prologue = false;
		bool site = false;
		bool read = false;

		constexpr bool All() const { return prologue && site && read; }
	};

	template <std::size_t N>
	bool MatchBlock(const std::uint8_t* a_code, const std::array<std::uint8_t, N>& a_bytes, std::uintptr_t a_at,
		std::size_t a_callOffset, std::uintptr_t a_callTarget)
	{
		for (std::size_t i = 0; i < N; ++i) {
			if (i > a_callOffset && i < a_callOffset + 5) {
				continue;
			}
			if (a_code[i] != a_bytes[i]) {
				return false;
			}
		}
		std::int32_t rel = 0;
		std::memcpy(&rel, a_code + a_callOffset + 1, sizeof(rel));
		return a_at + a_callOffset + 5 + static_cast<std::intptr_t>(rel) == a_callTarget;
	}

	// How many bytes another plugin's jump takes up at a_code; 0 for none. These are the jumps the hook libraries write.
	inline std::size_t JumpSize(const std::uint8_t* a_code)
	{
		if (a_code[0] == 0xE9) {  // jmp rel32
			return 5;
		}
		if (a_code[0] == 0xFF && a_code[1] == 0x25) {  // jmp [rip+x], or jmp [rip+0] with the address behind it
			return a_code[2] == 0 && a_code[3] == 0 && a_code[4] == 0 && a_code[5] == 0 ? 14 : 6;
		}
		if (a_code[0] == 0x48 && a_code[1] == 0xB8 && a_code[10] == 0xFF && a_code[11] == 0xE0) {  // mov rax, x; jmp rax
			return 12;
		}
		return 0;
	}

	// The prologue's bytes, or another plugin's hook over the first of them: the hook runs the bytes it covers and comes
	// back, so the frame is the same. What the jump (and its padding) leaves of the prologue must be the expected bytes;
	// the 12 and 14 byte jumps leave nothing, and then the reserve step and the reader call alone decide.
	inline bool MatchPrologue(const std::uint8_t* a_code)
	{
		const auto jump = JumpSize(a_code);
		auto       at = jump;
		while (jump && at < kSePrologueBytes.size() && (a_code[at] == 0x90 || a_code[at] == 0xCC)) {
			++at;
		}
		if (at >= kSePrologueBytes.size()) {
			return jump >= kSePrologueBytes.size();
		}
		return std::memcmp(a_code + at, kSePrologueBytes.data() + at, kSePrologueBytes.size() - at) == 0;
	}

	inline SeMatch MatchSe(const std::uint8_t* a_code, std::uintptr_t a_func, std::uintptr_t a_newChunk, std::uintptr_t a_read)
	{
		SeMatch m;
		m.prologue = MatchPrologue(a_code + kSePrologueOffset);
		m.site = MatchBlock(a_code + kSeSiteOffset, kSeSiteBytes, a_func + kSeSiteOffset, kSeCallOffset, a_newChunk);
		m.read = MatchBlock(a_code + kSeReadOffset, kSeReadBytes, a_func + kSeReadOffset, kSeReadCallOffset, a_read);
		return m;
	}

	// the dump lines of a code block: "+000: XX XX ...", 32 bytes a line
	inline std::vector<std::string> DumpLines(const std::uint8_t* a_code, std::size_t a_size)
	{
		static constexpr char kHex[] = "0123456789ABCDEF";
		std::vector<std::string> lines;
		for (std::size_t line = 0; line < a_size; line += 32) {
			std::string s;
			s += '+';
			s += kHex[(line >> 8) & 0xF];
			s += kHex[(line >> 4) & 0xF];
			s += kHex[line & 0xF];
			s += ':';
			for (std::size_t i = line; i < line + 32 && i < a_size; ++i) {
				s += ' ';
				s += kHex[a_code[i] >> 4];
				s += kHex[a_code[i] & 0xF];
			}
			lines.push_back(std::move(s));
		}
		return lines;
	}
}
