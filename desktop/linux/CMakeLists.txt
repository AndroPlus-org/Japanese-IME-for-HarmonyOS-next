# Linux 版 (Fcitx5 の入力メソッドのアドオン)。変換は Windows 版と同じ共通部分 (desktop/core) と変換エンジン (entry/src/main/cpp/engine.cpp)。
#   cmake -B build -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_BUILD_TYPE=Release && cmake --build build -j && sudo cmake --install build
# 辞書とモデル (entry/src/main/resources/rawfile/kkc_*.bin) は share/shunti-ime に入る (python tools/fetch_ai_assets.py で取得)。
cmake_minimum_required(VERSION 3.16)
project(fcitx5-shunti VERSION 1.0.4.4 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)   # Fcitx5 5.1 の見出し (std::span など) が C++20 を要る
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Fcitx5Core REQUIRED)
find_package(Fcitx5Utils REQUIRED)
find_package(Fcitx5Module REQUIRED COMPONENTS Clipboard Notifications)
find_package(Threads REQUIRED)
include(GNUInstallDirs)

set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)
set(CORE ${ROOT}/desktop/core)

add_library(shunti MODULE
  src/shunti.cpp src/services.cpp ${CORE}/clip_rules.cpp
  ${CORE}/text.cpp ${CORE}/romaji.cpp ${CORE}/store.cpp ${CORE}/settings.cpp ${CORE}/converter.cpp ${CORE}/style.cpp ${CORE}/release_info.cpp ${CORE}/composer.cpp ${CORE}/unknown_words.cpp ${CORE}/flow.cpp ${CORE}/layout.cpp ${CORE}/layout_import.cpp ${CORE}/typo_alts.cpp ${CORE}/datetime.cpp ${CORE}/rephrase.cpp ${CORE}/meanings.cpp
  ${ROOT}/entry/src/main/cpp/engine.cpp ${ROOT}/entry/src/main/cpp/glide.cpp ${ROOT}/entry/src/main/cpp/glide_nn.cpp)
target_include_directories(shunti PRIVATE ${ROOT}/entry/src/main/cpp)
target_link_libraries(shunti PRIVATE Fcitx5::Core Fcitx5::Module::Clipboard Fcitx5::Module::Notifications Threads::Threads)
target_compile_definitions(shunti PRIVATE SHUNTI_VERSION="${PROJECT_VERSION}")
set_target_properties(shunti PROPERTIES PREFIX "")

