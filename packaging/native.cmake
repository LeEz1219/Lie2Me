# Windows x64 and macOS arm64 use native Qt deployment tools. Stage only
# catalogue entries, never a developer's private model or settings directory.
include(GNUInstallDirs)
get_filename_component(media_prefix "${FFMPEG_INCLUDE_DIR}" DIRECTORY)
find_program(FFMPEG_EXECUTABLE ffmpeg HINTS "${media_prefix}/tools/ffmpeg" "${media_prefix}/bin" REQUIRED)
file(REAL_PATH "${FFMPEG_EXECUTABLE}" FFMPEG_EXECUTABLE)
if(APPLE)
  find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)
  set_target_properties(lie2me PROPERTIES
    OUTPUT_NAME Lie2Me MACOSX_BUNDLE TRUE
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_LIST_DIR}/Info.plist.in")
  install(TARGETS lie2me BUNDLE DESTINATION .)
  set(contents "Lie2Me.app/Contents")
  set(assets "${contents}/Resources")
  install(DIRECTORY "${INFERENCE_ROOT}/lib/" DESTINATION "${contents}/Frameworks"
          FILES_MATCHING PATTERN "*.dylib")
  install(PROGRAMS "${FFMPEG_EXECUTABLE}" DESTINATION "${contents}/MacOS" RENAME ffmpeg)
  # Scan the capture helper as well as the app for Homebrew shared libraries.
  qt_generate_deploy_script(TARGET lie2me OUTPUT_SCRIPT deploy CONTENT [[
    qt_deploy_runtime_dependencies(
      EXECUTABLE "Lie2Me.app"
      ADDITIONAL_EXECUTABLES "Lie2Me.app/Contents/MacOS/ffmpeg")
  ]])
else()
  set_target_properties(lie2me PROPERTIES WIN32_EXECUTABLE TRUE OUTPUT_NAME Lie2Me)
  configure_file(packaging/version.rc.in generated/version.rc @ONLY)
  target_sources(lie2me PRIVATE packaging/lie2me.manifest "${PROJECT_BINARY_DIR}/generated/version.rc")
  install(TARGETS lie2me RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
  set(assets ".")
  # All executables share a runtime directory. Populate it before vcpkg's
  # post-link scans, even when building only a test or refreshing the SDK.
  file(GLOB inference_dlls CONFIGURE_DEPENDS "${INFERENCE_ROOT}/bin/*.dll")
  if(NOT EXISTS "${INFERENCE_ROOT}/bin/ggml-cpu-haswell.dll")
    # The app then silently uses the portable CPU module, which is several
    # times slower for FMAE and can still pass the generous Windows limits.
    message(WARNING "${INFERENCE_ROOT} has no ggml-cpu-haswell.dll. FMAE CPU inference will use "
                    "the slow portable module. Rerun packaging/bootstrap-inference.py.")
  endif()
  add_custom_target(stage_inference
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:lie2me>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${inference_dlls} "$<TARGET_FILE_DIR:lie2me>"
    DEPENDS ${inference_dlls}
    VERBATIM)
  add_dependencies(slcore stage_inference)
  install(FILES ${inference_dlls} DESTINATION "${CMAKE_INSTALL_BINDIR}")
  install(PROGRAMS "${FFMPEG_EXECUTABLE}" DESTINATION "${CMAKE_INSTALL_BINDIR}")
  # The manifest creates a dedicated vcpkg prefix for FFmpeg, OpenSSL and JPEG.
  install(DIRECTORY "${media_prefix}/bin/" DESTINATION "${CMAKE_INSTALL_BINDIR}"
          FILES_MATCHING PATTERN "*.dll")
  qt_generate_deploy_app_script(TARGET lie2me OUTPUT_SCRIPT deploy)
endif()
install(DIRECTORY ui DESTINATION "${assets}")
install(DIRECTORY vendor/licenses DESTINATION "${assets}/vendor")
install(FILES README.md models.tsv MODELS.md AUDIO.md VISION.md REFERENCE.md VISUAL-SPEECH.md
        01-Source-Code-Deep-Dive.md 02-Source-Models.md 03-Medical-Point-of-View.md
        04-User-Guide.md 05-Accuracy-and-Testing.md 06-Build-and-Compile-Guide.md
        BENCHMARK.md PERFORMANCE.md DESTINATION "${assets}")
file(STRINGS "${PROJECT_SOURCE_DIR}/models.tsv" entries)
foreach(entry IN LISTS entries)
  string(REPLACE "\t" ";" fields "${entry}")
  list(GET fields 1 asset)
  get_filename_component(group "${asset}" DIRECTORY)
  if(EXISTS "${PROJECT_SOURCE_DIR}/models/${asset}" AND NOT IS_SYMLINK "${PROJECT_SOURCE_DIR}/models/${asset}")
    install(FILES "models/${asset}" DESTINATION "${assets}/models/${group}")
  endif()
endforeach()
install(SCRIPT "${deploy}")
if(APPLE)
  install(CODE "
    execute_process(COMMAND \"${Python3_EXECUTABLE}\" \"${CMAKE_CURRENT_LIST_DIR}/bundle-macos.py\"
                    \"\${CMAKE_INSTALL_PREFIX}/Lie2Me.app\" COMMAND_ERROR_IS_FATAL ANY)")
endif()
