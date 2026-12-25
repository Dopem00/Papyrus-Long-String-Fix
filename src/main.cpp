// Papyrus Long String Fix - SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE and NOTICE)
#include "PCH.h"

#include "Cave.h"
#include "LogFile.h"
#include "LongString.h"
#include "Report.h"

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
//
// SE 1.5.97 and VR 1.4.15: the same loader is ID 97931 (read from the real 1.5.97 exe; see LongString.h). Its reserve
// step at +0x107 is 63 bytes because SE's ID 98028 (= AE 104744) leaves the new chunk's cur/end to the caller; NewChunk
// does that init on SE/VR, so Reserve hands the loop exactly what the game's own step hands it. Patched only when the
// prologue, the reserve step and the reader call (ID 97939) match byte for byte; otherwise the function is logged for
// the author and nothing is patched.
//
// 1.2.0: after each load that repaired long strings, Report.cpp names them in the log (index, length, the start of the
// text, and the script variable, property or array that holds each one, with its object and plugins) and shows one
// on-screen notice (PapyrusLongStringFix.ini: bNotify). The patch sites, the byte checks and the cave are the same as
// in 1.1.0; Reserve only passes the string's index on to the pool.

namespace
{
	constexpr auto kName = "PapyrusLongStringFix"sv;

	constexpr std::uint64_t kReadTableID = 104661;  // ReadableStringTable load (AE)
	constexpr std::uint64_t kNewChunkID = 104744;   // the string chunk list's next chunk (AE)

	// SE 1.5.97 / VR 1.4.15: lsf::kSeIDs = { 97931 the same loader, 98028 = 104744 without the cur/end init, 97939 the
	// reader (inline on AE) }; VR by lsf::kVROffsets

	lsf::ShadowPool            g_pool;
	std::atomic<std::uint32_t> g_fixed{ 0 };
	std::uintptr_t             g_newChunk{ 0 };
	bool                       g_initChunk{ false };  // SE/VR: set cur/end after ID 98028, as 97931 does
	bool                       g_applied{ false };

