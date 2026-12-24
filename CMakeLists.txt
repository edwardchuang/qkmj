cmake_minimum_required(VERSION 3.14)
project(qkmj C CXX)

# 升級至現代 C17 / C++17 標準
set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 預設建置類型為 Release
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type (Debug/Release)" FORCE)
endif()

# 建置目標選項（預設全部啟用）
option(BUILD_CLIENT "Build QKMJ ncurses client (qkmj)" ON)
option(BUILD_SERVER "Build QKMJ GPS server and record tools (mjgps, mjrec)" ON)
option(BUILD_TOOLS "Build standalone CLI tools (kifu, ai_debug, sensei)" ON)
option(BUILD_TESTING "Build unit and connection tests" ON)
option(GENERATE_AGENT_VERSION "Write agent/version.py into the source tree during configure" OFF)

# 取得目前 Git Commit Hash
execute_process(
    COMMAND git rev-parse --short HEAD
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    OUTPUT_VARIABLE GIT_COMMIT_HASH
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
)

if(NOT GIT_COMMIT_HASH)
    set(GIT_COMMIT_HASH "unknown")
else()
    # 檢查工作目錄是否有未提交變更
    execute_process(
        COMMAND git diff --quiet
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        RESULT_VARIABLE IS_DIRTY
        ERROR_QUIET
    )
    if(IS_DIRTY)
        set(GIT_COMMIT_HASH "${GIT_COMMIT_HASH}-dirty")
    endif()
endif()

# 預設寫入建置目錄，避免每次執行 cmake 污染原始碼目錄；僅於顯式啟用時寫入 agent/version.py
if(GENERATE_AGENT_VERSION)
    file(WRITE "${CMAKE_SOURCE_DIR}/agent/version.py" "GIT_HASH = \"${GIT_COMMIT_HASH}\"\n")
else()
    file(WRITE "${CMAKE_BINARY_DIR}/agent_version.py" "GIT_HASH = \"${GIT_COMMIT_HASH}\"\n")
endif()

# 專案共用編譯選項與巨集（僅套用於專案自有目標，不影響第三方套件如 GoogleTest）
add_library(qkmj_project_options INTERFACE)
target_compile_options(qkmj_project_options INTERFACE
    $<$<AND:$<COMPILE_LANGUAGE:C>,$<C_COMPILER_ID:GNU,Clang,AppleClang>>:-Wall>
    $<$<AND:$<COMPILE_LANGUAGE:C>,$<C_COMPILER_ID:GNU,Clang,AppleClang>>:-Wextra>
    $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CXX_COMPILER_ID:GNU,Clang,AppleClang>>:-Wall>
    $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CXX_COMPILER_ID:GNU,Clang,AppleClang>>:-Wextra>
)
target_compile_definitions(qkmj_project_options INTERFACE
    "GIT_HASH=\"${GIT_COMMIT_HASH}\""
    $<$<CONFIG:Debug>:DEBUG>
)

# 基礎套件偵測模組
find_package(PkgConfig REQUIRED)
include(CheckIncludeFile)
include(CMakePushCheckState)

# 偵測 cJSON（共用協定層、用戶端、伺服器、工具與測試皆相依）
pkg_check_modules(CJSON REQUIRED IMPORTED_TARGET libcjson)
cmake_push_check_state(RESET)
set(CMAKE_REQUIRED_INCLUDES ${CJSON_INCLUDE_DIRS})
check_include_file("cjson/cJSON.h" HAVE_CJSON_CJSON_H)
check_include_file("cJSON.h" HAVE_CJSON_H)
cmake_pop_check_state()

set(QKMJ_CJSON_DEF "")
if(HAVE_CJSON_CJSON_H)
    set(QKMJ_CJSON_DEF HAVE_CJSON_CJSON_H)
elseif(HAVE_CJSON_H)
    set(QKMJ_CJSON_DEF HAVE_CJSON_H)
endif()

if(QKMJ_CJSON_DEF)
    target_compile_definitions(qkmj_project_options INTERFACE ${QKMJ_CJSON_DEF})
endif()

