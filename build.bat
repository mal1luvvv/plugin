@echo off
REM One-click local build. Needs: Visual Studio 2022 (Desktop C++), CMake, Git (all in PATH).
cmake -B build -G "Visual Studio 17 2022" -A x64 || goto :err
cmake --build build --config Release || goto :err
echo.
echo Build OK. Copying plugin to the VST3 folder...
xcopy /E /I /Y "build\BeatSampler_artefacts\Release\VST3\BeatSampler.vst3" "%CommonProgramFiles%\VST3\BeatSampler.vst3"
echo Done. In FL Studio: Options - Manage plugins - Find plugins.
pause
exit /b 0
:err
echo BUILD FAILED - send the text above to the developer.
pause
exit /b 1
