// Papyrus Long String Fix - SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE and NOTICE)
#include "PCH.h"
#include "Report.h"

#include <excpt.h>

// Which long strings the fix repaired and who holds them (1.2.0).
//
// What can be known when: the patched step runs inside the save's string table read (AE 104661 / SE 97931), the
// first thing the Papyrus part of a save loads. At that point a string is only an index, a length and its text: no
// script, variable or object has been read yet, so nothing can say who owns it. Report() therefore runs after the load
// (kPostLoadGame, main thread), when the VM has bound every script again, and reads each long string's text from the
// fix's own buffer (kept until the next load).
//
// It then walks the VM's attached scripts (VirtualMachine::attachedScripts, under its own lock) and every string
// variable, property and string array element of each script, and compares them with the long strings (case-
// insensitive, as the game's string pool is). A match names the script, the variable or property, the array element,
// and the object it is bound to: a form (quest, reference, ...) with its plugins, an alias with its quest, or a magic
// effect with its spell. Not findable this way, and said so in the log: a string held only by a function that was
// running when the game saved (its arguments and local variables live in the saved stacks, which have no names here),
// or by an object no longer bound to anything. PapyrusUtil StorageUtil / JsonUtil and JContainers values are not in
// this table at all (they keep their own data in the co-save or in files), so they never take this path; a script
// variable that holds a copy of one is named like any other.
//
// Only plain member reads and virtual calls of the VM and its handle policy are used, with no Address Library lookup
// that could end the game: the VM singleton and DebugNotification come from main.cpp's non-fatal lookup (VR: fixed
// offsets). Every object is read under SEH, and the lock is only tried for a bounded time, so a runtime whose VM
// layout differs gets "not searched" in the log, never a crash or a hang.

namespace lsf::report
{
	namespace
	{
		using ShowHUDMessage_t = void (*)(const char* a_text, const char* a_sound, bool a_cancelIfQueued);
		using VM = RE::BSScript::Internal::VirtualMachine;

		constexpr std::uint32_t kMinLength = 0x1000;  // the long strings are 4096+ characters
		constexpr std::size_t   kMaxHolders = 8;      // holders listed per string; more are counted

		ShowHUDMessage_t g_showHUDMessage{ nullptr };
		RE::SkyrimVM**   g_vmSingleton{ nullptr };
		Settings         g_settings;

		struct Holder
		{
			std::string script;
			std::string variable;
			std::int64_t element{ -1 };  // the array element, -1 for a plain variable
			std::string owner;
			std::string plugin;  // the owner's first plugin, for the notice
			std::string chain;   // all plugins of the owner's record
		};

		struct Long
		{
			std::uint32_t       index{ 0 };
			std::uint32_t       length{ 0 };
			const char*         text{ nullptr };
			std::vector<Holder> holders;
			std::size_t         more{ 0 };
		};

		std::string Text(const char* a_text)
		{
			return a_text && *a_text ? std::string(a_text) : std::string();
		}

		std::string FileName(const RE::TESForm* a_form, std::int32_t a_index)
		{
			const auto file = a_form ? a_form->GetFile(a_index) : nullptr;
			return file ? std::string(file->GetFilename()) : std::string();
		}

		// "A.esp > B.esp", the plugins that hold the record, in load order (the last one wins)
		std::string FileChain(const RE::TESForm* a_form)
		{
			const auto files = a_form ? a_form->sourceFiles.array : nullptr;
			if (!files || files->empty()) {
				return "no plugin: made in game";
			}
			std::string chain;
			for (const auto file : *files) {
				if (!chain.empty()) {
					chain += " > ";
				}
				chain += file ? std::string(file->GetFilename()) : "?"s;
			}
			return chain;
		}

		std::string FormLabel(const RE::TESForm* a_form)
		{
			if (!a_form) {
				return "none";
			}
			const auto editorID = Text(a_form->GetFormEditorID());
			return editorID.empty() ? std::format("{:08X}", a_form->GetFormID()) : std::format("{:08X} {}", a_form->GetFormID(), editorID);
		}

		// ---- the scan, under SEH ----

		struct ScanContext
		{
			VM*                         vm{ nullptr };
			RE::VMHandle                handle{ 0 };
			RE::BSScript::Object*       object{ nullptr };
			std::vector<Long>*          longs{ nullptr };
			std::string                 owner;  // filled on the object's first match
			std::string                 plugin;
			std::string                 chain;
			bool                        ownerRead{ false };
		};

