# tiles_skel — Khung giao dien tiles (GD2), Metalio E-Ink 4 Plus
cmake_minimum_required(VERSION 3.22)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(MINIMAL_BUILD ON)
project(tiles_skel)
