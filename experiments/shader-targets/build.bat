@echo off
rem Local Windows build. glslang's MSVC build fails on long paths, so the
rem build folder is reached through a short drive letter (S:).
rem   build.bat <experiment dir> <empty build parent dir>
set SRC=%~1
subst S: "%~2" || exit /b 1
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
cmake -S "%SRC%" -B S:\out -G Ninja -DCMAKE_BUILD_TYPE=Release -DVCPKG_TARGET_TRIPLET=x64-windows-static -DCMAKE_TOOLCHAIN_FILE="C:\Program Files\Microsoft Visual Studio\18\Community\VC\vcpkg\scripts\buildsystems\vcpkg.cmake"
if errorlevel 1 goto fail
cmake --build S:\out
if errorlevel 1 goto fail
subst S: /D
exit /b 0
:fail
subst S: /D
exit /b 1