		// the object the script is bound to, through the VM's handle policy (virtual calls only)
		void ReadOwner(ScanContext& a_ctx)
		{
			a_ctx.ownerRead = true;
			// the first class, from the script itself up, that is a native type the handle is of ("Actor", "Quest",
			// "ReferenceAlias", "ActiveMagicEffect", ...); a script's own class has no type ID, and "Form" is too far up
			const auto   policy = a_ctx.vm->handlePolicy;
			RE::VMTypeID typeID{ 0 };
			void*        bound = nullptr;
			std::string  rootName;
			int          depth = 0;
			for (auto type = a_ctx.object->type.get(); policy && type && depth < 64; type = type->GetParent(), ++depth) {
				RE::VMTypeID id{ 0 };
				if (a_ctx.vm->GetTypeIDForScriptObject(type->name, id) && policy->HandleIsType(id, a_ctx.handle)) {
					typeID = id;
					rootName = Text(type->GetName());
					bound = policy->GetObjectForHandle(id, a_ctx.handle);
					break;
				}
			}
			const RE::TESForm* form = nullptr;
			if (!bound) {
				a_ctx.owner = std::format("{} handle {:016X}", rootName.empty() ? "object"s : rootName, a_ctx.handle);
			} else if (EqualNoCase(rootName, "ReferenceAlias") || EqualNoCase(rootName, "LocationAlias") || EqualNoCase(rootName, "Alias")) {
				const auto alias = static_cast<const RE::BGSBaseAlias*>(bound);
				form = alias->owningQuest;
				a_ctx.owner = std::format("{} '{}' of quest {}", rootName, Text(alias->aliasName.c_str()), FormLabel(form));
			} else if (EqualNoCase(rootName, "ActiveMagicEffect")) {
				const auto effect = static_cast<const RE::ActiveEffect*>(bound);
				form = effect->spell;
				a_ctx.owner = std::format("a magic effect of {}", FormLabel(form));
			} else if (typeID < static_cast<RE::VMTypeID>(RE::FormType::Max)) {
				form = static_cast<const RE::TESForm*>(bound);
				a_ctx.owner = std::format("{} {}", rootName, FormLabel(form));
			} else {
				a_ctx.owner = std::format("{} handle {:016X}", rootName, a_ctx.handle);
			}
			if (form) {
				a_ctx.plugin = FileName(form, 0);
				a_ctx.chain = FileChain(form);
			}
		}

		void Check(ScanContext& a_ctx, const RE::BSScript::Variable& a_var, const RE::BSScript::ObjectTypeInfo* a_class,
			const RE::BSFixedString& a_name, std::int64_t a_element)
		{
			if (!a_var.IsString()) {
				return;
			}
			const std::string_view text = a_var.GetString();
			if (text.size() < kMinLength) {
				return;
			}
			for (auto& entry : *a_ctx.longs) {
				if (!SameText(text.data(), text.size(), entry.text, entry.length)) {
					continue;
				}
				if (entry.holders.size() >= kMaxHolders) {
					++entry.more;
					continue;
				}
				if (!a_ctx.ownerRead) {
					ReadOwner(a_ctx);
				}
				Holder holder;
				holder.script = Text(a_class->GetName());
				holder.variable = VariableLabel(Text(a_name.c_str()));
				holder.element = a_element;
				holder.owner = a_ctx.owner;
				holder.plugin = a_ctx.plugin;
				holder.chain = a_ctx.chain;
				entry.holders.push_back(std::move(holder));
			}
		}

