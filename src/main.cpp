// Papyrus Long String Fix - SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE and NOTICE)
#include "PCH.h"

#include "Cave.h"
#include "LongString.h"

// Papyrus Long String Fix.
//
// The Papyrus string table of a save is read by Address Library ID 104661 (AE 1.7.104 0x1414AA500). Per string it
// reads a u16 length into bx and reserves len + 1 bytes in a string chunk (rbp). A chunk is ID 104744's
// alloc(0x1018): 0x1000 data bytes, cur at +0x1000, end at +0x1008. A string of 4096+ characters cannot fit even a
// fresh chunk: the read overwrites the chunk's own cur/end with text and the terminator store at +0x2ED faults
// (CTD at SkyrimSE+14AA7ED). The writer (ID 104679) allows lengths up to 65535, so any Papyrus string of 4096+
// characters live in the VM at save time makes that save unloadable.
//
// The fix: the reserve step at 104661+0x296 (33 bytes, checked byte for byte before patching) jumps to a cave that
// calls Reserve. A string with len + 1 <= 0x1000 gets exactly the game's own step (keep the chunk if it fits, else
// ID 104744). A longer one gets a fresh vanilla chunk (so the list and its count move as the game moves them), then a
// shadow chunk whose cur/end frame a heap buffer of len + 1 bytes. The reader reads into that buffer, ends it, stores
// it in the entry, makes the BSFixedString and advances the shadow's cur. The next string sees rbp = the shadow and
// always takes a fresh vanilla chunk, so nothing else ever lands in a shadow or its buffer.
//
// ID 104744 is called once before the loop (104661+0x22B) and inside the loop only from the patched site. It only
// hands out chunks of its own list (a new alloc, its free list or its +0x28 slot) and never reads rbp, so it can not
// return a shadow; the loop's rbp is a shadow only between the patched site and the next string's reserve step.
// After the loop rbp is popped, not read.
//
// The buffers stay owned here until the next kPreLoadGame / kNewGame; the table's raw entry pointers are only read
// while the table lives (it is unloaded at the end of LoadGame).

namespace
{
	constexpr auto kName = "PapyrusLongStringFix"sv;

	constexpr std::uint64_t kReadTableID = 104661;  // ReadableStringTable load (AE)
	constexpr std::uint64_t kNewChunkID = 104744;   // the string chunk list's next chunk (AE)

	lsf::ShadowPool            g_pool;
	std::atomic<std::uint32_t> g_fixed{ 0 };
	std::uintptr_t             g_newChunk{ 0 };
	bool                       g_applied{ false };