	void SetupLog()
	{
		const auto path = SKSE::log::log_directory();
		if (!path) {
			return;
		}
		auto sink = std::make_shared<spdlog::sinks::ostream_sink_mt>(lsf::OpenLog(*path / std::format("{}.log", kName)));
		auto log = std::make_shared<spdlog::logger>(std::string(kName), std::move(sink));
		log->set_level(spdlog::level::info);
		log->flush_on(spdlog::level::info);
		spdlog::set_default_logger(std::move(log));
		spdlog::set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] %v");
	}

	std::uintptr_t NewChunk(std::uintptr_t a_list)
	{
		using func_t = std::uintptr_t (*)(std::uintptr_t);
		const auto chunk = reinterpret_cast<func_t>(g_newChunk)(a_list);
		return g_initChunk ? lsf::InitChunk(chunk) : chunk;
	}

	// called from the cave: rcx = chunk list (rsi), rdx = current chunk (rbp), r8d = length (bx), r9d = string index (r12d)
	// (SE/VR: r13, rbx, di, esi)
	std::uintptr_t Reserve(std::uintptr_t a_list, std::uintptr_t a_chunk, std::uint32_t a_len, std::uint32_t a_index)
	{
		bool       big = false;
		const auto chunk = lsf::Reserve(g_pool, a_list, a_chunk, a_len, NewChunk, big, a_index);
		if (big) {
			g_fixed.fetch_add(1, std::memory_order_relaxed);
			logger::info("long string loaded: index {}, length {} (vanilla limit 4095)", a_index, a_len);
		} else if (!lsf::FitsChunk(a_len)) {
			logger::error("long string: index {}, length {}: out of memory for its buffer, left to the game", a_index, a_len);
		}
		return chunk;
	}

	const std::uint8_t* JumpTarget(const std::uint8_t* a_code)
	{
		const std::uint8_t* target = nullptr;
		std::int32_t        distance = 0;
		if (a_code[0] == 0xE9 || a_code[0] == 0xE8) {  // jmp / call rel32
			std::memcpy(&distance, a_code + 1, sizeof(distance));
			target = a_code + 5 + distance;
		} else if (a_code[0] == 0xFF && a_code[1] == 0x25) {  // jmp [rip+x]
			std::memcpy(&distance, a_code + 2, sizeof(distance));
			std::memcpy(&target, a_code + 6 + distance, sizeof(target));
		} else if (a_code[0] == 0x48 && a_code[1] == 0xB8 && a_code[10] == 0xFF && a_code[11] == 0xE0) {  // mov rax, x; jmp rax
			std::memcpy(&target, a_code + 2, sizeof(target));
		}
		return target;
	}

	// The file name of the plugin that the jump or call at a_code leads to, for the log; it may go through a trampoline or
	// two first. Empty when it leads nowhere or stays in the game.
	std::string HookOwner(const std::uint8_t* a_code)
	{
		auto code = JumpTarget(a_code);
		for (int step = 0; code && step < 4; ++step) {
			MEMORY_BASIC_INFORMATION info{};
			if (!VirtualQuery(code, &info, sizeof(info)) || info.State != MEM_COMMIT) {
				break;
			}
			if (info.Type == MEM_IMAGE) {
				const auto module = static_cast<HMODULE>(info.AllocationBase);
				if (module == GetModuleHandleA(nullptr)) {
					break;
				}
				char                   path[1024]{};
				const auto             size = GetModuleFileNameA(module, path, static_cast<DWORD>(sizeof(path) - 1));
				const std::string_view name(path, size);
				return std::string(name.substr(name.find_last_of("\\/") + 1));
			}
			code = JumpTarget(code);
		}
		return {};
	}

	// One more log line when the code that differs leads into another plugin: the jump at the site, or its call
	void LogOwner(std::uintptr_t a_site, std::size_t a_callOffset)
	{
		const auto code = reinterpret_cast<const std::uint8_t*>(a_site);
		auto       owner = lsf::JumpSize(code) ? HookOwner(code) : ""s;
		if (owner.empty() && code[a_callOffset] == 0xE8) {
			owner = HookOwner(code + a_callOffset);
		}
		if (!owner.empty()) {
			logger::warn("  {} has already changed this place; the two cannot share it", owner);
		}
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

	// "ID 97931" on SE, "offset 0x12ABA50" on VR
	std::string Where(std::size_t a_index)
	{
		return REL::Module::IsVR() ? std::format("offset 0x{:X}", lsf::kVROffsets[a_index]) : std::format("ID {}", lsf::kSeIDs[a_index]);
	}

	// ID 97931 as hex, 32 bytes a line, so a player on a runtime whose bytes differ can send it to us
	void LogCode(std::string_view a_runtime, std::uintptr_t a_func, std::uintptr_t a_newChunk, std::uintptr_t a_read)
	{
		const auto base = REL::Module::get().base();
		logger::warn("code dump for the author: {} {} {} at +0x{:X}, new chunk {} at +0x{:X}, reader {} at +0x{:X}, {} bytes:",
			a_runtime, REL::Module::get().version().string("."sv), Where(0), a_func - base, Where(1), a_newChunk - base,
			Where(2), a_read - base, lsf::kSeFunctionSize);
		for (const auto& line : lsf::DumpLines(reinterpret_cast<const std::uint8_t*>(a_func), lsf::kSeFunctionSize)) {
			logger::warn("  {}", line);
		}
		logger::warn("code dump end");
	}

	// jmp from a_site to a cave that calls Reserve and goes on at a_site + N; returns the cave, 0 when nothing was patched
	template <std::size_t N>
	std::uintptr_t Patch(std::uintptr_t a_site, lsf::Layout a_layout)
	{
		lsf::Cave code(reinterpret_cast<std::uintptr_t>(&Reserve), a_site + N, a_layout);
		code.ready();
		// the SKSE trampoline is executable memory within rel32 reach of the game
		auto&      trampoline = SKSE::GetTrampoline();
		const auto cave = reinterpret_cast<std::uintptr_t>(trampoline.allocate(code.getSize()));
		std::memcpy(reinterpret_cast<void*>(cave), code.getCode(), code.getSize());
		FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(cave), code.getSize());
		const auto rel = static_cast<std::int64_t>(cave) - static_cast<std::int64_t>(a_site + 5);
		if (rel < INT32_MIN || rel > INT32_MAX) {
			logger::warn("not applied: no code memory within jump reach of the game (cave at 0x{:X}), nothing patched", cave);
			return 0;
		}

		// jmp cave, then int3 up to the end of the site (never run: the cave jumps back past it)
		std::array<std::uint8_t, N> patch{};
		patch.fill(0xCC);
		patch[0] = 0xE9;
		const auto rel32 = static_cast<std::int32_t>(rel);
		std::memcpy(patch.data() + 1, &rel32, sizeof(rel32));
		std::array<std::uint8_t, N> expected{};
		std::memcpy(expected.data(), reinterpret_cast<const void*>(a_site), expected.size());
		if (!REL::safe_write(a_site, patch.data(), patch.size(), expected)) {
			logger::warn("not applied: the write check at 0x{:X} failed, nothing patched", a_site);
			return 0;
		}
		return cave;
	}

	// SE/VR: {loader, new chunk, reader} addresses, or nothing (with one log line); never ends the game. On SE the IDs
	// are looked up through REL::Offset2ID, which does not fail on a missing ID or file the way REL::ID does; VR 1.4.15
	// uses fixed offsets (the IDs are not in the VR Address Library's database, see LongString.h).
	std::optional<std::array<std::uintptr_t, 3>> ResolveSE(const REL::Version& a_ver)
	{
		const auto base = REL::Module::get().base();
		if (REL::Module::IsVR()) {
			if (a_ver != REL::Version(lsf::kVRVersion)) {
				logger::warn("not applied: the VR offsets are for Skyrim VR 1.4.15.0 only, nothing patched");
				return std::nullopt;
			}
			return std::array{ base + lsf::kVROffsets[0], base + lsf::kVROffsets[1], base + lsf::kVROffsets[2] };
		}

		// CommonLib ends the game when the address library file is missing; here that is one log line
		const auto      file = std::format("Data/SKSE/Plugins/version-{}.bin", a_ver.string());
		std::error_code ec;
		if (!std::filesystem::exists(file, ec)) {
			logger::warn("not applied: the Address Library file {} was not found (install Address Library for SKSE Plugins), nothing patched", file);
			return std::nullopt;
		}
		const REL::Offset2ID table;
		const auto           found = lsf::FindIDs(table, lsf::kSeIDs);
		for (std::size_t i = 0; i < found.size(); ++i) {
			if (found[i] == 0) {
				logger::warn("not applied: Address Library ID {} is not in this game's address library, nothing patched", lsf::kSeIDs[i]);
				return std::nullopt;
			}
		}
		return std::array{ base + found[0], base + found[1], base + found[2] };
	}

	void InstallSE(const REL::Version& a_ver)
	{
		const auto runtime = REL::Module::IsVR() ? "VR"sv : "SE"sv;
		if (REL::Module::IsVR()) {
			logger::info("VR runtime: the offsets come from public address data and the expected code from SE 1.5.97; not tested in game yet; patched only on an exact match");
		} else {
			logger::info("SE runtime: the expected code was read from the 1.5.97 exe and confirmed in game on 1.5.97; patched only on an exact match");
		}

		const auto addresses = ResolveSE(a_ver);
		if (!addresses) {
			return;
		}
		const auto [func, newChunk, read] = *addresses;
		g_newChunk = newChunk;
		const auto match = lsf::MatchSe(reinterpret_cast<const std::uint8_t*>(func), func, g_newChunk, read);
		if (!match.All()) {
			logger::warn("not applied (bytes differ): {} at 0x{:X} is not the expected code (prologue {}, reserve step {}, reader call {}), nothing patched",
				Where(0), func, match.prologue, match.site, match.read);
			LogOwner(func + lsf::kSeSiteOffset, lsf::kSeCallOffset);
			LogOwner(func + lsf::kSeReadOffset, lsf::kSeReadCallOffset);
			LogCode(runtime, func, g_newChunk, read);
			return;
		}

		if (const auto start = reinterpret_cast<const std::uint8_t*>(func); lsf::JumpSize(start)) {
			const auto owner = HookOwner(start);
			logger::info("{} is also hooked by {}: this fix sits further in, both work", Where(0), owner.empty() ? "another plugin"s : owner);
		}

		const auto site = func + lsf::kSeSiteOffset;
		g_initChunk = true;
		const auto cave = Patch<lsf::kSeSiteSize>(site, lsf::Layout::kSE);
		if (!cave) {
			g_initChunk = false;
			return;
		}

		g_applied = true;
		logger::info("applied: {} +0x{:X} (0x{:X}), cave at 0x{:X}, back to +0x{:X}; strings of 4096+ characters load from a heap buffer",
			Where(0), lsf::kSeSiteOffset, site - REL::Module::get().base() + 0x140000000, cave, lsf::kSeSiteOffset + lsf::kSeSiteSize);
		if (REL::Module::IsVR()) {
			logger::info("{} {}: the code matched the expected pattern byte for byte; please tell the author (GitHub or Nexus) that it applied on your runtime",
				runtime, a_ver.string("."sv));
		} else {
			logger::info("{} {}: the code matched the expected pattern byte for byte", runtime, a_ver.string("."sv));
		}
	}

	// 1.2.0, for the report only: the game's DebugNotification and SkyrimVM's singleton, looked up without CommonLib's
	// fatal path (AE / SE through REL::Offset2ID, VR by the offsets of the VR Address Library's database.csv rows 52050
	// and 514315). A missing one turns that part of the report off, never the fix.
	std::array<std::uintptr_t, 2> ResolveReport(const REL::Version& a_ver)
	{
		const auto base = REL::Module::get().base();
		if (REL::Module::IsVR()) {
			if (a_ver != REL::Version(lsf::kVRVersion)) {
				return {};
			}
			return { base + lsf::kVRReportOffsets[0], base + lsf::kVRReportOffsets[1] };
		}
		const auto&     ids = REL::Module::IsAE() ? lsf::kAEReportIDs : lsf::kSeReportIDs;
		const auto      file = std::format("Data/SKSE/Plugins/{}-{}.bin", REL::Module::IsAE() ? "versionlib"sv : "version"sv, a_ver.string());
		std::error_code ec;
		if (!std::filesystem::exists(file, ec)) {
			return {};
		}
		const REL::Offset2ID          table;
		const auto                    found = lsf::FindIDs(table, ids);
		std::array<std::uintptr_t, 2> addresses{};
		for (std::size_t i = 0; i < found.size(); ++i) {
			if (found[i] == 0) {
				logger::info("report: Address Library ID {} is not in this game's address library; the report has less detail", ids[i]);
			} else {
				addresses[i] = base + found[i];
			}
		}
		return addresses;
	}

	void Install()
	{
		const auto ver = REL::Module::get().version();
		logger::info("Skyrim {}", ver.string("."sv));

		if (!REL::Module::IsAE()) {
			InstallSE(ver);
			return;
		}

		const auto func = REL::ID(kReadTableID).address();
		g_newChunk = REL::ID(kNewChunkID).address();
		const auto site = func + lsf::kSiteOffset;

		if (!lsf::MatchSite(reinterpret_cast<const std::uint8_t*>(site), site, g_newChunk)) {
			logger::warn("not applied (bytes differ): ID {} +0x{:X} is not the expected reserve step with call ID {}; nothing patched",
				kReadTableID, lsf::kSiteOffset, kNewChunkID);
			LogSite(site);
			LogOwner(site, lsf::kCallOffset);
			return;
		}

		const auto cave = Patch<lsf::kSiteSize>(site, lsf::Layout::kAE);
		if (!cave) {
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
				try {
					lsf::report::Report(g_pool.Snapshot(), a_msg->data != nullptr);
				} catch (...) {
				}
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
	if (g_applied) {
		const auto report = ResolveReport(REL::Module::get().version());
		lsf::report::Init(report[0], report[1]);
	}
	if (const auto messaging = SKSE::GetMessagingInterface()) {
		messaging->RegisterListener(OnMessage);
	}
	return true;
}