		// every variable of the object: the root class's come first in Object::variables, as Object::GetVariable counts
		void ScanObject(void* a_context)
		{
			auto& ctx = *static_cast<ScanContext*>(a_context);
			try {
				const auto object = ctx.object;
				if (!object || !object->IsConstructed() || !object->type) {
					return;
				}
				std::array<const RE::BSScript::ObjectTypeInfo*, 64> chain{};
				std::size_t                                          depth = 0;
				for (auto type = object->type.get(); type && depth < chain.size(); type = type->GetParent()) {
					chain[depth++] = type;
				}
				std::uint32_t base = 0;
				while (depth > 0) {
					const auto type = chain[--depth];
					const auto vars = type->GetVariableIter();
					const auto count = type->GetNumVariables();
					for (std::uint32_t i = 0; vars && i < count; ++i) {
						const auto& var = object->variables[base + i];
						if (var.IsString()) {
							Check(ctx, var, type, vars[i].name, -1);
						} else if (var.IsArray()) {
							// Variable::GetArray() would take a reference through an Address Library call; the smart
							// pointer is the value's first 8 bytes
							const auto array = *reinterpret_cast<RE::BSScript::Array* const*>(reinterpret_cast<const std::byte*>(&var) + 8);
							if (array && array->type_info().IsString()) {
								for (std::uint32_t e = 0; e < array->size(); ++e) {
									Check(ctx, (*array)[e], type, vars[i].name, e);
								}
							}
						}
					}
					base += count;
				}
			} catch (...) {
			}
		}

		struct CollectContext
		{
			VM*                                                        vm{ nullptr };
			std::vector<std::pair<RE::VMHandle, RE::BSScript::Object*>>* out{ nullptr };
		};

		void Collect(void* a_context)
		{
			auto& ctx = *static_cast<CollectContext*>(a_context);
			try {
				for (const auto& [handle, scripts] : ctx.vm->attachedScripts) {
					for (const auto& script : scripts) {
						if (const auto object = script.get()) {
							ctx.out->emplace_back(handle, object);
						}
					}
				}
			} catch (...) {
			}
		}

		bool Guarded(void (*a_fn)(void*), void* a_context) noexcept
		{
			__try {
				a_fn(a_context);
				return true;
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				return false;
			}
		}

		// the VM's BSSpinLock, taken the way BSSpinLock::Lock takes it, but given up after a_tries
		struct SpinLock
		{
			volatile std::uint32_t owningThread;
			volatile std::uint32_t lockCount;
		};
		static_assert(sizeof(SpinLock) == sizeof(RE::BSSpinLock));

		bool TryLock(SpinLock& a_lock, int a_tries)
		{
			const auto me = REX::W32::GetCurrentThreadId();
			for (int i = 0; i < a_tries; ++i) {
				if (_InterlockedCompareExchange(reinterpret_cast<volatile long*>(&a_lock.lockCount), 1, 0) == 0) {
					a_lock.owningThread = me;
					return true;
				}
				REX::W32::Sleep(1);
			}
			return false;
		}

		void Unlock(SpinLock& a_lock)
		{
			a_lock.owningThread = 0;
			_mm_mfence();
			_InterlockedCompareExchange(reinterpret_cast<volatile long*>(&a_lock.lockCount), 0, 1);
		}

		struct ScanResult
		{
			bool        searched{ false };
			std::string why;  // when not searched
			std::size_t objects{ 0 };
			std::size_t faults{ 0 };
		};

		ScanResult Scan(std::vector<Long>& a_longs)
		{
			ScanResult result;
			const auto svm = g_vmSingleton ? *g_vmSingleton : nullptr;
			const auto vm = svm ? static_cast<VM*>(svm->GetVMRuntimeData().impl.get()) : nullptr;
			if (!vm) {
				result.why = "the Papyrus VM was not found";
				return result;
			}
			auto& lock = *reinterpret_cast<SpinLock*>(&vm->attachedScriptsLock);
			if (lock.owningThread == REX::W32::GetCurrentThreadId()) {
				result.why = "the VM's script list is locked by this thread";
				return result;
			}
			std::vector<std::pair<RE::VMHandle, RE::BSScript::Object*>> objects;
			objects.reserve(static_cast<std::size_t>(vm->attachedScripts.size()) * 2 + 64);
			if (!TryLock(lock, 500)) {
				result.why = "the VM's script list stayed locked";
				return result;
			}
			CollectContext collect{ vm, &objects };
			const bool     listed = Guarded(Collect, &collect);
			if (listed) {
				for (const auto& [handle, object] : objects) {
					ScanContext ctx;
					ctx.vm = vm;
					ctx.handle = handle;
					ctx.object = object;
					ctx.longs = &a_longs;
					if (!Guarded(ScanObject, &ctx)) {
						++result.faults;
					}
				}
			}
			Unlock(lock);
			if (!listed) {
				result.why = "the VM's script list could not be read (a different VM layout?)";
				return result;
			}
			result.searched = true;
			result.objects = objects.size();
			return result;
		}

