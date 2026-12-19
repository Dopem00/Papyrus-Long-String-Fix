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
		// a shadow chunk whose cur/end frame a buffer of a_len + 1 bytes; 0 when out of memory
		std::uintptr_t MakeBig(std::uint32_t a_len)
		{
			const std::size_t size = static_cast<std::size_t>(a_len) + 1;
			Entry e;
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

	private:
		struct Entry
		{
			std::unique_ptr<std::uint8_t[]> shadow;
			std::unique_ptr<std::uint8_t[]> text;
		};

		mutable std::mutex lock_;
		std::vector<Entry> entries_;
	};

	// the cave's body: rsi = the chunk list, rbp = the current chunk, bx = the length; returns the new rbp.
	// a_newChunk(list) is ID 104744. a_big is set when the string got a shadow chunk.
	template <class NewChunk>
	std::uintptr_t Reserve(ShadowPool& a_pool, std::uintptr_t a_list, std::uintptr_t a_chunk, std::uint32_t a_len, NewChunk&& a_newChunk, bool& a_big)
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
				const auto big = a_pool.MakeBig(a_len);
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
}
