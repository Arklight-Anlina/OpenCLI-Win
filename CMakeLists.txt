cmake_minimum_required(VERSION 3.20)
project(OpenCLI VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT WIN32)
    message(FATAL_ERROR "OpenCLI targets Windows 10 and newer.")
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(OPENCLI_SOURCES
    src/utf8.cpp
    src/pathutil.cpp
    src/theme.cpp
    src/markdown.cpp
    src/jsonfmt.cpp
    src/lexer.cpp
    src/parser.cpp
    src/builtins.cpp
    src/builtins_text.cpp
    src/process.cpp
    src/runtime.cpp
    src/completion.cpp
)

add_library(opencli_core SHARED ${OPENCLI_SOURCES})
target_include_directories(opencli_core
    PUBLIC  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_definitions(opencli_core PRIVATE OPENCLI_BUILDING UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(opencli_core PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(opencli_core PRIVATE)
set_target_properties(opencli_core PROPERTIES
    OUTPUT_NAME "opencli_core"
    PREFIX ""
    CXX_VISIBILITY_PRESET hidden
    DEFINE_SYMBOL "opencli_core_EXPORTS")

add_executable(ocl src/cli.cpp src/line_editor.cpp src/utf8.cpp src/pathutil.cpp src/theme.cpp)
target_include_directories(ocl PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_definitions(ocl PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(ocl PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(ocl PRIVATE opencli_core shell32)
set_target_properties(ocl PROPERTIES OUTPUT_NAME "ocl" PREFIX "")

# Make sure the DLL sits next to ocl.exe in every configuration.
add_custom_command(TARGET ocl POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:opencli_core> $<TARGET_FILE_DIR:ocl>)

include(CTest)
if(BUILD_TESTING)
    add_executable(opencli_tests tests/test_main.cpp)
    target_include_directories(opencli_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_compile_definitions(opencli_tests PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_compile_options(opencli_tests PRIVATE -Wall -Wextra -Wpedantic)
    target_link_libraries(opencli_tests PRIVATE opencli_core)
    add_test(NAME opencli_core_tests COMMAND opencli_tests)
    set_tests_properties(opencli_core_tests PROPERTIES
        ENVIRONMENT "OPENCLI_TEST_EXE=$<TARGET_FILE:ocl>")
endif()

install(TARGETS ocl opencli_core
        RUNTIME DESTINATION bin
        LIBRARY DESTINATION bin)
install(DIRECTORY examples/ DESTINATION share/opencli/examples)
install(FILES README.md DESTINATION share/opencli)
