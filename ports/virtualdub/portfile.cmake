vcpkg_check_linkage(ONLY_STATIC_LIBRARY)

# Last MPC-HC revision before the removal of Kasumi and system in PR #4031.
vcpkg_from_github(
    OUT_SOURCE_PATH source_path
    REPO clsid2/mpc-hc
    REF 77ce67620d8c9a06d06da4e053a27391c5e30afb
    SHA512 710b723d7f8093f97d10efd258e85a475aba0e4e133ff2fc1c502f764536e057ef2f096d8f5315359b5d9c2e80b872134ad845d7be0341b16af3d95cd5452044
    # MSVC Debug must evaluate side effects in VDVERIFY, including lock releases.
    PATCHES debug-verify.patch
)

file(COPY "${CURRENT_PORT_DIR}/CMakeLists.txt" DESTINATION "${source_path}")
vcpkg_cmake_configure(
    SOURCE_PATH "${source_path}"
    # system/h/stdafx.h uses #pragma setlocale, incompatible with MSVC /utf-8.
    NO_CHARSET_FLAG
    OPTIONS "-DYASM=${CURRENT_HOST_INSTALLED_DIR}/tools/yasm/yasm.exe"
)
vcpkg_cmake_install()

file(INSTALL "${source_path}/src/thirdparty/VirtualDub/h/vd2"
             "${source_path}/include/vd2"
     DESTINATION "${CURRENT_PACKAGES_DIR}/include"
     FILES_MATCHING PATTERN "*.h" PATTERN "source" EXCLUDE)
vcpkg_install_copyright(FILE_LIST "${source_path}/include/vd2/Copying")
