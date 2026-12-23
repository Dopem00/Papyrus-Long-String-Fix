# Papyrus Long String Fix - SKSE plugin for Skyrim Special Edition AE (1.6.x / 1.7.x; checked on 1.7.104), SE 1.5.97 and
# VR 1.4.15 (one DLL; SE/VR patched only when the code matches the 1.5.97 bytes exactly).
# Builds against a CommonLibSSE-NG checkout (alandtse/CommonLibVR, 12.1 or newer, which reads Address Library format 5).
cmake_minimum_required(VERSION 3.24.0)
project(PapyrusLongStringFix VERSION 1.2.1 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# the shared C runtime (/MD, the Visual C++ Redistributable): a DLL with the C runtime built in takes fiber local
# storage slots, and Windows 7 and 8 have only 128 per process (1.2.0)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")

set(COMMONLIB_PATH "" CACHE PATH "Path to an alandtse/CommonLibVR checkout, 12.1 or newer")
if(NOT COMMONLIB_PATH)
	message(FATAL_ERROR "Pass -DCOMMONLIB_PATH=<CommonLibVR checkout> (see README.md, Building)")
endif()

set(ENABLE_SKYRIM_SE ON  CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_AE ON  CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_VR ON  CACHE BOOL "" FORCE)
set(BUILD_TESTS      OFF CACHE BOOL "" FORCE)
add_subdirectory("${COMMONLIB_PATH}" CommonLibSSE EXCLUDE_FROM_ALL)
include("${COMMONLIB_PATH}/cmake/CommonLibSSE.cmake")

add_commonlibsse_plugin(PapyrusLongStringFix
	NAME PapyrusLongStringFix
	AUTHOR "Dopem"
	VERSION ${PROJECT_VERSION}
	USE_ADDRESS_LIBRARY
	SOURCES src/main.cpp src/Report.cpp
)
target_precompile_headers(PapyrusLongStringFix PRIVATE src/PCH.h)
# the version resource (FileVersion / ProductVersion = project(VERSION))
configure_file(src/version.rc.in "${CMAKE_CURRENT_BINARY_DIR}/version.rc" @ONLY)
target_sources(PapyrusLongStringFix PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/version.rc")
target_compile_definitions(PapyrusLongStringFix PRIVATE SKSE_SUPPORT_XBYAK _SILENCE_ALL_MS_EXT_DEPRECATION_WARNINGS WIN32_LEAN_AND_MEAN NOMINMAX NOGDI UNICODE _UNICODE)
target_compile_options(PapyrusLongStringFix PRIVATE /permissive- /Zc:preprocessor /EHsc /utf-8 /W4 /external:W0 /wd4068 /wd4201 /wd4251 /wd4275 /Zi)
# keep the build machine's folders out of the DLL: source paths relative to the repo, the PDB by file name only
cmake_path(NATIVE_PATH CMAKE_SOURCE_DIR NORMALIZE _src_dir)
cmake_path(NATIVE_PATH COMMONLIB_PATH NORMALIZE _lib_dir)
target_compile_options(PapyrusLongStringFix PRIVATE /d1trimfile:${_src_dir} /d1trimfile:${_lib_dir})
target_compile_options(CommonLibSSE PRIVATE /d1trimfile:${_lib_dir})
# ship a .pdb so crash loggers can name our frames
target_link_options(PapyrusLongStringFix PRIVATE /DEBUG /OPT:REF /OPT:ICF /PDBALTPATH:%_PDB%)

# offline unit test (no game): the reserve logic, the shadow pool, the site check and the cave bytes
add_executable(test_longstring EXCLUDE_FROM_ALL tests/test_longstring.cpp)
target_include_directories(test_longstring PRIVATE src)
find_path(XBYAK_INCLUDE_DIR xbyak/xbyak.h REQUIRED)
target_include_directories(test_longstring PRIVATE ${XBYAK_INCLUDE_DIR})
target_compile_options(test_longstring PRIVATE /permissive- /EHsc /utf-8 /W4)

# offline unit test (no game): the ini, the names, the text start and the notice line of the report (1.2.0), and that
# no owner is read under the VM's script lock (run it with the path of src/Report.cpp, or from the repo root)
add_executable(test_report EXCLUDE_FROM_ALL tests/test_report.cpp)
target_include_directories(test_report PRIVATE src)
target_compile_options(test_report PRIVATE /permissive- /EHsc /utf-8 /W4)
