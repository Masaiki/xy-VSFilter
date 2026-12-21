vcpkg_check_linkage(ONLY_STATIC_LIBRARY)

vcpkg_from_github(
    OUT_SOURCE_PATH source_path
    REPO v0lt/BaseClasses
    REF de6f4a9971efcd4f53b2ef94552914c5af25c638
    SHA512 6a18ee3d641e28c766daba0261f76f07f6023ea71c00d6c3b8e78d9a0b9ca537c73a632e2b13adb82428b39f2643274b355608d1a56bcf8ea4df3d045a456a50
    PATCHES guard-guid-strings.patch
)

file(COPY "${CURRENT_PORT_DIR}/CMakeLists.txt" DESTINATION "${source_path}")
vcpkg_cmake_configure(SOURCE_PATH "${source_path}")
vcpkg_cmake_install()
file(INSTALL "${source_path}/" DESTINATION "${CURRENT_PACKAGES_DIR}/include/baseclasses"
     FILES_MATCHING PATTERN "*.h")

# v0lt names both source projects in Readme.md but ships no standalone license.
vcpkg_download_distfile(samples_license
    URLS "https://raw.githubusercontent.com/microsoft/Windows-classic-samples/434f6002bdf9cf9829406c3ff2b33387982d6168/LICENSE"
    FILENAME "Windows-classic-samples-434f6002-LICENSE"
    SHA512 a896009fa129901108c94015ad30f3e1aae3f978075dcf642d1557c445f95d69710fd3619d8750e32f3a83c74b073d055355c68f445fae5f7161737d306005fb
)
vcpkg_download_distfile(mpc_be_license
    URLS "https://raw.githubusercontent.com/Aleksoid1978/MPC-BE/c963ba7120a3073b29bfb4366d48b5185078f48d/LICENSE.txt"
    FILENAME "MPC-BE-c963ba71-LICENSE.txt"
    SHA512 fd51e61dfda41bfb6d40ec386f6f5f19360ef18761cf033b9c5d1c7087c78d6160c32a6242e72a70089de7c859ad5594a8b8dd089301625a8f24551767ab244e
)
vcpkg_install_copyright(FILE_LIST "${source_path}/Readme.md" "${samples_license}" "${mpc_be_license}")
