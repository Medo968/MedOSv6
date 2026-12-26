cmake_minimum_required(VERSION 3.5)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)

set(EXTRA_COMPONENT_DIRS
    ${CMAKE_CURRENT_SOURCE_DIR}/components/ring0_kernel
    ${CMAKE_CURRENT_SOURCE_DIR}/components/ring1_builtins
    ${CMAKE_CURRENT_SOURCE_DIR}/components/ring2_medo
    ${CMAKE_CURRENT_SOURCE_DIR}/components/ring2_medomax
    ${CMAKE_CURRENT_SOURCE_DIR}/components/web_ide
)

project(MedOS_v6)