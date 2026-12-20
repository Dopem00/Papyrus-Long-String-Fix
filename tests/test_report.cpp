// Papyrus Long String Fix - SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE and NOTICE)
// Offline unit test, no game: the report's ini reader, names, text start and notice line (src/Report.h, 1.2.0).
//   cl /std:c++latest /EHsc /W4 /nologo /I src tests\test_report.cpp /Fe:test_report.exe && test_report.exe
#include "Report.h"

#include <cstdio>
#include <sstream>
#include <string>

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
}

int main()
{
	TestSettings();
	TestNames();
	TestText();
	TestNotice();
	std::printf("%d passed, %d failed\n", g_pass, g_fail);
	return g_fail == 0 ? 0 : 1;
}
