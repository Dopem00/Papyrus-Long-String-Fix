// Papyrus Long String Fix - SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE and NOTICE)
// Offline unit test, no game: the report's ini reader, names, text start and notice line (src/Report.h, 1.2.0), and
// that no owner is read while the VM's script lock is held (round 2).
//   cl /std:c++latest /EHsc /W4 /nologo /I src tests\test_report.cpp /Fe:test_report.exe && test_report.exe src\Report.cpp
#include "Report.h"

#ifndef LSF_REPORT_CPP
#	define LSF_REPORT_CPP "src/Report.cpp"
#endif

#include <cstdio>
#include <fstream>
#include <sstream>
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
	}

	std::string Between(const std::string& a_text, const std::string& a_from, const std::string& a_to)
	{
		const auto from = a_text.find(a_from);
		const auto to = from == std::string::npos ? std::string::npos : a_text.find(a_to, from);
		return to == std::string::npos ? std::string() : a_text.substr(from, to - from);
	}

	bool Has(const std::string& a_text, const char* a_what)
	{
		return a_text.find(a_what) != std::string::npos;
	}

	// round 2: src/Report.cpp itself, so the order the fake proves is the order the plugin uses. The scan part (run
	// under the lock) makes no owner read; the owner reads sit after it; Scan reads the owners only in its resolve step.
	void TestReportSource(const char* a_path)
	{
		std::ifstream in(a_path, std::ios::binary);
		Check(static_cast<bool>(in), "src/Report.cpp found (pass its path as the first argument)");
		if (!in) {
			return;
		}
		std::stringstream buffer;
		buffer << in.rdbuf();
		const auto source = buffer.str();
		const auto scan = Between(source, "// ---- the scan, under the script lock", "// ---- the owners, after the script lock");
		const auto owners = Between(source, "// ---- the owners, after the script lock", "struct ScanResult");
		const auto scanFn = Between(source, "ScanResult Scan(", "std::string HolderLine(");
		Check(!scan.empty() && !owners.empty() && !scanFn.empty(), "Report.cpp: the scan, owner and Scan parts are there");
		bool clean = true;
		for (const auto call : { "GetTypeIDForScriptObject", "HandleIsType", "IsHandleObjectAvailable", "GetObjectForHandle",
				 "GetFormEditorID", "FormLabel(", "FileChain(", "FileName(", "ReadOwner", "handlePolicy" }) {
			if (Has(scan, call)) {
				clean = false;
				std::printf("  under the lock: %s\n", call);
			}
		}
		Check(clean, "Report.cpp: no owner read in the part that runs under the lock");
		Check(Has(owners, "GetTypeIDForScriptObject") && Has(owners, "GetObjectForHandle"), "Report.cpp: the owner reads are in the after-lock part");
		const auto isAvailable = owners.find("IsHandleObjectAvailable");
		const auto getObject = owners.find("GetObjectForHandle(id");
		Check(isAvailable != std::string::npos && getObject != std::string::npos && isAvailable < getObject,
			"Report.cpp: IsHandleObjectAvailable before GetObjectForHandle");
		const auto search = Between(scanFn, "const auto search", "const auto resolve");
		const auto resolve = Between(scanFn, "const auto resolve", "SearchThenResolve(");
		Check(!search.empty() && !Has(search, "ReadOwners(") && Has(resolve, "ReadOwners(") && Has(scanFn, "SearchThenResolve(lock, search, resolve)"),
			"Report.cpp: Scan reads the owners only in the step after the lock");
		Check(!Has(Between(source, "ScanResult Scan(", "const auto search"), "attachedScripts.size()"),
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
