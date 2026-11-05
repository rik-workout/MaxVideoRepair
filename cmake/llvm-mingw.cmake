# The compiler lives inside the project (.tools/mingw), so nothing has to be installed in the system.
get_filename_component(MR_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(MR_MINGW "${MR_ROOT}/.tools/mingw")

set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER   "${MR_MINGW}/bin/x86_64-w64-mingw32-clang.exe")
set(CMAKE_CXX_COMPILER "${MR_MINGW}/bin/x86_64-w64-mingw32-clang++.exe")
set(CMAKE_RC_COMPILER  "${MR_MINGW}/bin/x86_64-w64-mingw32-windres.exe")
set(CMAKE_FIND_ROOT_PATH "${MR_MINGW}/x86_64-w64-mingw32")
