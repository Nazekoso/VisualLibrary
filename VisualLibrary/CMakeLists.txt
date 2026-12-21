# The installer engine, shared by Visual Library, the uninstaller inside each app and the tests.
add_library(vl_core STATIC Installer/Catalog.cpp Installer/Install.cpp Downloader/Fetch.cpp)
target_compile_definitions(vl_core PRIVATE VL_REPO=L"${VL_REPO}" VL_KEY="${VL_KEY}")
target_compile_options(vl_core PRIVATE ${VL_OPTS})
target_link_libraries(vl_core PUBLIC shared winhttp bcrypt cabinet)

vl_product(Uninstall "Visual Library Uninstaller" ${V_VisualLibrary} VisualLibrary SOURCES Installer/Uninstall.cpp LIBS vl_core)

set(icons "11 RCDATA \"${CMAKE_SOURCE_DIR}/LummyVisual/Assets/app.png\"\n12 RCDATA \"${CMAKE_SOURCE_DIR}/SonataVisual/Assets/app.png\"\n13 RCDATA \"${CMAKE_SOURCE_DIR}/FramedVisual/Assets/app.png\"")
vl_product(Update "Visual Library Update" ${V_VisualLibrary} VisualLibrary SOURCES Updater/App.cpp LIBS updates EXTRA_RC "${icons}")
vl_product(VisualLibrary "Visual Library" ${V_VisualLibrary} VisualLibrary SOURCES Installer/App.cpp LIBS updates EXTRA_RC "${icons}")
