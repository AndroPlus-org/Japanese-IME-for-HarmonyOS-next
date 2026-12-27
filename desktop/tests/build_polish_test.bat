@echo off
rem Build and run the tests of the rewriting feature (右 Ctrl の長押しの推敲). Called from build_test.bat (needs cl on the path)
setlocal
set ROOT=%~dp0..\..
set CORE=%ROOT%\desktop\core
set WIN=%ROOT%\desktop\windows
set OUT=%~dp0..\build\test_polish
if not exist "%OUT%" mkdir "%OUT%"
set OPT=/nologo /O2 /EHsc /std:c++17 /utf-8 /W3 /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /DPOLISH_DEBUG /I"%ROOT%\entry\src\main\cpp"
cl %OPT% /Fo"%OUT%\\" /Fe"%OUT%\polish_test.exe" "%~dp0polish_test.cpp" "%CORE%\text.cpp" "%CORE%\settings.cpp" "%CORE%\store.cpp" || exit /b 1
cl %OPT% /Fo"%OUT%\\" /Fe"%OUT%\polish_field_test.exe" "%~dp0polish_field_test.cpp" "%WIN%\polisher.cpp" "%WIN%\polish_field.cpp" "%WIN%\polish_client.cpp" "%WIN%\theme_ui.cpp" "%WIN%\strings.cpp" ^
  "%CORE%\text.cpp" "%CORE%\settings.cpp" "%CORE%\store.cpp" /link user32.lib gdi32.lib ole32.lib oleaut32.lib uuid.lib advapi32.lib dwmapi.lib gdiplus.lib || exit /b 1
"%OUT%\polish_test.exe" "%OUT%\work" || exit /b 1
"%OUT%\polish_field_test.exe" || exit /b 1
exit /b 0
