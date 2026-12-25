// Papyrus Long String Fix - SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE and NOTICE)
#pragma once
// 1.2.2: kept free of CommonLib so tests/log_test.cpp can use it.
#include <filesystem>
#include <fstream>
#include <system_error>

namespace lsf
{
	// Opens the log under its wide path and never throws. spdlog's own file sink takes a narrow path: a user name outside the
	// PC's code page throws on the way there, a file that cannot be written throws in the sink, and either one stopped the
	// whole plugin at load. Without a file the lines are dropped. Never closed: a thread may still log while the game exits
	inline std::ofstream& OpenLog(const std::filesystem::path& a_path)
	{
		std::error_code ec;
		std::filesystem::create_directories(a_path.parent_path(), ec);
		return *new std::ofstream(a_path, std::ios::binary | std::ios::trunc);
	}
}
