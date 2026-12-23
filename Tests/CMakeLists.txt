add_executable(AudioTests audio.cpp "${CMAKE_SOURCE_DIR}/SonataVisual/Source/Mixer.cpp" "${CMAKE_SOURCE_DIR}/SonataVisual/Source/Decoders.cpp" "${CMAKE_SOURCE_DIR}/SonataVisual/Source/Player.cpp" "${CMAKE_SOURCE_DIR}/SonataVisual/Source/Tags.cpp" "${CMAKE_SOURCE_DIR}/SonataVisual/Source/Lyrics.cpp")
target_link_libraries(AudioTests PRIVATE shared tp_miniaudio tp_vorbis tp_opusfile tp_taglib mfplat mfreadwrite mfuuid propsys)
target_compile_options(AudioTests PRIVATE ${VL_OPTS})

# Not "Install...": Windows asks for elevation when such a name has no manifest.
# Built only on request: an antivirus may remove this unsigned program (it downloads, copies and starts executables).
add_executable(PackageTests EXCLUDE_FROM_ALL installer.cpp)
target_link_libraries(PackageTests PRIVATE vl_core ws2_32)
target_compile_options(PackageTests PRIVATE ${VL_OPTS})

add_executable(FolderTests folders.cpp)
target_link_libraries(FolderTests PRIVATE shared)
target_compile_options(FolderTests PRIVATE ${VL_OPTS})

add_executable(EditTests edit.cpp "${CMAKE_SOURCE_DIR}/FramedVisual/Source/Edit.cpp" "${CMAKE_SOURCE_DIR}/FramedVisual/Source/Picture.cpp")
target_link_libraries(EditTests PRIVATE shared tp_jxl mscms)
target_compile_options(EditTests PRIVATE ${VL_OPTS})

# Writes to the current user's registry, only under its own made-up file types, and removes it all.
add_executable(AssocTests assoc.cpp)
target_link_libraries(AssocTests PRIVATE shared)
target_compile_options(AssocTests PRIVATE ${VL_OPTS})
