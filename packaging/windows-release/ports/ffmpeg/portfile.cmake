# Use the LGPL shared build for the optional Windows release build.
set(package "ffmpeg-n8.1.4-43-gfc652537fd-win64-lgpl-shared-8.1.zip")
vcpkg_download_distfile(archive
    URLS "https://github.com/FFmpeg-Builds/FFmpeg-Builds/releases/download/autobuild-2026-12-18-12-47/${package}"
    FILENAME "${package}"
    SHA512 5f07f38c20380cf8fa79deadb1978071dab9453933df06641d4e8fde2734754cbf5cd4c49062a01a76817906e6d75f0b3466e65f2bad14d9f44a2c10a2a650ab)
vcpkg_extract_source_archive(src ARCHIVE "${archive}")
file(INSTALL "${src}/include/" DESTINATION "${CURRENT_PACKAGES_DIR}/include")
file(INSTALL "${src}/lib/" DESTINATION "${CURRENT_PACKAGES_DIR}/lib" FILES_MATCHING PATTERN "*.lib")
file(INSTALL "${src}/bin/" DESTINATION "${CURRENT_PACKAGES_DIR}/bin" FILES_MATCHING PATTERN "*.dll")
file(INSTALL "${src}/bin/ffmpeg.exe" DESTINATION "${CURRENT_PACKAGES_DIR}/tools/ffmpeg")
vcpkg_copy_tool_dependencies("${CURRENT_PACKAGES_DIR}/tools/ffmpeg")
vcpkg_install_copyright(FILE_LIST "${src}/LICENSE.txt")
