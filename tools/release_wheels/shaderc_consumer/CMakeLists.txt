cmake_minimum_required(VERSION 3.21)
project(datoviz_shaderc_consumer C)

find_package(datoviz CONFIG REQUIRED)
add_executable(datoviz_shaderc_consumer main.c)
target_compile_features(datoviz_shaderc_consumer PRIVATE c_std_11)
target_link_libraries(datoviz_shaderc_consumer PRIVATE datoviz::datoviz)
