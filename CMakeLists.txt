cmake_minimum_required(VERSION 3.16)
if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  if(DEFINED ENV{VITASDK})
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "toolchain file")
  else()
    message(FATAL_ERROR "Please define VITASDK")
  endif()
endif()
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

project(AniKawaii CXX)
include("${VITASDK}/share/vita.cmake" REQUIRED)

set(VITA_APP_NAME "Ani")          # shown on the home screen, deliberately neutral
set(VITA_TITLEID "ANKW00001")
set(VITA_VERSION "01.10")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wall -Wextra -Wno-psabi -ffunction-sections -fdata-sections")
set(CMAKE_CXX_FLAGS_RELEASE "-O2")

add_executable(anikawaii
  src/main_vita.cpp src/plat_vita.cpp src/gfx_vita.cpp src/codec_vita.cpp
  src/json.cpp src/net.cpp src/api.cpp src/media.cpp src/player.cpp
  src/ui.cpp src/images.cpp src/store.cpp src/app.cpp)
target_include_directories(anikawaii PRIVATE "${VITASDK}/arm-vita-eabi/include/freetype2")
target_link_options(anikawaii PRIVATE -Wl,--gc-sections)
target_link_libraries(anikawaii
  vita2d freetype png jpeg bz2 curl mbedtls mbedx509 mbedcrypto everest p256m zstd z m
  # Whole on purpose: libstdc++ looks at a weak pthread_cancel to tell if the program has threads.
  # Without it std::mutex silently does nothing (main_vita.cpp checks this at startup).
  -Wl,--whole-archive pthread -Wl,--no-whole-archive
  SceAppMgr_stub SceAppUtil_stub SceAudio_stub SceAudiodec_stub SceCommonDialog_stub SceCtrl_stub SceDisplay_stub SceGxm_stub
  SceIofilemgr_stub SceKernelThreadMgr_stub SceKernelModulemgr_stub SceLibKernel_stub SceNet_stub SceNetCtl_stub
  ScePower_stub SceProcessmgr_stub SceRtc_stub SceSysmem_stub SceSysmodule_stub SceTouch_stub SceVideodec_stub
  ScePgf_stub ScePvf_stub)

vita_create_self(eboot.bin anikawaii UNSAFE)
vita_create_vpk(AniKawaii.vpk ${VITA_TITLEID} eboot.bin
  VERSION ${VITA_VERSION}
  NAME ${VITA_APP_NAME}
  FILE sce_sys/icon0.png sce_sys/icon0.png
  FILE sce_sys/pic0.png sce_sys/pic0.png
  FILE sce_sys/livearea/contents/bg.png sce_sys/livearea/contents/bg.png
  FILE sce_sys/livearea/contents/startup.png sce_sys/livearea/contents/startup.png
  FILE sce_sys/livearea/contents/template.xml sce_sys/livearea/contents/template.xml
  FILE assets/Nunito.ttf assets/Nunito.ttf
  FILE assets/OFL.txt assets/OFL.txt
  FILE assets/cacert.pem assets/cacert.pem)