# 數學函式庫（視平台需要連結）
find_library(MATH_LIB m)
if(NOT MATH_LIB)
    set(MATH_LIB "")
endif()

# 密碼雜湊函式庫（僅伺服器需要）
if(BUILD_SERVER)
    find_library(CRYPT_LIB crypt)
    if(NOT CRYPT_LIB)
        set(CRYPT_LIB "")
    endif()
endif()

# Curses 與 CURL（僅於建置用戶端、工具或測試時偵測）
if(BUILD_CLIENT OR BUILD_TOOLS OR BUILD_TESTING)
    find_package(Curses)
    pkg_check_modules(NCURSESW IMPORTED_TARGET ncursesw)

    # 供僅需引入 qkmj.h（不直接連結 ncurses 函式庫）的工具與測試目標使用
    add_library(qkmj_curses_headers INTERFACE)
    cmake_push_check_state(RESET)
    if(NCURSESW_FOUND)
        set(CURSES_LINK_LIB PkgConfig::NCURSESW)
        target_include_directories(qkmj_curses_headers INTERFACE ${NCURSESW_INCLUDE_DIRS})
        target_compile_definitions(qkmj_curses_headers INTERFACE _XOPEN_SOURCE_EXTENDED)
        set(CMAKE_REQUIRED_INCLUDES ${NCURSESW_INCLUDE_DIRS})
    elseif(CURSES_FOUND)
        set(CURSES_LINK_LIB ${CURSES_LIBRARIES})
        target_include_directories(qkmj_curses_headers INTERFACE ${CURSES_INCLUDE_DIRS})
        set(CMAKE_REQUIRED_INCLUDES ${CURSES_INCLUDE_DIRS})
    else()
        message(FATAL_ERROR "Curses library (ncursesw or ncurses) is required when BUILD_CLIENT, BUILD_TOOLS, or BUILD_TESTING is ON.")
    endif()

    check_include_file("ncursesw/curses.h" HAVE_NCURSESW_CURSES_H)
    check_include_file("ncurses/ncurses.h" HAVE_NCURSES_NCURSES_H)
    check_include_file("ncurses/curses.h" HAVE_NCURSES_CURSES_H)
    check_include_file("ncurses.h" HAVE_NCURSES_H)
    check_include_file("curses.h" HAVE_CURSES_H)
    cmake_pop_check_state()

    if(HAVE_NCURSESW_CURSES_H)
        target_compile_definitions(qkmj_curses_headers INTERFACE HAVE_NCURSESW_CURSES_H)
    elseif(HAVE_NCURSES_NCURSES_H)
        target_compile_definitions(qkmj_curses_headers INTERFACE HAVE_NCURSES_NCURSES_H)
    elseif(HAVE_NCURSES_CURSES_H)
        target_compile_definitions(qkmj_curses_headers INTERFACE HAVE_NCURSES_CURSES_H)
    elseif(HAVE_NCURSES_H)
        target_compile_definitions(qkmj_curses_headers INTERFACE HAVE_NCURSES_H)
    elseif(HAVE_CURSES_H)
        target_compile_definitions(qkmj_curses_headers INTERFACE HAVE_CURSES_H)
    else()
        message(FATAL_ERROR "No usable curses header found.")
    endif()

    find_package(CURL REQUIRED)
endif()

# MongoDB C Driver 與 BSON（僅於建置伺服器、工具或測試時偵測）
if(BUILD_SERVER OR BUILD_TOOLS OR BUILD_TESTING)
    pkg_search_module(MONGOC REQUIRED IMPORTED_TARGET libmongoc-1.0 mongoc-1.0 mongoc2)
    pkg_search_module(BSON REQUIRED IMPORTED_TARGET libbson-1.0 bson-1.0 bson2)
endif()

# --- 共用協定靜態函式庫 (qkmj_common) ---
add_library(qkmj_common STATIC
    common/protocol.c
)

target_include_directories(qkmj_common PUBLIC
    ${CMAKE_SOURCE_DIR}/common
)

target_link_libraries(qkmj_common
    PUBLIC
        PkgConfig::CJSON
    PRIVATE
        qkmj_project_options
)

