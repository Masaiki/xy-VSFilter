vcpkg_from_github(
    OUT_SOURCE_PATH source_path
    REPO vapoursynth/vapoursynth
    REF R70
    SHA512 725d55f2d15fb93a5757bfd2c7fec0e51887c9b5ab1add95e6247d59f6bc1b057b3d08aa3b3ab10fb9988bf66d3abdebef5762d4a183e75e8b8746917d4451c5
)

file(INSTALL "${source_path}/include/VapourSynth4.h" DESTINATION "${CURRENT_PACKAGES_DIR}/include")
vcpkg_install_copyright(FILE_LIST "${source_path}/COPYING.LESSER")
