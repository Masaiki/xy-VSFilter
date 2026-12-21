cmake_minimum_required(VERSION 3.20)
project(baseclasses LANGUAGES CXX)

file(GLOB sources "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
list(REMOVE_ITEM sources "${CMAKE_CURRENT_SOURCE_DIR}/stdafx.cpp")
add_library(strmbase STATIC ${sources})
target_compile_definitions(strmbase PRIVATE
    UNICODE _UNICODE NOMINMAX WINVER=0x0601 _WIN32_WINNT=0x0601
    $<$<CONFIG:Debug>:DEBUG>
)
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    # The Win32 headers declare non-COM helpers with the __stdcall ABI.
    target_compile_options(strmbase PRIVATE /Gz /arch:IA32)
    target_compile_definitions(strmbase PRIVATE _WIN32_DCOM)
endif()

install(TARGETS strmbase ARCHIVE DESTINATION lib)
