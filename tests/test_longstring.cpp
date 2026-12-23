// Papyrus Long String Fix - SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE and NOTICE)
// Offline unit test, no game:
//   test_longstring                          the reserve logic + a simulation of ID 104661's string loop
//   test_longstring <SkyrimSE.exe> <out.bin> also checks the real 1.7.104 site bytes (MatchSite) and writes the
//                                            patched site + the cave for disassembly (tests/disasm_site.py)
//   ... <se.bin> <out_se.bin>                also checks SE 1.5.97 ID 97931's real bytes (MatchSe, the VR re-encoding,
//                                            the dump) and writes its patched site + cave. se.bin is the function's
//                                            0x1D0 bytes, read offline from the 1.5.97 exe; it is not in this repo.
#include "Cave.h"
#include "LongString.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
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

		// SE's ID 98028: the same chunk, but cur/end are left to the caller (garbage here until InitChunk)
		std::uintptr_t NextRaw()
		{
			const auto data = Next();
			std::memset(reinterpret_cast<void*>(data + lsf::kCurOffset), 0xCD, 16);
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

	// ID 104661 from +0x22B to the loop end, with the patched site: returns false if anything went wrong.
	// a_se: SE's ID 97931 instead (+0x84 call 98028 + the inline cur/end init, then the plugin's NewChunk = 98028 +
	// InitChunk); rbp then stands for SE's rbx.
	bool RunLoad(const std::vector<std::string>& a_strings, lsf::ShadowPool& a_pool, std::uint32_t& a_bigCount, FakeList& a_list,
		bool a_se = false)
	{
		std::vector<Entry> entries(a_strings.size());
		auto               newChunk = [&](std::uintptr_t) { return a_se ? lsf::InitChunk(a_list.NextRaw()) : a_list.Next(); };
		std::uintptr_t     rbp = newChunk(0);  // +0x22B (SE +0x84): the first chunk, once before the loop
		a_bigCount = 0;
		for (std::size_t i = 0; i < a_strings.size(); ++i) {
			const auto len = static_cast<std::uint32_t>(a_strings[i].size());
			if (len == 0) {
				entries[i].text = "";  // +0x365: the empty-string path, rbp untouched
				continue;
			}
			// +0x296: the patched reserve step
			bool big = false;
			rbp = lsf::Reserve(a_pool, 0, rbp, len, newChunk, big, static_cast<std::uint32_t>(i));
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

			// 1.2.0: what the report reads after the load: each long string's table index, length and the text in its
			// buffer, in load order
			const auto snapshot = pool.Snapshot();
			bool       same = snapshot.size() == 10;
			std::size_t k = 0;
			for (std::size_t i = 0; same && i < s.size(); ++i) {
				if (lsf::FitsChunk(static_cast<std::uint32_t>(s[i].size()))) {
					continue;
				}
				const auto& info = snapshot[k++];
				same = info.index == i && info.length == s[i].size() &&
				       std::string(reinterpret_cast<const char*>(info.text)) == s[i];
			}
			Check(same && k == 10, "Snapshot: index, length and text of every long string, in load order");
		}
		Check(pool.Clear() == 10 && pool.Size() == 0, "Clear frees every buffer (kPreLoadGame / kNewGame)");
	}

	// SE/VR: ID 98028 hands back chunks without cur/end; NewChunk's InitChunk must give the loop what 97931's own
	// init gives it, for vanilla and long strings alike
	void TestSeLoads()
	{
		lsf::ShadowPool pool;
		std::uint32_t   big = 0;
		{
			FakeList                 list;
			std::vector<std::string> s;
			for (std::uint32_t i = 0; i < 3000; ++i) {
				s.push_back(Text(i % 300 == 0 ? 0 : (i * 37) % 4096, i));
			}
			Check(RunLoad(s, pool, big, list, true) && big == 0 && pool.Size() == 0, "SE: clean table loads, no shadow");
		}
		{
			FakeList                 list;
			std::vector<std::string> s;
			for (std::uint32_t len : { 30u, 4096u, 12u, 7804u, 5075u, 0u, 4095u, 65535u, 1u }) {
				s.push_back(Text(len, len));
			}
			Check(RunLoad(s, pool, big, list, true) && big == 4 && pool.Size() == 4, "SE: table with long strings loads, every text intact");
		}
		Check(lsf::InitChunk(0) == 0, "SE: InitChunk leaves a failed allocation (0) as the game does");
		pool.Clear();
	}

	// the SE ID lookup (REL::Offset2ID's shape: {id, offset} pairs) and the VR offsets
	void TestLookup()
	{
		struct Pair
		{
			std::uint64_t id;
			std::uint64_t offset;
		};
		const std::vector<Pair> table{ { 97930, 0x1250FD0 }, { 97931, 0x1250FF0 }, { 97939, 0x1251590 }, { 98028, 0x12556D0 } };
		const auto              found = lsf::FindIDs(table, lsf::kSeIDs);
		Check(found[0] == 0x1250FF0 && found[1] == 0x12556D0 && found[2] == 0x1251590, "SE: FindIDs finds 97931 / 98028 / 97939");
		const std::vector<Pair> partial{ { 97931, 0x1250FF0 }, { 97939, 0x1251590 } };
		Check(lsf::FindIDs(partial, lsf::kSeIDs)[1] == 0, "SE: a missing ID is 0, not a crash");
		Check(lsf::kVRReportOffsets[0] == 0x140908170 - 0x140000000 && lsf::kVRReportOffsets[1] == 0x141F889D8 - 0x140000000 &&
				  lsf::kSeReportIDs[0] == 52050 && lsf::kSeReportIDs[1] == 514315 && lsf::kAEReportIDs[0] == 52933 && lsf::kAEReportIDs[1] == 400475,
			"1.2.0 report: DebugNotification + SkyrimVM singleton, AE / SE IDs and VR offsets (database.csv rows 52050, 514315)");
		Check(lsf::kVROffsets[0] == 0x1412ABA50 - 0x140000000 && lsf::kVROffsets[1] == 0x1412B0070 - 0x140000000 &&
				  lsf::kVROffsets[2] == 0x1412ABFF0 - 0x140000000,
			"VR: offsets == addrlib.csv's VR addresses of 97931 / 98028 / 97939");
	}

	bool ReadFile(const char* a_path, std::vector<std::uint8_t>& a_out)
	{
		std::ifstream f(a_path, std::ios::binary);
		if (!f) {
			return false;
		}
		a_out.assign(std::istreambuf_iterator<char>(f), {});
		return true;
	}

	void SetRel32(std::vector<std::uint8_t>& a_code, std::size_t a_call, std::uint64_t a_func, std::uint64_t a_target)
	{
		const auto rel = static_cast<std::int32_t>(a_target - (a_func + a_call + 5));
		std::memcpy(a_code.data() + a_call + 1, &rel, 4);
	}

	// SE 1.5.97: ID 97931 = 0x141250FF0, ID 98028 = 0x1412556D0, ID 97939 = 0x141251590 (Address Library
	// offsets-1-5-97-0); VR 1.4.15: 0x1412ABA50, 0x1412B0070, 0x1412ABFF0 (VR Address Library addrlib.csv)
	void TestSe(const char* a_bin, const char* a_out)
	{
		constexpr std::uint64_t kFunc = 0x141250FF0, kNew = 0x1412556D0, kRead = 0x141251590;
		constexpr std::uint64_t kVrFunc = 0x1412ABA50, kVrNew = 0x1412B0070, kVrRead = 0x1412ABFF0;

		std::vector<std::uint8_t> code;
		if (!ReadFile(a_bin, code) || code.size() != lsf::kSeFunctionSize) {
			Check(false, "read SE ID 97931's 0x1D0 bytes");
			return;
		}
		Check(lsf::MatchSe(code.data(), kFunc, kNew, kRead).All(), "SE 1.5.97 ID 97931 matches (prologue, reserve step + call 98028, reader call 97939)");
		Check(!lsf::MatchSe(code.data(), kFunc, kNew + 0x10, kRead).site, "SE: a wrong new-chunk call target is refused");
		Check(!lsf::MatchSe(code.data(), kFunc, kNew, kRead + 0x10).read, "SE: a wrong reader call target is refused");
		auto bad = code;
		bad[lsf::kSePrologueOffset + 0xB] = 0x50;  // sub rsp, 0x50: a different frame
		Check(!lsf::MatchSe(bad.data(), kFunc, kNew, kRead).prologue, "SE: a different frame is refused");

		// another plugin's hook at the start of the function: its jump covers the first bytes, the rest is still ours
		const auto hooked = [&](const std::vector<std::uint8_t>& a_jump) {
			auto h = code;
			std::copy(a_jump.begin(), a_jump.end(), h.begin());
			return h;
		};
		Check(lsf::MatchSe(hooked({ 0xE9, 1, 2, 3, 4 }).data(), kFunc, kNew, kRead).All(), "SE: a hook at the start (jmp rel32) is accepted");
		Check(lsf::MatchSe(hooked({ 0xE9, 1, 2, 3, 4, 0xCC }).data(), kFunc, kNew, kRead).All(), "SE: the same with a padding byte is accepted");
		Check(lsf::MatchSe(hooked({ 0xFF, 0x25, 1, 2, 3, 4 }).data(), kFunc, kNew, kRead).All(), "SE: a hook with jmp [rip+x] is accepted");
		Check(lsf::MatchSe(hooked({ 0xFF, 0x25, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8 }).data(), kFunc, kNew, kRead).All(),
			"SE: a hook with jmp [rip+0] and its address is accepted");
		Check(lsf::MatchSe(hooked({ 0x48, 0xB8, 1, 2, 3, 4, 5, 6, 7, 8, 0xFF, 0xE0 }).data(), kFunc, kNew, kRead).All(),
			"SE: a hook with mov rax, x; jmp rax is accepted");
		bad = hooked({ 0xE9, 1, 2, 3, 4 });
		bad[lsf::kSePrologueOffset + 0xB] = 0x50;
		Check(!lsf::MatchSe(bad.data(), kFunc, kNew, kRead).prologue, "SE: a hook in front of a different frame is refused");
		Check(!lsf::MatchSe(hooked({ 0xE9, 1, 2, 3, 4, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90 }).data(), kFunc, kNew, kRead).prologue,
			"SE: a short jump with nothing left to compare is refused");
		bad = hooked({ 0xE9, 1, 2, 3, 4 });
		bad[lsf::kSeSiteOffset] = 0xE9;
		Check(!lsf::MatchSe(bad.data(), kFunc, kNew, kRead).All(), "SE: a hook at the start does not excuse a changed site");

		bad = code;
		bad[lsf::kSeSiteOffset + 0x15] = 0x2A;  // the jbe's distance
		Check(!lsf::MatchSe(bad.data(), kFunc, kNew, kRead).site, "SE: a changed site byte is refused");
		bad = code;
		bad[lsf::kSeSiteOffset + lsf::kSeSiteSize - 1] = 0xC0;  // xor ebx, eax
		Check(!lsf::MatchSe(bad.data(), kFunc, kNew, kRead).site, "SE: a changed last site byte is refused");
		bad = code;
		bad[lsf::kSeReadOffset + 0xC] = 0xCE;  // mov rcx, rsi instead of rbx
		Check(!lsf::MatchSe(bad.data(), kFunc, kNew, kRead).read, "SE: a reader that takes another chunk register is refused");

		// VR: the same function at VR's addresses only moves the two calls' rel32s
		auto vr = code;
		SetRel32(vr, lsf::kSeSiteOffset + lsf::kSeCallOffset, kVrFunc, kVrNew);
		SetRel32(vr, lsf::kSeReadOffset + lsf::kSeReadCallOffset, kVrFunc, kVrRead);
		Check(lsf::MatchSe(vr.data(), kVrFunc, kVrNew, kVrRead).All(), "VR 1.4.15: SE's code at VR's addresses matches");
		Check(!lsf::MatchSe(code.data(), kVrFunc, kVrNew, kVrRead).All(), "VR: SE's rel32s at VR's addresses are refused");

		// the dump a player would send: 15 lines of 32 bytes (the last 16), "+XXX: XX XX ..."
		const auto lines = lsf::DumpLines(code.data(), code.size());
		Check(lines.size() == 15 && lines[0].rfind("+000: 40 53 55 57 41 56 41 57 48 83 EC 40 41 8B D8 4C", 0) == 0 &&
				  lines[0].size() == 5 + 32 * 3 && lines[14].rfind("+1C0: CC", 0) == 0 && lines[14].size() == 5 + 16 * 3,
			"dump: 15 lines, 32 bytes a line, offsets in hex");
		std::vector<std::uint8_t> back;
		for (const auto& l : lines) {
			for (std::size_t i = 6; i + 1 < l.size(); i += 3) {
				back.push_back(static_cast<std::uint8_t>(std::stoul(l.substr(i, 2), nullptr, 16)));
			}
		}
		Check(back == code, "dump: reads back to the exact bytes");

		// the patch as Install writes it for SE, with a cave placed where SKSE's trampoline could put it
		const std::uint64_t site = kFunc + lsf::kSeSiteOffset;
		const std::uint64_t cave = site + 0x7FF00000;
		lsf::Cave           c(0x7FFA12345670, site + lsf::kSeSiteSize, lsf::Layout::kSE);
		Check(site + lsf::kSeSiteSize == kFunc + lsf::kSeReadOffset, "SE: the cave goes back to +0x146, the reader call setup");
		std::vector<std::uint8_t> patch(lsf::kSeSiteSize, 0xCC);
		patch[0] = 0xE9;
		const auto rel = static_cast<std::int32_t>(cave - (site + 5));
		std::memcpy(patch.data() + 1, &rel, 4);

		std::ofstream       o(a_out, std::ios::binary);
		const std::uint32_t n = static_cast<std::uint32_t>(lsf::kSeSiteSize);
		const std::uint32_t m = static_cast<std::uint32_t>(c.getSize());
		o.write(reinterpret_cast<const char*>(&site), 8);
		o.write(reinterpret_cast<const char*>(&cave), 8);
		o.write(reinterpret_cast<const char*>(&n), 4);
		o.write(reinterpret_cast<const char*>(code.data() + lsf::kSeSiteOffset), n);
		o.write(reinterpret_cast<const char*>(patch.data()), n);
		o.write(reinterpret_cast<const char*>(&m), 4);
		o.write(reinterpret_cast<const char*>(c.getCode()), m);
		Check(static_cast<bool>(o), "wrote the SE site + cave dump");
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
	TestSeLoads();
	TestLookup();
	{
		// the default cave is AE's, byte for byte (1.0.0's)
		lsf::Cave a(0x7FFA12345670, 0x1414AA7B7);
		lsf::Cave b(0x7FFA12345670, 0x1414AA7B7, lsf::Layout::kAE);
		Check(a.getSize() == b.getSize() && std::memcmp(a.getCode(), b.getCode(), a.getSize()) == 0, "AE cave == default cave");
	}
	if (argc >= 3) {
		TestExe(argv[1], argv[2]);
	}
	if (argc >= 5) {
		TestSe(argv[3], argv[4]);
	}
	std::printf("%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
