cmake_minimum_required(VERSION 3.20)

project(BookVoice VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(MSVC)
    add_compile_options(/utf-8 /MP /W4 /wd4100 /wd4244 /wd4267 /wd4996)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
endif()

set(PDFIUM_DIR "${CMAKE_SOURCE_DIR}/3rd/pdfium")
set(MINIZ_DIR "${CMAKE_SOURCE_DIR}/3rd/miniz")

# ---------- 解析核心库 ----------
add_library(BookVoiceCore STATIC
    src/util.cpp
    src/image_util.cpp
    src/document.cpp
    src/md_parser.cpp
    src/html_parser.cpp
    src/epub_reader.cpp
    src/pdf_reader.cpp
    src/config.cpp
    src/file_assoc.cpp
    src/voice_name.cpp
)

target_include_directories(BookVoiceCore PUBLIC
    "${CMAKE_SOURCE_DIR}/src"
    "${MINIZ_DIR}"
    "${PDFIUM_DIR}/include"
)

target_sources(BookVoiceCore PRIVATE
    "${MINIZ_DIR}/miniz.c"
    "${MINIZ_DIR}/miniz_tdef.c"
    "${MINIZ_DIR}/miniz_tinfl.c"
    "${MINIZ_DIR}/miniz_zip.c"
)
set_source_files_properties(
    "${MINIZ_DIR}/miniz.c"
    "${MINIZ_DIR}/miniz_tdef.c"
    "${MINIZ_DIR}/miniz_tinfl.c"
    "${MINIZ_DIR}/miniz_zip.c"
    PROPERTIES COMPILE_OPTIONS "/w"
)

target_link_libraries(BookVoiceCore PUBLIC "${PDFIUM_DIR}/lib/pdfium.dll.lib" advapi32 shell32 windowscodecs ole32)

# 让可执行文件旁边始终有 pdfium.dll
function(bookvoice_copy_runtime target)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${PDFIUM_DIR}/pdfium.dll"
            "$<TARGET_FILE_DIR:${target}>/pdfium.dll"
    )
endfunction()

# ---------- 单元测试（控制台） ----------
if(EXISTS "${CMAKE_SOURCE_DIR}/test/tests_main.cpp")
    add_executable(BookVoiceTests test/tests_main.cpp)
    target_link_libraries(BookVoiceTests PRIVATE BookVoiceCore)
    bookvoice_copy_runtime(BookVoiceTests)
endif()

# ---------- 主程序 ----------
if(EXISTS "${CMAKE_SOURCE_DIR}/src/app.cpp")
    add_executable(BookVoice WIN32
        src/main.cpp
        src/app.cpp
        src/layout.cpp
        src/tts.cpp
        src/eink.cpp
        resources/BookVoice.rc
    )
    target_link_libraries(BookVoice PRIVATE
        BookVoiceCore
        d2d1
        dwrite
        sapi
        winmm
        runtimeobject
        ole32
        oleaut32
        user32
        gdi32
        shell32
        comdlg32
        shlwapi
        advapi32
        dwmapi
        uxtheme
        windowscodecs
        dxva2
    )
    bookvoice_copy_runtime(BookVoice)

    # 构建后同步到 dist 与 release（RelWithDebInfo / Release）。
    add_custom_command(TARGET BookVoice POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_SOURCE_DIR}/dist"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:BookVoice>" "${CMAKE_SOURCE_DIR}/dist/BookVoice.exe"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PDFIUM_DIR}/pdfium.dll" "${CMAKE_SOURCE_DIR}/dist/pdfium.dll"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_SOURCE_DIR}/release"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:BookVoice>" "${CMAKE_SOURCE_DIR}/release/BookVoice.exe"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PDFIUM_DIR}/pdfium.dll" "${CMAKE_SOURCE_DIR}/release/pdfium.dll"
    )
endif()