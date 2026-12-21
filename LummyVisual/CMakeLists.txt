vl_product(LummyVisual "Lummy Visual" ${V_LummyVisual} LummyVisual SOURCES Source/App.cpp Source/Engine.cpp Source/Library.cpp LIBS updates tp_vlc)
add_custom_command(TARGET LummyVisual POST_BUILD
  COMMAND ${CMAKE_COMMAND} -DSRC=${TP}/libvlc/x64 -DDST=$<TARGET_FILE_DIR:LummyVisual> -P "${CMAKE_SOURCE_DIR}/cmake/stage_vlc.cmake" VERBATIM)
set_target_properties(LummyVisual PROPERTIES LINK_DEPENDS "${CMAKE_SOURCE_DIR}/cmake/stage_vlc.cmake")   # a change there must reach the folder