if(QKMJ_CJSON_DEF)
    target_compile_definitions(qkmj_common PUBLIC ${QKMJ_CJSON_DEF})
endif()

# --- 伺服器目標 (mjgps, mjrec) ---
if(BUILD_SERVER)
    add_executable(mjgps
        qkmjserver/mjgps.c
        qkmjserver/mongo.c
        qkmjserver/mjgps_mongo_helpers.c
        qkmjserver/user_repo.c
        qkmjserver/logger.c
        qkmjserver/session_manager.c
    )

    target_include_directories(mjgps PRIVATE
        ${CMAKE_SOURCE_DIR}/qkmjserver
    )

    target_link_libraries(mjgps PRIVATE
        qkmj_project_options
        qkmj_common
        PkgConfig::MONGOC
        PkgConfig::BSON
        PkgConfig::CJSON
        ${MATH_LIB}
        ${CRYPT_LIB}
    )

    add_executable(mjrec
        qkmjserver/mjrec.c
        qkmjserver/mongo.c
        qkmjserver/mjgps_mongo_helpers.c
        qkmjserver/user_repo.c
    )

    target_include_directories(mjrec PRIVATE
        ${CMAKE_SOURCE_DIR}/qkmjserver
    )

    target_link_libraries(mjrec PRIVATE
        qkmj_project_options
        PkgConfig::MONGOC
        PkgConfig::BSON
        PkgConfig::CJSON
    )
endif()

# --- 用戶端目標 (qkmj) ---
if(BUILD_CLIENT)
    add_executable(qkmj
        qkmjclient/ai_client.c
        qkmjclient/card.c
        qkmjclient/check.c
        qkmjclient/checkscr.c
        qkmjclient/chkmake.c
        qkmjclient/command.c
        qkmjclient/input.c
        qkmjclient/message.c
        qkmjclient/misc.c
        qkmjclient/qkmj.c
        qkmjclient/screen.c
        qkmjclient/socket.c
    )

    target_include_directories(qkmj PRIVATE
        ${CMAKE_SOURCE_DIR}/qkmjclient
    )

    target_link_libraries(qkmj PRIVATE
        qkmj_project_options
        qkmj_common
        qkmj_curses_headers
        ${CURSES_LINK_LIB}
        CURL::libcurl
        ${MATH_LIB}
    )
endif()

# --- 獨立命令列工具 (kifu, ai_debug, sensei) ---
if(BUILD_TOOLS)
    # Kifu 棋譜瀏覽工具（已移除 qkmjclient 與 mock_qkmj 相依）
    add_executable(kifu
        tools/kifu_tool.c
    )

    target_include_directories(kifu PRIVATE
        ${CMAKE_SOURCE_DIR}/qkmjserver
    )

    target_link_libraries(kifu PRIVATE
        qkmj_project_options
        PkgConfig::MONGOC
        PkgConfig::BSON
        PkgConfig::CJSON
    )

    # AI 即時除錯工具
    add_executable(ai_debug
        tools/ai_debug_tool.c
        tests/mock_qkmj.c
        qkmjclient/ai_client.c
    )

    target_include_directories(ai_debug PRIVATE
        ${CMAKE_SOURCE_DIR}/qkmjclient
    )

    target_link_libraries(ai_debug PRIVATE
        qkmj_project_options
        qkmj_common
        qkmj_curses_headers
        CURL::libcurl
    )

    # AI 互動測試工具 (Sensei)
    add_executable(sensei
        tools/ai_interactive_client.c
        tests/mock_qkmj.c
        qkmjclient/ai_client.c
    )

    target_include_directories(sensei PRIVATE
        ${CMAKE_SOURCE_DIR}/qkmjclient
    )

    target_link_libraries(sensei PRIVATE
        qkmj_project_options
        qkmj_common
        qkmj_curses_headers
        CURL::libcurl
    )
endif()

