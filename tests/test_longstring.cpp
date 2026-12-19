// Papyrus Long String Fix - SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE and NOTICE)
// Offline unit test, no game:
//   test_longstring                          the reserve logic + a simulation of ID 104661's string loop
//   test_longstring <SkyrimSE.exe> <out.bin> also checks the real 1.7.104 site bytes (MatchSite) and writes the
//                                            patched site + the cave for disassembly (tests/disasm_site.py)
#include "Cave.h"
#include "LongString.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace
{
	int g_fail = 0;
	int g_pass = 0;

	void Check(bool a_ok, const char* a_what)
	{
		if (a_ok) {
			++g_pass;
		} else {
			++g_fail;
			std::printf("FAIL: %s\n", a_what);
		}
	}

	// ID 104744 as disassembled (dis_14ae8d0.txt), list fields: +0x10 tail link, +0x18 last chunk, +0x28 slot,
	// +0x30 first, +0x38 count. The simulation keeps the parts the reader depends on: every call returns a chunk of its
	// own list with cur = data, end = data + 0x1000, and the list only ever holds chunks it allocated itself.
	struct FakeList
	{
		std::vector<std::uint8_t*> chunks;
		std::uint32_t              count = 0;

		std::uintptr_t Next()
		{
			auto* c = static_cast<std::uint8_t*>(std::calloc(1, lsf::kChunkSize + 64));  // +64 = guard
			std::memset(c + lsf::kChunkSize, 0xAB, 64);
			const auto data = reinterpret_cast<std::uintptr_t>(c);
			const auto end = data + lsf::kChunkData;
			std::memcpy(c + lsf::kCurOffset, &data, 8);
			std::memcpy(c + lsf::kEndOffset, &end, 8);
			chunks.push_back(c);
			++count;
			return data;
		}

		bool Owns(std::uintptr_t a_chunk) const
		{
			for (auto* c : chunks) {
				if (reinterpret_cast<std::uintptr_t>(c) == a_chunk) {
					return true;
				}
			}
			return false;
		}

		bool GuardsIntact() const
		{
			for (auto* c : chunks) {
				for (int i = 0; i < 64; ++i) {
					if (c[lsf::kChunkSize + i] != 0xAB) {
						return false;
					}
				}
				// cur must still point inside [data, end]
				std::uintptr_t cur = 0, end = 0;
				std::memcpy(&cur, c + lsf::kCurOffset, 8);
				std::memcpy(&end, c + lsf::kEndOffset, 8);
				const auto data = reinterpret_cast<std::uintptr_t>(c);
				if (end != data + lsf::kChunkData || cur < data || cur > end) {
					return false;
				}
			}
			return true;
		}

		~FakeList()
		{
			for (auto* c : chunks) {
				std::free(c);
			}
		}
	};

	struct Entry
	{
		const char* text = nullptr;
	};

	// ID 104661 from +0x22B to the loop end, with the patched site: returns false if anything went wrong
	bool RunLoad(const std::vector<std::string>& a_strings, lsf::ShadowPool& a_pool, std::uint32_t& a_bigCount, FakeList& a_list)
	{
		std::vector<Entry> entries(a_strings.size());
		auto               newChunk = [&](std::uintptr_t) { return a_list.Next(); };
		std::uintptr_t     rbp = a_list.Next();  // +0x22B: call 104744 once before the loop
		a_bigCount = 0;
		for (std::size_t i = 0; i < a_strings.size(); ++i) {
			const auto len = static_cast<std::uint32_t>(a_strings[i].size());
			if (len == 0) {
				entries[i].text = "";  // +0x365: the empty-string path, rbp untouched
				continue;
			}
			// +0x296: the patched reserve step
			bool big = false;
			rbp = lsf::Reserve(a_pool, 0, rbp, len, newChunk, big);
			a_bigCount += big;
			if (!a_list.Owns(rbp) && !a_pool.IsShadow(rbp)) {
				std::printf("rbp is neither a list chunk nor a shadow at string %zu\n", i);
				return false;
			}
			// +0x2C9..+0x311: read len bytes at cur, end them, store the entry, advance cur by len + 1
			std::uintptr_t cur = 0, end = 0;
			std::memcpy(&cur, reinterpret_cast<void*>(rbp + lsf::kCurOffset), 8);
			std::memcpy(&end, reinterpret_cast<void*>(rbp + lsf::kEndOffset), 8);
			if (cur + len + 1 > end) {
				std::printf("string %zu (len %u) does not fit its room: would overrun\n", i, len);
				return false;
			}
			std::memcpy(reinterpret_cast<void*>(cur), a_strings[i].data(), len);
			reinterpret_cast<char*>(cur)[len] = 0;
			entries[i].text = reinterpret_cast<const char*>(cur);
			cur += len + 1;
			std::memcpy(reinterpret_cast<void*>(rbp + lsf::kCurOffset), &cur, 8);
		}
		if (!a_list.GuardsIntact()) {
			std::printf("a vanilla chunk was overrun\n");
			return false;
		}
		for (std::size_t i = 0; i < a_strings.size(); ++i) {
			if (a_strings[i] != entries[i].text) {
				std::printf("string %zu read back wrong\n", i);
				return false;
			}
		}
		return true;
	}

	std::string Text(std::size_t a_len, std::uint32_t a_seed)
	{
		std::string s(a_len, ' ');
		for (std::size_t i = 0; i < a_len; ++i) {
			s[i] = static_cast<char>('a' + (i * 7 + a_seed) % 26);
		}
		return s;
	}

	void TestDecide()
	{
		// the vanilla expression, as the site computes it
		auto vanillaKeep = [](std::uint32_t len, std::uint64_t cur, std::uint64_t end) { return len + 1 + cur <= end; };
		std::mt19937_64 rng(1218);
		std::size_t     same = 0, total = 0;
		for (int i = 0; i < 2000000; ++i) {
			const std::uint32_t len = 1 + static_cast<std::uint32_t>(rng() % 4095);  // 1..4095: the vanilla range
			const std::uint64_t data = 0x7FF000000000ull + (rng() % 0x100000) * 0x10;
			const std::uint64_t cur = data + rng() % (lsf::kChunkData + 1);
			const std::uint64_t end = data + lsf::kChunkData;
			const auto          step = lsf::Decide(len, cur, end, false);
			const bool          keep = vanillaKeep(len, cur, end);
			same += (keep ? step == lsf::Step::kKeep : step == lsf::Step::kFresh);
			++total;
		}
		Check(same == total, "Decide == vanilla for every len 1..4095 (2M random cur positions)");

		// every boundary: len + 1 <= 0x1000 stays vanilla, len + 1 > 0x1000 goes big
		Check(lsf::FitsChunk(4095) && !lsf::FitsChunk(4096), "FitsChunk boundary 4095 / 4096");
		Check(lsf::Decide(4095, 0x1000, 0x2000, false) == lsf::Step::kKeep, "4095 fits a fresh chunk exactly");
		Check(lsf::Decide(4095, 0x1001, 0x2000, false) == lsf::Step::kFresh, "4095 one byte short -> fresh");
		Check(lsf::Decide(4096, 0x1000, 0x2000, false) == lsf::Step::kBig, "4096 -> big");
		Check(lsf::Decide(65535, 0, 0, false) == lsf::Step::kBig, "65535 -> big");
		Check(lsf::Decide(1, 0, 0, true) == lsf::Step::kFresh, "after a shadow: short string -> fresh");
		Check(lsf::Decide(4095, 0, 0, true) == lsf::Step::kFresh, "after a shadow: 4095 -> fresh");
		Check(lsf::Decide(5075, 0, 0, true) == lsf::Step::kBig, "after a shadow: long -> big");
		for (std::uint32_t len = 1; len <= 65535; ++len) {
			const bool big = lsf::Decide(len, 0x1000, 0x2000, false) == lsf::Step::kBig;
			if (big != (len >= 4096)) {
				Check(false, "big exactly for len >= 4096");
				return;
			}
		}
		Check(true, "big exactly for len >= 4096 (all 65535 lengths)");
	}

	void TestLoads()
	{
		lsf::ShadowPool pool;
		std::uint32_t   big = 0;

		{
			// a clean table: only vanilla steps, no shadows, and the same chunk count the game would use
			FakeList                 list;
			std::vector<std::string> s;
			for (std::uint32_t i = 0; i < 3000; ++i) {
				s.push_back(Text(i % 300 == 0 ? 0 : (i * 37) % 4096, i));
			}
			s.push_back(Text(4095, 1));
			s.push_back(Text(4095, 2));
			Check(RunLoad(s, pool, big, list), "clean table loads");
			Check(big == 0 && pool.Size() == 0, "clean table: 0 long strings, no shadow");
			// vanilla chunk count for the same table
			std::uint32_t chunks = 1;
			std::uint64_t used = 0;
			for (const auto& x : s) {
				if (x.empty()) {
					continue;
				}
				if (used + x.size() + 1 > lsf::kChunkData) {
					++chunks;
					used = 0;
				}
				used += x.size() + 1;
			}
			Check(list.count == chunks, "clean table: chunk count == vanilla");
		}
		{
			// the 18 Dec 09:08 Autosave1 shape: 6 long strings of 4115-7804 among short ones, plus 8192 and 65535
			FakeList                 list;
			std::vector<std::string> s;
			const std::uint32_t      longs[] = { 4115, 4461, 5075, 6000, 7804, 8192, 65535, 4096 };
			std::uint32_t            seed = 0;
			for (auto len : longs) {
				for (int k = 0; k < 20; ++k) {
					s.push_back(Text(5 + (seed * 13) % 200, seed));
					++seed;
				}
				s.push_back(Text(len, seed++));
			}
			s.push_back(Text(5075, 1));  // two long strings in a row
			s.push_back(Text(4400, 2));
			s.push_back(std::string());  // an empty one right after a long one
			s.push_back(Text(10, 3));
			s.push_back(Text(4095, 4));
			Check(RunLoad(s, pool, big, list), "table with long strings loads, every text intact");
			Check(big == 10 && pool.Size() == 10, "10 long strings -> 10 shadows");
			Check(!list.Owns(0), "list sanity");
			for (auto* c : list.chunks) {
				if (pool.IsShadow(reinterpret_cast<std::uintptr_t>(c))) {
					Check(false, "a shadow got into the chunk list");
				}
			}
			Check(true, "no shadow in the chunk list");
		}
		Check(pool.Clear() == 10 && pool.Size() == 0, "Clear frees every buffer (kPreLoadGame / kNewGame)");
	}

	bool ReadExeSite(const char* a_exe, std::uint64_t a_rva, std::size_t a_size, std::vector<std::uint8_t>& a_out)
	{
		std::ifstream f(a_exe, std::ios::binary);
		if (!f) {
			return false;
		}
		std::vector<std::uint8_t> h(0x1000);
		f.read(reinterpret_cast<char*>(h.data()), h.size());
		std::uint32_t pe = 0;
		std::memcpy(&pe, &h[0x3C], 4);
		std::uint16_t nsec = 0, optSize = 0;
		std::memcpy(&nsec, &h[pe + 6], 2);
		std::memcpy(&optSize, &h[pe + 20], 2);
		const std::size_t sec = pe + 24 + optSize;
		for (std::uint16_t i = 0; i < nsec; ++i) {
			const auto*   s = &h[sec + i * 40];
			std::uint32_t vsize = 0, va = 0, rawPtr = 0;
			std::memcpy(&vsize, s + 8, 4);
			std::memcpy(&va, s + 12, 4);
			std::memcpy(&rawPtr, s + 20, 4);
			if (a_rva >= va && a_rva + a_size <= va + vsize) {
				a_out.resize(a_size);
				f.seekg(rawPtr + (a_rva - va));
				f.read(reinterpret_cast<char*>(a_out.data()), a_size);
				return static_cast<bool>(f);
			}
		}
		return false;
	}

	// 1.7.104: ID 104661 = RVA 0x14AA500, ID 104744 = RVA 0x14AE8D0 (Address Library versionlib-1-7-104-0.bin)
	void TestExe(const char* a_exe, const char* a_out)
	{
		constexpr std::uint64_t kBase = 0x140000000;
		constexpr std::uint64_t kFunc = 0x14AA500;
		constexpr std::uint64_t kNew = 0x14AE8D0;
		const std::uint64_t     site = kBase + kFunc + lsf::kSiteOffset;

		std::vector<std::uint8_t> code;
		if (!ReadExeSite(a_exe, kFunc + lsf::kSiteOffset, lsf::kSiteSize, code)) {
			Check(false, "read the site from SkyrimSE.exe");
			return;
		}
		Check(lsf::MatchSite(code.data(), site, kBase + kNew), "1.7.104 site matches (bytes + call target ID 104744)");
		Check(!lsf::MatchSite(code.data(), site, kBase + kNew + 1), "a wrong call target is refused");
		auto bad = code;
		bad[3] ^= 1;
		Check(!lsf::MatchSite(bad.data(), site, kBase + kNew), "a changed byte is refused");
		bad = code;
		bad[0x1F] = 0x90;
		Check(!lsf::MatchSite(bad.data(), site, kBase + kNew), "a changed last byte is refused");

		// the patch as Install writes it, with a cave placed where SKSE's trampoline could put it
		const std::uint64_t cave = site + 0x7FF00000;
		lsf::Cave           c(0x7FFA12345670, site + lsf::kSiteSize);
		std::vector<std::uint8_t> patch(lsf::kSiteSize, 0xCC);
		patch[0] = 0xE9;
		const auto rel = static_cast<std::int32_t>(cave - (site + 5));
		std::memcpy(patch.data() + 1, &rel, 4);

		// out.bin: u64 site, u64 cave, u32 n, original[n], patch[n], u32 m, cave[m]
		std::ofstream o(a_out, std::ios::binary);
		const std::uint32_t n = static_cast<std::uint32_t>(lsf::kSiteSize);
		const std::uint32_t m = static_cast<std::uint32_t>(c.getSize());
		o.write(reinterpret_cast<const char*>(&site), 8);
		o.write(reinterpret_cast<const char*>(&cave), 8);
		o.write(reinterpret_cast<const char*>(&n), 4);
		o.write(reinterpret_cast<const char*>(code.data()), n);
		o.write(reinterpret_cast<const char*>(patch.data()), n);
		o.write(reinterpret_cast<const char*>(&m), 4);
		o.write(reinterpret_cast<const char*>(c.getCode()), m);
		Check(static_cast<bool>(o), "wrote the site + cave dump");
	}
}

int main(int argc, char** argv)
{
	TestDecide();
	TestLoads();
	if (argc >= 3) {
		TestExe(argv[1], argv[2]);
	}
	std::printf("%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