configure_file(shunti-addon.conf.in ${CMAKE_CURRENT_BINARY_DIR}/shunti-addon.conf @ONLY)
install(TARGETS shunti DESTINATION "${FCITX_INSTALL_ADDONDIR}")
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/shunti-addon.conf RENAME shunti.conf DESTINATION "${FCITX_INSTALL_PKGDATADIR}/addon")
install(FILES shunti.conf DESTINATION "${FCITX_INSTALL_PKGDATADIR}/inputmethod")
# キー配列の表 (Windows 版と同じ desktop/layouts/*.bnz と、ローマ字系は *.txt)
file(GLOB LAYOUTS ${ROOT}/desktop/layouts/*.bnz ${ROOT}/desktop/layouts/*.txt)
install(FILES ${LAYOUTS} DESTINATION "${CMAKE_INSTALL_DATADIR}/shunti-ime/layouts")
# ユーザー辞書の編集 (shunti-ime-dict、Qt。Fcitx5 の設定アプリと同じ Qt 6)
find_package(Qt6 REQUIRED COMPONENTS Widgets)
add_executable(shunti-ime-dict src/dict_app.cpp src/extra_ui.cpp ${CORE}/store.cpp ${CORE}/text.cpp
  ${CORE}/backup.cpp ${CORE}/clip_rules.cpp ${CORE}/flow.cpp ${CORE}/style.cpp ${CORE}/unknown_words.cpp)   # 同期・バックアップ・クリップボードの規則の画面
target_link_libraries(shunti-ime-dict PRIVATE Qt6::Widgets Fcitx5::Utils)
target_compile_definitions(shunti-ime-dict PRIVATE QT_NO_KEYWORDS)   # Qt の slots などの語を、共通部分 (dict_sync.h) の変数の名前とぶつけない
set_source_files_properties(${CORE}/backup.cpp PROPERTIES COMPILE_OPTIONS "-std=c++17")   # u8string が C++20 では別の型になる
install(TARGETS shunti-ime-dict DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(FILES shunti-ime-dict.desktop DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
# 設定の画面のボタン (辞書のフォルダを開く)
install(PROGRAMS tools/shunti-ime-open DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(FILES icons/shunti-ime.png DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/64x64/apps")
# ライセンスの表記は Windows 版と同じもの (見出しだけ Linux 版に)
file(READ ${ROOT}/desktop/windows/LICENSE.txt LICENSE_TEXT)
string(REPLACE "(Windows 版)" "(Linux 版)" LICENSE_TEXT "${LICENSE_TEXT}")
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/copyright "${LICENSE_TEXT}")
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/copyright README.md DESTINATION "${CMAKE_INSTALL_DATADIR}/doc/fcitx5-shunti")
foreach(f kkc_lex.bin kkc_model.bin kkc_variants.tsv kkc_register.bin kkc_synonyms.tsv kkc_proof.tsv kkc_homophones.tsv)
  if(EXISTS ${ROOT}/entry/src/main/resources/rawfile/${f})
    install(FILES ${ROOT}/entry/src/main/resources/rawfile/${f} DESTINATION "${CMAKE_INSTALL_DATADIR}/shunti-ime")
  else()
    message(WARNING "${f} がありません (python tools/fetch_ai_assets.py で取得してください)。変換はできません")
  endif()
endforeach()
# 英語の予測の語の一覧
install(FILES ${ROOT}/desktop/data/english_words.tsv DESTINATION "${CMAKE_INSTALL_DATADIR}/shunti-ime")
# 意味の表示・同じ読みの語の選び直し・近くの駅と市区町村の表・分野別の追加辞書 (Windows 版と同じもの。無ければ、その機能だけ使えない)
foreach(f kkc_meanings.tsv kkc_context.bin near_places.tsv field_words.tsv)
  if(EXISTS ${ROOT}/desktop/data/${f})
    install(FILES ${ROOT}/desktop/data/${f} DESTINATION "${CMAKE_INSTALL_DATADIR}/shunti-ime")
  else()
    message(WARNING "desktop/data/${f} がありません")
  endif()
endforeach()
# 軽量・高精度の変換モデル (設定で選ぶ。無ければ標準だけ)
foreach(f kkc_model_light.bin)
  if(EXISTS ${ROOT}/models/${f})
    install(FILES ${ROOT}/models/${f} DESTINATION "${CMAKE_INSTALL_DATADIR}/shunti-ime")
  endif()
endforeach()

# .deb (Debian・Ubuntu 向け): cpack -G DEB
set(CPACK_PACKAGE_NAME "fcitx5-shunti")
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_PACKAGE_CONTACT "AndroPlus-org")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "SPlus IME: AI kana-kanji conversion (shuntelligence) for Fcitx5")
# 依存は手で書く (dpkg-shlibdeps に任せると Qt が t64 の名前だけになり、Ubuntu 26.04・Debian sid では
# libqt6gui6・libqt6widgets6 に名前が戻ったので入らない。issue #95・#99)。中身は 24.04 で shlibdeps が出した物と同じ
set(CPACK_DEBIAN_PACKAGE_DEPENDS "fcitx5, libc6 (>= 2.34), libfcitx5config6 (>= 5.1.7), libfcitx5core7 (>= 5.1.7), libfcitx5utils2 (>= 5.1.7), libgcc-s1 (>= 3.0), libqt6core6t64 (>= 6.4.0) | libqt6core6 (>= 6.4.0), libqt6gui6t64 (>= 6.1.2) | libqt6gui6 (>= 6.1.2), libqt6widgets6t64 (>= 6.3.0) | libqt6widgets6 (>= 6.3.0), libstdc++6 (>= 13.1)")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS OFF)
# クリップボードの書き換え (wl-clipboard・xclip) と、いる場所の自動取得 (geoclue-2.0) に使う。無くても、ほかの機能は動く
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "wl-clipboard, xclip")
set(CPACK_DEBIAN_PACKAGE_SUGGESTS "geoclue-2.0")
set(CPACK_DEBIAN_PACKAGE_SECTION "utils")
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
include(CPack)
