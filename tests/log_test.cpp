// Papyrus Long String Fix - SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE and NOTICE)
//
// The log file for a user name that the PC's code page does not have, and for a place that cannot be written.
// Build: cl /std:c++latest /EHsc /utf-8 tests/log_test.cpp
#include "../src/LogFile.h"

#include <cstdio>
#include <iterator>
#include <string>

int main()
{
	int        failed = 0;
	const auto expect = [&](bool a_ok, const char* a_what) {
		failed += !a_ok;
		std::printf("  %s: %s\n", a_ok ? "ok" : "FAIL", a_what);
	};
	const auto root = std::filesystem::temp_directory_path() / "PapyrusLongStringFix_log_test";
	const auto user = root / L"王小明 Жم" / "SKSE";  // Chinese, Cyrillic and Arabic: no code page but UTF-8 has all
	const auto path = user / "Test.log";
	std::error_code ec;
	std::filesystem::remove_all(root, ec);

	bool threw = false;
	try {
		(void)path.string();  // what the plugin did before 1.2.2
	} catch (const std::system_error&) {
		threw = true;
	}
	std::printf("  the narrow path %s on this PC\n", threw ? "throws" : "works");

	auto& log = lsf::OpenLog(path);
	log << "one line\n";
	log.flush();
	std::ifstream     in(path, std::ios::binary);
	const std::string text{ std::istreambuf_iterator<char>(in), {} };
	expect(log.good() && text == "one line\n", "a user name outside the code page: the log is written");

	auto& none = lsf::OpenLog(user);  // a folder is there
	none << "one line\n";
	none.flush();
	expect(!none.is_open(), "a place that cannot be written: no log, no exception");

	in.close();
	log.close();
	std::filesystem::remove_all(root, ec);
	std::printf("%d failed\n", failed);
	return failed != 0;
}