		std::string HolderLine(const Holder& a_holder)
		{
			auto line = std::format("held by script {}, {}", a_holder.script, a_holder.variable);
			if (a_holder.element >= 0) {
				line += std::format(" [element {}]", a_holder.element);
			}
			line += std::format(", on {}", a_holder.owner);
			if (!a_holder.chain.empty()) {
				line += std::format(" (record in: {})", a_holder.chain);
			}
			return line;
		}

		// "Script.property Name (Plugin.esp)", short enough for the notice
		std::string ShortOwner(const Long& a_long)
		{
			if (a_long.holders.empty()) {
				return std::format("a {}-character string, owner not found", a_long.length);
			}
			const auto& holder = a_long.holders.front();
			auto        variable = holder.variable;
			if (const auto space = variable.find(' '); space != std::string::npos) {
				variable = variable.substr(space + 1);
			}
			auto text = std::format("{}.{}", holder.script, variable);
			if (!holder.plugin.empty()) {
				text += std::format(" ({})", holder.plugin);
			}
			return text;
		}

		void ReadIni()
		{
			constexpr auto path = "Data/SKSE/Plugins/PapyrusLongStringFix.ini";
			std::ifstream  in(path);
			const bool     found = static_cast<bool>(in);
			if (found) {
				g_settings = ReadSettings(in);
			}
			logger::info("report: bNotify={} iLogTextChars={} ({}); the log lines are always written", g_settings.notify, g_settings.textChars,
				found ? "PapyrusLongStringFix.ini"sv : "no PapyrusLongStringFix.ini, defaults"sv);
		}
	}

	void Init(std::uintptr_t a_showHUDMessage, std::uintptr_t a_vmSingleton)
	{
		g_showHUDMessage = reinterpret_cast<ShowHUDMessage_t>(a_showHUDMessage);
		g_vmSingleton = reinterpret_cast<RE::SkyrimVM**>(a_vmSingleton);
		ReadIni();
		if (!g_showHUDMessage) {
			logger::info("report: the game's notification function was not found; the log still lists the long strings");
		}
		if (!g_vmSingleton) {
			logger::info("report: the Papyrus VM was not found; the log lists the long strings without their owners");
		}
	}

	void Report(const std::vector<ShadowPool::Info>& a_strings, bool a_loaded)
	{
		if (a_strings.empty()) {
			return;
		}
		std::vector<Long> longs;
		longs.reserve(a_strings.size());
		for (const auto& info : a_strings) {
			longs.push_back({ info.index, info.length, reinterpret_cast<const char*>(info.text), {}, 0 });
		}

		ScanResult scan;
		if (!a_loaded) {
			scan.why = "the load failed";
		} else {
			scan = Scan(longs);
		}
		if (scan.searched) {
			logger::info("owners: searched the variables, properties and string arrays of {} bound script(s){}", scan.objects,
				scan.faults ? std::format(" ({} could not be read)", scan.faults) : std::string());
		} else {
			logger::info("owners: not searched ({})", scan.why);
		}

		const Long* biggest = nullptr;
		for (std::size_t i = 0; i < longs.size(); ++i) {
			const auto& entry = longs[i];
			if (!biggest || entry.length > biggest->length) {
				biggest = &entry;
			}
			auto line = std::format("long string {} of {}: table index {}, {} characters", i + 1, longs.size(), entry.index, entry.length);
			if (g_settings.textChars > 0) {
				line += std::format(", starts \"{}\"", TextStart(entry.text, entry.length, g_settings.textChars));
			}
			logger::info("{}", line);
			for (const auto& holder : entry.holders) {
				logger::info("  {}", HolderLine(holder));
			}
			if (entry.more) {
				logger::info("  and {} more variable(s) or element(s) holding the same text", entry.more);
			}
			if (scan.searched && entry.holders.empty()) {
				logger::info("  not in any variable, property or string array of a bound script: held by a function that was running when the game saved (an argument or local variable), or by an object no longer bound; the start of the text may tell which mod wrote it");
			}
		}

		if (biggest && g_settings.notify && g_showHUDMessage) {
			const auto text = NoticeText(longs.size(), ShortOwner(*biggest));
			if (const auto tasks = SKSE::GetTaskInterface()) {
				const auto show = g_showHUDMessage;
				tasks->AddTask([show, text]() { show(text.c_str(), nullptr, false); });
			}
		}
	}
}
