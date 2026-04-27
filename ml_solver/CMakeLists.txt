cmake_minimum_required(VERSION 3.18)
project(mlsolver LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(EXT_ML_SOLVER_LIB ml_solver_lib)
set(EXT_ML_SOLVER_LIB ${EXT_ML_SOLVER_LIB} PARENT_SCOPE)

# Если Torch_DIR не передали снаружи, пробуем стандартный путь: ~/libtorch
if(NOT Torch_DIR)
    set(_DEFAULT_TORCH_DIR "$ENV{HOME}/libtorch/share/cmake/Torch")
    if(EXISTS "${_DEFAULT_TORCH_DIR}/TorchConfig.cmake")
        set(Torch_DIR "${_DEFAULT_TORCH_DIR}" CACHE PATH "Path to TorchConfig.cmake directory")
    endif()
endif()

find_package(Torch REQUIRED)

add_library(${EXT_ML_SOLVER_LIB} SHARED
    solver.h
    solver.cpp
)

target_include_directories(${EXT_ML_SOLVER_LIB}
    PUBLIC
        ${EXT_SRC_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${TORCH_INCLUDE_DIRS}
)

target_link_libraries(${EXT_ML_SOLVER_LIB}
    PRIVATE
        ${TORCH_LIBRARIES}
    PUBLIC
        ${EXT_ALGEBRA_LIB}
        ${EXT_TECH_CAPS_LIB}
        ${EXT_GEOMETRY_LIB}
        ${EXT_PATTERN2D_LIB}
)

install(TARGETS ${EXT_ML_SOLVER_LIB})
