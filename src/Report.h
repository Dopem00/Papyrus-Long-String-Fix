// Papyrus Long String Fix - SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE and NOTICE)
#pragma once
// 1.2.0: the parts of the report that do not need the game, shared by Report.cpp and tests/test_report.cpp:
// Data/SKSE/Plugins/PapyrusLongStringFix.ini, the names, the text start and the notice line.
#include "LongString.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <istream>
#include <string>
#include <string_view>
#include <vector>

namespace lsf
{
	// The ini is optional: missing, or a key missing or not understood, means the default.
	struct Settings
	{
		bool          notify{ true };     // bNotify: the on-screen notice after a load that repaired strings; the log is always written
		std::uint32_t textChars{ 60 };    // iLogTextChars: how many characters of each long string's start the log shows (0 = none)
	};

	inline std::string_view Trim(std::string_view a_text)
	{
		const auto first = a_text.find_first_not_of(" \t\r\n");
		if (first == std::string_view::npos) {
			return {};
		}
		return a_text.substr(first, a_text.find_last_not_of(" \t\r\n") - first + 1);
	}

	inline bool EqualNoCase(std::string_view a_left, std::string_view a_right)
	{
		return a_left.size() == a_right.size() &&
		       std::equal(a_left.begin(), a_left.end(), a_right.begin(), [](char a, char b) {
				   return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
			   });
	}

	// [Section] lines are allowed and ignored; ; and # start a comment
	inline Settings ReadSettings(std::istream& a_in)
	{
		Settings    settings;
		std::string line;
		while (std::getline(a_in, line)) {
			std::string_view text{ line };
			if (const auto comment = text.find_first_of(";#"); comment != std::string_view::npos) {
				text = text.substr(0, comment);
			}
			const auto eq = text.find('=');
			if (eq == std::string_view::npos) {
				continue;
			}
			const auto key = Trim(text.substr(0, eq));
			const auto value = Trim(text.substr(eq + 1));
			if (EqualNoCase(key, "bNotify")) {
				if (EqualNoCase(value, "true") || value == "1") {
					settings.notify = true;
				} else if (EqualNoCase(value, "false") || value == "0") {
					settings.notify = false;
				}
			} else if (EqualNoCase(key, "iLogTextChars")) {
				std::uint32_t n{};
				const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), n);
				if (ec == std::errc{} && end == value.data() + value.size()) {
					settings.textChars = std::min<std::uint32_t>(n, 1000);
				}
			}
		}
		return settings;
	}

	// The game's string pool (BSFixedString) is case-insensitive: a script variable may hold the same entry with a
	// different case than the save's table, so the texts are compared the way the pool compares them.
	inline bool SameText(const char* a_left, std::size_t a_leftLen, const char* a_right, std::size_t a_rightLen)
	{
		if (a_leftLen != a_rightLen || !a_left || !a_right) {
			return false;
		}
		for (std::size_t i = 0; i < a_leftLen; ++i) {
			if (std::tolower(static_cast<unsigned char>(a_left[i])) != std::tolower(static_cast<unsigned char>(a_right[i]))) {
				return false;
			}
		}
		return true;
	}

	// A compiled script names an auto property's variable "::Name_var"; anything else is a script variable.
	inline std::string VariableLabel(std::string_view a_name)
	{
		constexpr std::string_view kPrefix = "::";
		constexpr std::string_view kSuffix = "_var";
		if (a_name.size() > kPrefix.size() + kSuffix.size() && a_name.starts_with(kPrefix) && a_name.ends_with(kSuffix)) {
			return std::string("property ") + std::string(a_name.substr(kPrefix.size(), a_name.size() - kPrefix.size() - kSuffix.size()));
		}
		return std::string("variable ") + std::string(a_name.empty() ? "(no name)" : a_name);
	}

	// the first a_chars characters for the log, on one line: control characters as \n \r \t or \xNN, " as \"
	inline std::string TextStart(const char* a_text, std::size_t a_len, std::size_t a_chars)
	{
		static constexpr char kHex[] = "0123456789ABCDEF";
		std::string out;
		if (!a_text) {
			return out;
		}
		const auto n = std::min(a_len, a_chars);
		for (std::size_t i = 0; i < n; ++i) {
			const auto c = static_cast<unsigned char>(a_text[i]);
			switch (c) {
			case '\n':
				out += "\\n";
				break;
			case '\r':
				out += "\\r";
				break;
			case '\t':
				out += "\\t";
				break;
			case '"':
				out += "\\\"";
				break;
			case '\\':
				out += "\\\\";
				break;
			default:
				if (c < 0x20 || c == 0x7F) {
					out += "\\x";
					out += kHex[c >> 4];
					out += kHex[c & 0xF];
				} else {
					out += static_cast<char>(c);
				}
			}
		}
		if (a_len > n) {
			out += "...";
		}
		return out;
	}

	// the one notice per load
	inline std::string NoticeText(std::size_t a_count, std::string_view a_biggest)
	{
		return std::string("Papyrus Long String Fix repaired ") + std::to_string(a_count) +
		       (a_count == 1 ? " long string in this save (biggest: " : " long strings in this save (biggest: ") + std::string(a_biggest) +
		       "). See the log.";
	}

	// An owner found under the script lock and read after it (round 2): the object's handle and its class names, from the
	// script itself up (the string pool's own pointers, so nothing is copied or counted under the lock).
	constexpr std::size_t kMaxClassChain = 64;

	struct PendingOwner
	{
		std::uint64_t                           handle{ 0 };
		std::array<const char*, kMaxClassChain> classes{};
		std::size_t                             depth{ 0 };
	};

	// The order of one search. Under the lock only the list and the variables are read (a_read); each match keeps its
	// handle and class names in a PendingOwner. The owner reads (the VM's type IDs, the handle policy, editor IDs), which
	// take other locks, run in a_resolve after the lock is given back, so the search never waits on another lock while it
	// holds the script lock. false = the lock was not taken, and neither step ran. The lock is given back by a scope guard
	// (round 3), so a C++ exception out of a_read still releases it on its way to the caller; a_resolve then does not run.
	template <class Lock, class Read, class Resolve>
	bool SearchThenResolve(Lock& a_lock, Read&& a_read, Resolve&& a_resolve)
	{
		if (!a_lock.TryLock()) {
			return false;
		}
		{
			struct Unlock
			{
				Lock& lock;
				~Unlock() { lock.Unlock(); }
			} unlock{ a_lock };
			a_read();
		}
		a_resolve();
		return true;
	}
}

// Report.cpp (in game only)
namespace lsf::report
{
	// a_showHUDMessage = the game's DebugNotification, a_vmSingleton = the address of SkyrimVM's singleton pointer
	// (0 = not found: that part is off); reads the ini
	void Init(std::uintptr_t a_showHUDMessage, std::uintptr_t a_vmSingleton);

	// after a load (kPostLoadGame, main thread): the long strings of that load, their owners in the log, one notice
	void Report(const std::vector<ShadowPool::Info>& a_strings, bool a_loaded);
}
