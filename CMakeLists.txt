# GROUVI - build único para Windows (MinGW/MSYS2) e Linux. Uma base de código, um comando:
#   cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build
# Linux:   precisa de g++, libx11-dev, libxft-dev, libopus-dev, pkg-config, cmake.
# Windows: MSYS2/MinGW-w64 (pacotes mingw-w64-x86_64-gcc, -cmake, -opus, -pkgconf, -ninja).
cmake_minimum_required(VERSION 3.16)
project(Grouvi LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(GRV_UPDATE_BASE_URL "" CACHE STRING "Pasta https com manifest.txt (o CI preenche com o seu repositório)")
set(GRV_UPDATE_PUBKEY_HEX "" CACHE STRING "Chave pública Ed25519 em hex (padrão: a de version.h)")

find_package(PkgConfig REQUIRED)
pkg_check_modules(OPUS REQUIRED opus)

# RNNoise (supressão de ruído), estático
add_library(rnnoise STATIC
  third_party/rnnoise/src/denoise.c third_party/rnnoise/src/rnn.c third_party/rnnoise/src/rnn_data.c
  third_party/rnnoise/src/pitch.c third_party/rnnoise/src/kiss_fft.c third_party/rnnoise/src/celt_lpc.c)
target_include_directories(rnnoise PRIVATE third_party/rnnoise/include third_party/rnnoise/src)
target_compile_options(rnnoise PRIVATE -O3 -w)

# Núcleo compartilhado: rede, sessão, áudio, configurações e atualizador (idêntico nas duas plataformas)
set(GRV_CORE src/core/netmon.cpp src/core/session.cpp src/core/audio_engine.cpp src/core/crypto.cpp src/core/updater.cpp)
add_library(grouvi_core STATIC ${GRV_CORE})
target_include_directories(grouvi_core PUBLIC src/core third_party/rnnoise/include ${OPUS_INCLUDE_DIRS})
if(GRV_UPDATE_BASE_URL)
  target_compile_definitions(grouvi_core PUBLIC GRV_UPDATE_BASE_URL="${GRV_UPDATE_BASE_URL}")
endif()
if(GRV_UPDATE_PUBKEY_HEX)
  target_compile_definitions(grouvi_core PUBLIC GRV_UPDATE_PUBKEY_HEX="${GRV_UPDATE_PUBKEY_HEX}")
endif()
target_compile_options(grouvi_core PRIVATE -Os -ffunction-sections -fdata-sections)

if(WIN32)
  # Só o que é do Windows: interface Win32, recursos (ícone/manifesto) e WinHTTP para atualizar.
  target_sources(grouvi_core PRIVATE src/platform/windows/updater_win.cpp)
  enable_language(RC)
  set(CMAKE_RC_COMPILE_OBJECT "<CMAKE_RC_COMPILER> -O coff -I${CMAKE_SOURCE_DIR}/src/platform/windows <SOURCE> <OBJECT>")
  add_executable(Grouvi WIN32 src/platform/windows/win_main.cpp src/platform/windows/app.rc)
  target_compile_definitions(Grouvi PRIVATE UNICODE _UNICODE)
  target_link_options(Grouvi PRIVATE -municode -static -static-libgcc -static-libstdc++ -Wl,--gc-sections -s)
  target_link_libraries(Grouvi PRIVATE grouvi_core rnnoise ${OPUS_STATIC_LIBRARIES}
    ws2_32 iphlpapi comctl32 advapi32 ole32 uuid gdi32 user32 winmm shell32 uxtheme winhttp)
  target_link_directories(Grouvi PRIVATE ${OPUS_STATIC_LIBRARY_DIRS})
  set(GRV_TARGET Grouvi)
else()
  # Só o que é do Linux: interface X11/Xft, ícone da janela e atualizador via curl/wget.
  pkg_check_modules(X11 REQUIRED x11 xft)
  target_sources(grouvi_core PRIVATE src/platform/linux/updater_posix.cpp)
  add_executable(Grouvi-linux src/platform/linux/linux_main.cpp)
  target_include_directories(Grouvi-linux PRIVATE src/platform/linux ${X11_INCLUDE_DIRS})
  target_compile_definitions(Grouvi-linux PRIVATE GRV_HAVE_ICON)
  target_link_options(Grouvi-linux PRIVATE -Wl,--gc-sections -s)
  find_library(OPUS_STATIC NAMES libopus.a PATHS ${OPUS_LIBDIR} NO_DEFAULT_PATH)
  if(OPUS_STATIC)
    target_link_libraries(Grouvi-linux PRIVATE grouvi_core rnnoise ${OPUS_STATIC} ${X11_LINK_LIBRARIES} pthread dl m)
  else()
    target_link_libraries(Grouvi-linux PRIVATE grouvi_core rnnoise ${OPUS_LINK_LIBRARIES} ${X11_LINK_LIBRARIES} pthread dl m)
  endif()
  set(GRV_TARGET Grouvi-linux)
endif()

# Testes (rode: ctest --test-dir build). Só Linux: o do atualizador sobe um servidor HTTP local.
if(NOT WIN32)
  enable_testing()
  add_executable(test_core tests/test_core.cpp)
  target_link_libraries(test_core PRIVATE grouvi_core rnnoise ${OPUS_LINK_LIBRARIES} pthread dl m)
  add_test(NAME core COMMAND test_core)
  add_executable(test_reconnect tests/test_reconnect.cpp)
  target_link_libraries(test_reconnect PRIVATE grouvi_core rnnoise ${OPUS_LINK_LIBRARIES} pthread dl m)
  add_test(NAME reconexao COMMAND test_reconnect)
  add_test(NAME updater COMMAND bash  ${CMAKE_SOURCE_DIR}/tests/run_updater_test.sh)
endif()
