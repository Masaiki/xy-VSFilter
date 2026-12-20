vcpkg_check_linkage(ONLY_STATIC_LIBRARY)

vcpkg_download_distfile(archive
    URLS "https://www.rarlab.com/rar/unrarsrc-${VERSION}.tar.gz"
    FILENAME "unrarsrc-${VERSION}.tar.gz"
    SHA512 f772ef9e67d4828eef1ff7270ca875e9b0447f146b9e609c50594bb46754e7cce9e7ad8c05f6c026d5ba430c110483bfbc880ad2fbd081cff7939ee5ea21a521
)
vcpkg_extract_source_archive(source_path ARCHIVE "${archive}")

# Keep upstream's RARDLL API and source list, but archive the objects into a
# static library so the filters can load RAR subtitles without a companion DLL.
vcpkg_msbuild_install(
    SOURCE_PATH "${source_path}"
    PROJECT_SUBPATH "UnRARDll.vcxproj"
    OPTIONS "/p:ConfigurationType=StaticLibrary" "/p:TargetName=unrar"
)

file(INSTALL "${source_path}/dll.hpp" DESTINATION "${CURRENT_PACKAGES_DIR}/include" RENAME unrar.h)
vcpkg_install_copyright(FILE_LIST "${source_path}/license.txt" "${source_path}/acknow.txt")
