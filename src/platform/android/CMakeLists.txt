# Compiled into the shared library itself (not dosboxcommon) so the JNI entry
# points are always kept by the linker
target_sources(dosbox PRIVATE android.cpp)

find_library(ANDROID_LOG_LIBRARY log REQUIRED)
target_link_libraries(dosbox PRIVATE ${ANDROID_LOG_LIBRARY})

# SDL is linked statically; keep its JNI entry point, which Java needs when it
# loads libmain.so
target_link_options(dosbox PRIVATE "-Wl,--undefined=JNI_OnLoad")
