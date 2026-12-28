# Use the LGPL shared build for the optional Windows release build. The publisher
# keeps the last build of each month for two years, but daily builds for 14 days.
set(package "ffmpeg-n8.1.3-1018-g945159fc5b-win64-lgpl-shared-8.1.zip")
vcpkg_download_distfile(archive
    URLS "https://github.com/FFmpeg-Builds/FFmpeg-Builds/releases/download/autobuild-2026-11-30-12-45/${package}"
    FILENAME "${package}"
    SHA512 c67e150ab936b78e68b36a1bf5e8f91b7254f14201b978984dde9633a5c4d296ea311ac5e7c8b01ad5075679944db574f4915a5a1b10c3c6d3d4a9dcfa10fa3c)
vcpkg_extract_source_archive(src ARCHIVE "${archive}")
file(INSTALL "${src}/include/" DESTINATION "${CURRENT_PACKAGES_DIR}/include")
file(INSTALL "${src}/lib/" DESTINATION "${CURRENT_PACKAGES_DIR}/lib" FILES_MATCHING PATTERN "*.lib")
file(INSTALL "${src}/bin/" DESTINATION "${CURRENT_PACKAGES_DIR}/bin" FILES_MATCHING PATTERN "*.dll")
file(INSTALL "${src}/bin/ffmpeg.exe" DESTINATION "${CURRENT_PACKAGES_DIR}/tools/ffmpeg")
vcpkg_copy_tool_dependencies("${CURRENT_PACKAGES_DIR}/tools/ffmpeg")
vcpkg_install_copyright(FILE_LIST "${src}/LICENSE.txt")
