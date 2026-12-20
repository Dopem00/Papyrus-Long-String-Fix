// Papyrus Long String Fix - SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE and NOTICE)
// Offline unit test, no game: the report's ini reader, names, text start and notice line (src/Report.h, 1.2.0), and
// that no owner is read while the VM's script lock is held (round 2), and that the lock is given back on an exception
// (round 3).
//   cl /std:c++latest /EHsc /W4 /nologo /I src tests\test_report.cpp /Fe:test_report.exe && test_report.exe src\Report.cpp
#include "Report.h"

#ifndef LSF_REPORT_CPP
#	define LSF_REPORT_CPP "src/Report.cpp"
#endif

#include <cstdio>
#include <fstream>
#include <regex>
#include <sstream>
#include <stdexcept>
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

	lsf::Settings Read(const char* a_text)
	{
		std::istringstream in(a_text);
		return lsf::ReadSettings(in);
	}

	void TestSettings()
	{
		const lsf::Settings defaults;
		Check(defaults.notify && defaults.textChars == 60, "defaults: notice on, 60 characters of text");
		{
			const auto s = Read("");
			Check(s.notify && s.textChars == 60, "empty file: defaults");
		}
		{
			const auto s = Read("[Report]\r\nbNotify=false\r\niLogTextChars=0\r\n");
			Check(!s.notify && s.textChars == 0, "section, CRLF: both read");
		}
		{
			const auto s = Read("  bnotify = 0 ; off\n ILOGTEXTCHARS = 120 # more\n");
			Check(!s.notify && s.textChars == 120, "case, spaces, comments");
		}
		{
			const auto s = Read("bNotify=yes\niLogTextChars=-2\niLogTextChars=2x\n");
			Check(s.notify && s.textChars == 60, "values not understood keep the defaults");
		}
		{
			const auto s = Read("; bNotify=false\nsomething=else\nbNotify\n");
			Check(s.notify && s.textChars == 60, "commented key, unknown key, no '=': defaults");
		}
		{
			const auto s = Read("bNotify=FALSE\nbNotify=true\niLogTextChars=999999\n");
			Check(s.notify && s.textChars == 1000, "the last line wins; iLogTextChars is capped at 1000");
		}
	}

	void TestNames()
	{
		Check(lsf::VariableLabel("::Journal_var") == "property Journal", "auto property variable -> property Journal");
		Check(lsf::VariableLabel("sHistory") == "variable sHistory", "plain variable");
		Check(lsf::VariableLabel("::_var") == "variable ::_var", "no name between :: and _var: kept as it is");
		Check(lsf::VariableLabel("") == "variable (no name)", "empty name");

		const std::string a(5000, 'a');
		std::string       b(5000, 'a');
		b[4999] = 'A';
		Check(lsf::SameText(a.data(), a.size(), b.data(), b.size()), "SameText is case-insensitive, like the string pool");
		b[10] = 'x';
		Check(!lsf::SameText(a.data(), a.size(), b.data(), b.size()), "SameText: a different character");
		Check(!lsf::SameText(a.data(), a.size(), a.data(), a.size() - 1), "SameText: a different length");
		Check(!lsf::SameText(nullptr, 0, a.data(), 0), "SameText: no text");
	}

	void TestText()
	{
		Check(lsf::TextStart("abc", 3, 60) == "abc", "short text, whole");
		Check(lsf::TextStart("abcdef", 6, 3) == "abc...", "cut with ...");
		Check(lsf::TextStart("a\nb\t\"c\\", 7, 60) == "a\\nb\\t\\\"c\\\\", "newline, tab, quote, backslash escaped");
		const char raw[] = { 'x', 0x01, 0x7F, 'y' };
		Check(lsf::TextStart(raw, 4, 60) == "x\\x01\\x7Fy", "control characters as \\xNN");
		Check(lsf::TextStart("abc", 3, 0) == "...", "0 characters: only ...");
		Check(lsf::TextStart(nullptr, 3, 10).empty(), "no text: empty");
	}

	void TestNotice()
	{
		Check(lsf::NoticeText(3, "HistoryScript.Journal (Diary.esp)") ==
				  "Papyrus Long String Fix repaired 3 long strings in this save (biggest: HistoryScript.Journal (Diary.esp)). See the log.",
			"notice, 3 strings");
		Check(lsf::NoticeText(1, "x") == "Papyrus Long String Fix repaired 1 long string in this save (biggest: x). See the log.",
			"notice, 1 string");
	}

	// round 2: a fake script lock that knows whether it is held, and an owner read that writes down whether it ran under it
	struct FakeLock
	{
		bool free{ true };
		bool held{ false };
		int  taken{ 0 };

		bool TryLock()
		{
			if (!free) {
				return false;
			}
			held = true;
			++taken;
			return true;
		}
		void Unlock() { held = false; }
	};

	void TestSearchOrder()
	{
		{
			FakeLock                       lock;
			std::vector<lsf::PendingOwner> pending;
			int                            readsUnderLock = 0;
			int                            ownerReads = 0;
			int                            ownerReadsUnderLock = 0;
			// the search: two objects match; only their handles and class names are kept
			const auto search = [&]() {
				readsUnderLock += lock.held ? 1 : 0;
				static const char* const kClasses[] = { "DiaryScript", "Quest", "Form" };
				for (const std::uint64_t handle : { 0x1111ull, 0x2222ull }) {
					lsf::PendingOwner owner;
					owner.handle = handle;
					for (const auto name : kClasses) {
						owner.classes[owner.depth++] = name;
					}
					pending.push_back(owner);
				}
			};
			// the owner read: writes down whether the lock was held while it ran
			const auto resolve = [&]() {
				for (std::size_t i = 0; i < pending.size(); ++i) {
					++ownerReads;
					ownerReadsUnderLock += lock.held ? 1 : 0;
				}
			};
			const bool ran = lsf::SearchThenResolve(lock, search, resolve);
			Check(ran && lock.taken == 1, "the lock is taken once");
			Check(readsUnderLock == 1, "the variables are read while the lock is held");
			Check(ownerReads == 2 && ownerReadsUnderLock == 0, "every owner is read, none while the lock is held");
			Check(!lock.held, "the lock is given back");
			Check(pending.size() == 2 && pending[0].depth == 3 && pending[1].handle == 0x2222, "pending owners keep handle and class chain");
		}
		{
			FakeLock   lock;
			int        steps = 0;
			lock.free = false;
			const bool ran = lsf::SearchThenResolve(lock, [&]() { ++steps; }, [&]() { ++steps; });
			Check(!ran && steps == 0 && !lock.held, "lock not taken: neither the search nor the owner read runs");
		}
		{
			// round 3: a search that throws a C++ exception gives the lock back, and the exception still reaches the caller
			FakeLock      lock;
			int           resolved = 0;
			bool          caught = false;
			volatile bool fail = true;  // read at run time, so the compiler does not call the owner read unreachable
			const auto    search = [&]() {
				if (fail) {
					throw std::runtime_error("search failed");
				}
			};
			try {
				lsf::SearchThenResolve(lock, search, [&]() { ++resolved; });
			} catch (const std::runtime_error&) {
				caught = true;
			}
			Check(lock.taken == 1 && !lock.held, "a search that throws: the lock is given back");
			Check(caught && resolved == 0, "a search that throws: the exception reaches the caller, the owner read does not run");
		}
	}

	// round 3: the source without its comments, so a comment that names a call neither fails nor passes a check. String
	// and character literals are kept as they are (a "//" inside one is not a comment).
	std::string StripComments(const std::string& a_text)
	{
		std::string out;
		out.reserve(a_text.size());
		for (std::size_t i = 0; i < a_text.size(); ++i) {
			const char c = a_text[i];
			const char next = i + 1 < a_text.size() ? a_text[i + 1] : '\0';
			if (c == '/' && next == '/') {
				while (i < a_text.size() && a_text[i] != '\n') {
					++i;
				}
				if (i < a_text.size()) {
					out += '\n';
				}
			} else if (c == '/' && next == '*') {
				const auto end = a_text.find("*/", i + 2);
				i = end == std::string::npos ? a_text.size() : end + 1;
				out += ' ';
			} else if (c == '"' || c == '\'') {
				out += c;
				for (++i; i < a_text.size() && a_text[i] != c && a_text[i] != '\n'; ++i) {
					out += a_text[i];
					if (a_text[i] == '\\' && i + 1 < a_text.size()) {
						out += a_text[++i];
					}
				}
				if (i < a_text.size()) {
					out += a_text[i];
				}
			} else {
				out += c;
			}
		}
		return out;
	}

	// where a_pattern first matches at or after a_from (npos = nowhere)
	std::size_t Find(const std::string& a_text, const char* a_pattern, std::size_t a_from = 0)
	{
		if (a_from >= a_text.size()) {
			return std::string::npos;
		}
		std::smatch match;
		const std::regex pattern(a_pattern);
		if (!std::regex_search(a_text.cbegin() + static_cast<std::ptrdiff_t>(a_from), a_text.cend(), match, pattern)) {
			return std::string::npos;
		}
		return a_from + static_cast<std::size_t>(match.position(0));
	}

	// from where a_from matches up to where a_to first matches after it (empty = one of them is missing)
	std::string Between(const std::string& a_text, const char* a_from, const char* a_to)
	{
		const auto from = Find(a_text, a_from);
		const auto to = from == std::string::npos ? std::string::npos : Find(a_text, a_to, from + 1);
		return to == std::string::npos ? std::string() : a_text.substr(from, to - from);
	}

	bool Has(const std::string& a_text, const char* a_pattern)
	{
		return Find(a_text, a_pattern) != std::string::npos;
	}

	// the owner reads: none may sit in a part that runs under the lock ("ReadOwner" also matches ReadOwners)
	constexpr const char* kOwnerCalls[] = { "GetTypeIDForScriptObject", "HandleIsType", "IsHandleObjectAvailable", "GetObjectForHandle",
		"GetFormEditorID", "FormLabel", "FileName", "FileChain", "handlePolicy", "ReadOwner" };

	bool NoOwnerCall(const std::string& a_part, const char* a_where)
	{
		bool clean = true;
		for (const auto call : kOwnerCalls) {
			if (Has(a_part, (std::string("\\b") + call).c_str())) {
				clean = false;
				std::printf("  %s: %s\n", a_where, call);
			}
		}
		return clean;
	}

	// round 2, made sturdier in round 3: src/Report.cpp itself, so the order the fake proves is the order the plugin
	// uses. The parts are found by their function names, not by comments: what runs under the lock (Pend, Check,
	// ScanObject and Collect, up to ReadOwner) and Scan's search step make no owner read; the owner reads sit from
	// ReadOwner on; Scan reads the owners only in its resolve step.
	void TestReportSource(const char* a_path)
	{
		std::ifstream in(a_path, std::ios::binary);
		Check(static_cast<bool>(in), "src/Report.cpp found (pass its path as the first argument)");
		if (!in) {
			return;
		}
		std::stringstream buffer;
		buffer << in.rdbuf();
		const auto source = StripComments(buffer.str());
		const auto scan = Between(source, R"(\bPend\s*\()", R"(\bvoid\s+ReadOwner\s*\()");
		const auto owners = Between(source, R"(\bvoid\s+ReadOwner\s*\()", R"(\bScanResult\s+Scan\s*\()");
		const auto scanFn = Between(source, R"(\bScanResult\s+Scan\s*\()", R"(\bHolderLine\s*\()");
		Check(!scan.empty() && !owners.empty() && !scanFn.empty(), "Report.cpp: the scan, owner and Scan parts are there");
		Check(Has(scan, R"(\bvoid\s+ScanObject\s*\()") && Has(scan, R"(\bvoid\s+Collect\s*\()"),
			"Report.cpp: ScanObject and Collect are in the part checked as under the lock");
		Check(NoOwnerCall(scan, "under the lock"), "Report.cpp: no owner read in the part that runs under the lock");
		Check(Has(owners, R"(\bGetTypeIDForScriptObject\b)") && Has(owners, R"(\bGetObjectForHandle\b)"),
			"Report.cpp: the owner reads are in the after-lock part");
		const auto isAvailable = Find(owners, R"(\bIsHandleObjectAvailable\s*\()");
		const auto getObject = Find(owners, R"(\bGetObjectForHandle\s*\()");
		Check(isAvailable != std::string::npos && getObject != std::string::npos && isAvailable < getObject,
			"Report.cpp: IsHandleObjectAvailable before GetObjectForHandle");
		const auto search = Between(scanFn, R"(\bauto\s+search\s*=)", R"(\bauto\s+resolve\s*=)");
		const auto resolve = Between(scanFn, R"(\bauto\s+resolve\s*=)", R"(\bSearchThenResolve\s*\()");
		Check(!search.empty() && NoOwnerCall(search, "in the search step"), "Report.cpp: no owner read in Scan's search step");
		Check(Has(resolve, R"(\bReadOwners\s*\()") && Has(scanFn, R"(\bSearchThenResolve\s*\(\s*lock\s*,\s*search\s*,\s*resolve\s*\))"),
			"Report.cpp: Scan reads the owners only in the step after the lock");
		Check(!Has(Between(source, R"(\bScanResult\s+Scan\s*\()", R"(\bauto\s+search\s*=)"), R"(attachedScripts\s*\.\s*size\s*\()"),
			"Report.cpp: the list size is not read before the lock");
	}
}

int main(int a_argc, char** a_argv)
{
	TestSettings();
	TestNames();
	TestText();
	TestNotice();
	TestSearchOrder();
	TestReportSource(a_argc > 1 ? a_argv[1] : LSF_REPORT_CPP);
	std::printf("%d passed, %d failed\n", g_pass, g_fail);
	return g_fail == 0 ? 0 : 1;
}
