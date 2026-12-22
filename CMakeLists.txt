cmake_minimum_required(VERSION 3.16.0)
# PlatformIO 下 src/ 会被自动当主组件；用原生 idf.py 时须显式把 src 加进组件目录
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/src")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(moink)
