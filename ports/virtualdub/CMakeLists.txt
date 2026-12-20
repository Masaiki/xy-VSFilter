cmake_minimum_required(VERSION 3.20)
project(virtualdub LANGUAGES CXX)

set(vd "${CMAKE_CURRENT_SOURCE_DIR}/src/thirdparty/VirtualDub")

# Match the source selection in the pinned Kasumi and system projects.
file(GLOB kasumi "${vd}/Kasumi/source/*.cpp")
file(GLOB system "${vd}/system/source/*.cpp")
list(REMOVE_ITEM system "${vd}/system/source/file.cpp"
                        "${vd}/system/source/filewatcher.cpp"
                        "${vd}/system/source/stdaccel.cpp")
list(APPEND system "${vd}/h/vd2/system/source/registrymemory.cpp"
                   "$<$<CONFIG:Debug>:${vd}/system/source/stdaccel.cpp>")

if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    list(FILTER kasumi EXCLUDE REGEX "_x86[.]cpp$")
    set(format win64)
    set(asm_pattern "a64_*.asm*")
else()
    list(FILTER kasumi EXCLUDE REGEX "_x64[.]cpp$")
    set(format win32)
    set(asm_pattern "a_*.asm")
endif()

add_compile_definitions(_LIB WIN32_LEAN_AND_MEAN NOMINMAX)
add_library(vd_kasumi STATIC ${kasumi})
add_library(vd_system STATIC ${system})
target_include_directories(vd_kasumi PRIVATE "${vd}/Kasumi/h" "${vd}/h")
target_include_directories(vd_system PRIVATE "${vd}/h" "${vd}/system/h")
target_compile_definitions(vd_system PRIVATE _MBCS)

function(add_assembly target directory)
    file(GLOB sources "${directory}/${asm_pattern}")
    file(GLOB includes "${directory}/*.inc")
    foreach(source IN LISTS sources)
        get_filename_component(name "${source}" NAME_WE)
        set(object "${CMAKE_CURRENT_BINARY_DIR}/${name}.obj")
        add_custom_command(
            OUTPUT "${object}"
            COMMAND "${YASM}" -f "${format}" -o "${object}" "${source}"
            WORKING_DIRECTORY "${directory}"
            DEPENDS "${source}" ${includes}
            VERBATIM
        )
        target_sources(${target} PRIVATE "${object}")
    endforeach()
endfunction()

add_assembly(vd_kasumi "${vd}/Kasumi/source")
add_assembly(vd_system "${vd}/system/source")
install(TARGETS vd_kasumi vd_system ARCHIVE DESTINATION lib)
