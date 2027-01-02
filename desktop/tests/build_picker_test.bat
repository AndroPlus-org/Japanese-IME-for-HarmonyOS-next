@echo off
rem Build and run the tests of choosing between the first two candidates with the large model (core\picker.h). Called from build_test.bat (needs cl on the path)
rem   build_picker_test.bat live <model folder>   also runs shunti_llm.exe with the real model (desktop\build\dist must be built; not run in CI)
setlocal
set ROOT=%~dp0..\..
set CORE=%ROOT%\desktop\core
set ENG=%ROOT%\entry\src\main\cpp
set RAW=%ROOT%\entry\src\main\resources\rawfile
set OUT=%~dp0..\build\test_picker
if not exist "%OUT%" mkdir "%OUT%"
set SRC="%CORE%\text.cpp" "%CORE%\romaji.cpp" "%CORE%\store.cpp" "%CORE%\converter.cpp" "%CORE%\style.cpp" "%CORE%\composer.cpp" "%CORE%\unknown_words.cpp" "%CORE%\flow.cpp" "%CORE%\layout.cpp" "%CORE%\layout_import.cpp" "%CORE%\typo_alts.cpp" "%CORE%\datetime.cpp" "%CORE%\rephrase.cpp" "%CORE%\meanings.cpp" "%CORE%\settings.cpp" "%ENG%\engine.cpp" "%ENG%\glide.cpp" "%ENG%\glide_nn.cpp"
cl /nologo /c /O2 /EHsc /std:c++17 /utf-8 /W3 /arch:AVX2 /Fo"%OUT%\engine_avx2.obj" "%ENG%\engine_avx2.cpp" || exit /b 1
cl /nologo /O2 /MP /EHsc /std:c++17 /utf-8 /W3 /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /I"%ENG%" /Fo"%OUT%\\" /Fe"%OUT%\picker_test.exe" "%~dp0picker_test.cpp" %SRC% "%OUT%\engine_avx2.obj" || exit /b 1
"%OUT%\picker_test.exe" "%RAW%\kkc_lex.bin" "%RAW%\kkc_model.bin" "%OUT%\work" || exit /b 1
rem keeping short words in kana with live conversion
cl /nologo /O2 /MP /EHsc /std:c++17 /utf-8 /W3 /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /I"%ENG%" /Fo"%OUT%\\" /Fe"%OUT%\live_short_test.exe" "%~dp0live_short_test.cpp" %SRC% "%OUT%\engine_avx2.obj" || exit /b 1
"%OUT%\live_short_test.exe" "%RAW%\kkc_lex.bin" "%RAW%\kkc_model.bin" "%OUT%\work" || exit /b 1
rem predictions and candidates only in this fork
cl /nologo /O2 /MP /EHsc /std:c++17 /utf-8 /W3 /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /I"%ENG%" /Fo"%OUT%\\" /Fe"%OUT%\predict_fork_test.exe" "%~dp0predict_fork_test.cpp" %SRC% "%OUT%\engine_avx2.obj" || exit /b 1
"%OUT%\predict_fork_test.exe" "%RAW%\kkc_lex.bin" "%RAW%\kkc_model.bin" "%OUT%\work" || exit /b 1
rem spaces between English words, and lines that start with a middle dot
cl /nologo /O2 /MP /EHsc /std:c++17 /utf-8 /W3 /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /I"%ENG%" /Fo"%OUT%\\" /Fe"%OUT%\english_space_test.exe" "%~dp0english_space_test.cpp" %SRC% "%OUT%\engine_avx2.obj" || exit /b 1
"%OUT%\english_space_test.exe" "%RAW%\kkc_lex.bin" "%RAW%\kkc_model.bin" "%OUT%\work" "%ROOT%\desktop\data\english_words.tsv" || exit /b 1
rem extra words by field (medicine, history, anime, ...)
cl /nologo /O2 /MP /EHsc /std:c++17 /utf-8 /W3 /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS /I"%ENG%" /Fo"%OUT%\\" /Fe"%OUT%\field_words_test.exe" "%~dp0field_words_test.cpp" %SRC% "%OUT%\engine_avx2.obj" || exit /b 1
"%OUT%\field_words_test.exe" "%RAW%\kkc_lex.bin" "%RAW%\kkc_model.bin" "%OUT%\work" "%ROOT%\desktop\data\field_words.tsv" || exit /b 1
if /I not "%~1"=="live" exit /b 0
cl /nologo /O2 /MP /EHsc /std:c++17 /utf-8 /W3 /DNOMINMAX /DUNICODE /D_UNICODE /DSHUNTI_LLM_TEST /D_CRT_SECURE_NO_WARNINGS /I"%ENG%" /Fo"%OUT%\\" /Fe"%OUT%\llm_client_test.exe" "%~dp0llm_client_test.cpp" "%ROOT%\desktop\windows\llm_client.cpp" %SRC% "%OUT%\engine_avx2.obj" ole32.lib shell32.lib || exit /b 1
"%OUT%\llm_client_test.exe" "%RAW%\kkc_lex.bin" "%RAW%\kkc_model.bin" "%OUT%\work" "%ROOT%\desktop\build\dist" "%~2"
exit /b %ERRORLEVEL%