	void SetupLog()
	{
		const auto path = SKSE::log::log_directory();
		if (!path) {
			return;
		}
		auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>((*path / std::format("{}.log", kName)).string(), true);
		auto log = std::make_shared<spdlog::logger>(std::string(kName), std::move(sink));
		log->set_level(spdlog::level::info);
		log->flush_on(spdlog::level::info);
		spdlog::set_default_logger(std::move(log));
		spdlog::set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] %v");
	}

	std::uintptr_t NewChunk(std::uintptr_t a_list)
	{
		using func_t = std::uintptr_t (*)(std::uintptr_t);
		return reinterpret_cast<func_t>(g_newChunk)(a_list);
	}

	// called from the cave: rcx = chunk list (rsi), rdx = current chunk (rbp), r8d = length (bx), r9d = string index (r12d)
	std::uintptr_t Reserve(std::uintptr_t a_list, std::uintptr_t a_chunk, std::uint32_t a_len, std::uint32_t a_index)
	{
		bool       big = false;
		const auto chunk = lsf::Reserve(g_pool, a_list, a_chunk, a_len, NewChunk, big);
		if (big) {
			g_fixed.fetch_add(1, std::memory_order_relaxed);
			logger::info("long string loaded: index {}, length {} (vanilla limit 4095)", a_index, a_len);
		} else if (!lsf::FitsChunk(a_len)) {
			logger::error("long string: index {}, length {}: out of memory for its buffer, left to the game", a_index, a_len);
		}
		return chunk;
	}

	void LogSite(std::uintptr_t a_site)
	{
		const auto  code = reinterpret_cast<const std::uint8_t*>(a_site);
		std::string hex;
		for (std::size_t i = 0; i < lsf::kSiteSize; ++i) {
			hex += std::format("{:02X} ", code[i]);
		}
		hex.pop_back();
		logger::warn("  found: {}", hex);
	}

	void Install()
	{
		const auto ver = REL::Module::get().version();
		logger::info("Skyrim {}", ver.string("."sv));

		if (!REL::Module::IsAE()) {
			logger::warn("not applied: {} runtime; the IDs are checked on AE (1.6.x / 1.7.x) only, nothing patched",
				REL::Module::IsVR() ? "VR"sv : "SE"sv);
			return;
		}

		const auto func = REL::ID(kReadTableID).address();
		g_newChunk = REL::ID(kNewChunkID).address();
		const auto site = func + lsf::kSiteOffset;
		const auto back = site + lsf::kSiteSize;

		if (!lsf::MatchSite(reinterpret_cast<const std::uint8_t*>(site), site, g_newChunk)) {
			logger::warn("not applied (bytes differ): ID {} +0x{:X} is not the expected reserve step with call ID {}; nothing patched",
				kReadTableID, lsf::kSiteOffset, kNewChunkID);
			LogSite(site);
			return;
		}

		lsf::Cave code(reinterpret_cast<std::uintptr_t>(&Reserve), back);
		code.ready();
		// the SKSE trampoline is executable memory within rel32 reach of the game
		auto&      trampoline = SKSE::GetTrampoline();
		const auto cave = reinterpret_cast<std::uintptr_t>(trampoline.allocate(code.getSize()));
		std::memcpy(reinterpret_cast<void*>(cave), code.getCode(), code.getSize());
		FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(cave), code.getSize());
		const auto rel = static_cast<std::int64_t>(cave) - static_cast<std::int64_t>(site + 5);
		if (rel < INT32_MIN || rel > INT32_MAX) {
			logger::warn("not applied: no code memory within jump reach of the game (cave at 0x{:X}), nothing patched", cave);
			return;
		}

		// jmp cave, then int3 up to the end of the site (never run: the cave jumps back past it)
		std::array<std::uint8_t, lsf::kSiteSize> patch{};
		patch.fill(0xCC);
		patch[0] = 0xE9;
		const auto rel32 = static_cast<std::int32_t>(rel);
		std::memcpy(patch.data() + 1, &rel32, sizeof(rel32));
		std::array<std::uint8_t, lsf::kSiteSize> expected{};
		std::memcpy(expected.data(), reinterpret_cast<const void*>(site), expected.size());
		if (!REL::safe_write(site, patch.data(), patch.size(), expected)) {
			logger::warn("not applied: the write check at 0x{:X} failed, nothing patched", site);
			return;
		}

		g_applied = true;
		logger::info("applied: ID {} +0x{:X} (0x{:X}), cave at 0x{:X}, back to +0x{:X}; strings of 4096+ characters load from a heap buffer",
			kReadTableID, lsf::kSiteOffset, site - REL::Module::get().base() + 0x140000000, cave, lsf::kSiteOffset + lsf::kSiteSize);
	}

	void OnMessage(SKSE::MessagingInterface::Message* a_msg)
	{
		switch (a_msg->type) {
		case SKSE::MessagingInterface::kPreLoadGame:
		case SKSE::MessagingInterface::kNewGame:
			{
				const auto freed = g_pool.Clear();
				if (freed) {
					logger::info("freed {} long string buffer(s) of the last load", freed);
				}
				g_fixed.store(0, std::memory_order_relaxed);
				break;
			}
		case SKSE::MessagingInterface::kPostLoadGame:
			if (g_applied) {
				logger::info("save load finished: fixed {} long strings ({})", g_fixed.load(std::memory_order_relaxed),
					a_msg->data ? "loaded"sv : "load failed"sv);
			}
			break;
		default:
			break;
		}
	}
}

SKSE_PLUGIN_LOAD(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse, { .log = false, .trampoline = true, .trampolineSize = 128 });
	SetupLog();
	logger::info("{} {} loading", kName, SKSE::GetPluginVersion().string("."sv));
	Install();
	if (const auto messaging = SKSE::GetMessagingInterface()) {
		messaging->RegisterListener(OnMessage);
	}
	return true;
}
