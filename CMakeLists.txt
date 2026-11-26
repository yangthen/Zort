cmake_minimum_required(VERSION 3.24)
project(Zort VERSION 0.1.0 LANGUAGES CXX)

add_library(zort_core STATIC
    src/document/document.cpp
    src/markdown/syntax.cpp
    src/editor/projection.cpp
    src/editor/commands.cpp
)
target_include_directories(zort_core PUBLIC src)
target_compile_features(zort_core PUBLIC cxx_std_20)

option(ZORT_WINUI "Build the experimental WinUI 3 window controls" OFF)
if(WIN32)
    add_executable(Zort WIN32
        src/windows/main.cpp
        src/windows/editor_window.cpp
        src/windows/canvas.cpp
        src/windows/files.cpp
        src/windows/workspace.cpp
        src/windows/workspace_commands.cpp
    )
    target_link_libraries(Zort PRIVATE zort_core d2d1 dwrite d3d11 dxgi comdlg32 imm32 shell32 user32 gdi32 comctl32 ole32 uuid)
    target_compile_definitions(Zort PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
    if(ZORT_WINUI)
        if(NOT CMAKE_GENERATOR MATCHES "^Visual Studio" OR NOT CMAKE_VS_PLATFORM_NAME STREQUAL "x64")
            message(FATAL_ERROR "ZORT_WINUI requires a Visual Studio x64 generator for the Windows App SDK NuGet targets.")
        endif()
        set_property(TARGET Zort PROPERTY VS_PACKAGE_REFERENCES
            "Microsoft.WindowsAppSDK.WinUI_2.6.5;Microsoft.Windows.CppWinRT_2.0.250303.1")
        set_target_properties(Zort PROPERTIES
            VS_GLOBAL_WindowsPackageType None
            VS_GLOBAL_WindowsAppSDKSelfContained true
            VS_GLOBAL_UseWinUI true
            # C++/WinRT resolves every type in the WinUI metadata, including its WebView2 signatures.
            VS_GLOBAL_WebView2UseWinRT true
            VS_GLOBAL_RestoreProjectStyle PackageReference)
        target_sources(Zort PRIVATE src/windows/winui_shell.cpp)
        target_compile_definitions(Zort PRIVATE ZORT_WINUI)
        target_link_libraries(Zort PRIVATE windowsapp)
    endif()
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(zort_core_tests tests/core_tests.cpp)
    target_link_libraries(zort_core_tests PRIVATE zort_core)
    add_test(NAME zort_core_tests COMMAND zort_core_tests)
endif()

option(ZORT_BUILD_BENCHMARKS "Build opt-in performance measurement tools" OFF)
if(WIN32 AND ZORT_BUILD_BENCHMARKS)
    add_executable(zort_open_stages benchmarks/zort_open_stages.cpp src/windows/files.cpp)
    target_link_libraries(zort_open_stages PRIVATE zort_core dwrite comdlg32)
    target_compile_definitions(zort_open_stages PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

if(MSVC)
    foreach(target zort_core Zort zort_core_tests zort_open_stages)
        if(TARGET ${target})
            target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
        endif()
    endforeach()
endif()