# --- 單元與整合測試 ---
if(BUILD_TESTING)
    include(FetchContent)
    FetchContent_Declare(
        googletest
        URL https://github.com/google/googletest/archive/refs/tags/v1.17.0.zip
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    # Windows 環境下避免覆寫父專案執行期函式庫設定
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)

    enable_testing()
    find_package(Threads REQUIRED)

    # AI 用戶端單元測試
    add_executable(test_ai
        tests/test_ai_client.cpp
        tests/mock_qkmj.c
        qkmjclient/ai_client.c
    )

    target_include_directories(test_ai PRIVATE
        ${CMAKE_SOURCE_DIR}/qkmjclient
    )

    target_link_libraries(test_ai PRIVATE
        qkmj_project_options
        qkmj_common
        qkmj_curses_headers
        GTest::gtest_main
        CURL::libcurl
    )

    add_test(NAME AIClientTest COMMAND test_ai)
    set_tests_properties(AIClientTest PROPERTIES LABELS "unit")

    # AI 連線測試執行檔（共用 mock_qkmj.c 模擬全域變數與 ncurses 介面）
    add_executable(conn_test
        tests/connection_test.c
        tests/mock_qkmj.c
        qkmjclient/ai_client.c
    )

    target_include_directories(conn_test PRIVATE
        ${CMAKE_SOURCE_DIR}/qkmjclient
    )

    target_link_libraries(conn_test PRIVATE
        qkmj_project_options
        qkmj_common
        qkmj_curses_headers
        CURL::libcurl
    )

    # 伺服器工作階段管理員測試
    add_executable(session_test
        tests/test_session_manager.cpp
        qkmjserver/session_manager.c
        qkmjserver/mongo.c
        qkmjserver/logger.c
        qkmjserver/mjgps_mongo_helpers.c
    )

    target_include_directories(session_test PRIVATE
        ${CMAKE_SOURCE_DIR}/qkmjserver
    )

    target_link_libraries(session_test PRIVATE
        qkmj_project_options
        GTest::gtest_main
        PkgConfig::MONGOC
        PkgConfig::BSON
        PkgConfig::CJSON
        ${MATH_LIB}
    )

    add_test(NAME SessionManagerTest COMMAND session_test)
    set_tests_properties(SessionManagerTest PROPERTIES LABELS "integration;mongo")

    # 遊戲紀錄日誌測試（test_logging.cpp 自行實作 mock send_json，故僅引入 common 標頭而不連結 qkmj_common）
    add_executable(test_logging
        tests/test_logging.cpp
        tests/mock_qkmj.c
        qkmjclient/misc.c
        qkmjclient/ai_client.c
    )

    target_include_directories(test_logging PRIVATE
        ${CMAKE_SOURCE_DIR}/qkmjclient
        ${CMAKE_SOURCE_DIR}/common
    )

    target_compile_definitions(test_logging PRIVATE LOGGING_TEST)

    target_link_libraries(test_logging PRIVATE
        qkmj_project_options
        qkmj_curses_headers
        GTest::gtest_main
        PkgConfig::CJSON
        CURL::libcurl
        ${MATH_LIB}
    )

    add_test(NAME LoggingTest COMMAND test_logging)
    set_tests_properties(LoggingTest PROPERTIES LABELS "unit")

    # 共用協定層單元測試
    add_executable(test_protocol
        tests/test_protocol.cpp
    )

    target_link_libraries(test_protocol PRIVATE
        qkmj_project_options
        qkmj_common
        GTest::gtest_main
        Threads::Threads
    )

    add_test(NAME ProtocolTest COMMAND test_protocol)
    set_tests_properties(ProtocolTest PROPERTIES LABELS "unit")

    # 麻將核心規則與台數計算單元測試
    add_executable(test_mahjong_rules
        tests/test_mahjong_rules.cpp
        tests/mock_qkmj.c
        qkmjclient/chkmake.c
        qkmjclient/check.c
    )

    target_include_directories(test_mahjong_rules PRIVATE
        ${CMAKE_SOURCE_DIR}/qkmjclient
    )

    target_link_libraries(test_mahjong_rules PRIVATE
        qkmj_project_options
        qkmj_common
        qkmj_curses_headers
        GTest::gtest_main
        ${MATH_LIB}
    )

    add_test(NAME MahjongRulesTest COMMAND test_mahjong_rules)
    set_tests_properties(MahjongRulesTest PROPERTIES LABELS "unit")
endif()
