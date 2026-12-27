cmake_minimum_required(VERSION 3.21)
project(ppe LANGUAGES CXX RC)

add_library(ppe_design STATIC design.cpp drawing.cpp)
target_compile_features(ppe_design PUBLIC cxx_std_20)
target_link_libraries(ppe_design PUBLIC windowsapp)

add_executable(ppe main.cpp)
target_link_libraries(ppe PRIVATE ppe_design)

add_executable(ppe_gui WIN32 viewer.cpp viewer.rc session.cpp)
target_link_libraries(ppe_gui PRIVATE ppe_design d2d1 dwrite ole32 shell32 shcore)

foreach(target IN ITEMS ppe_design ppe ppe_gui)
    target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/W4;/EHsc;/utf-8>)
endforeach()
