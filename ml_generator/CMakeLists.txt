set(EXT_ML_GENERATOR ml_generator)
set(EXT_ML_GENERATOR_LIB ml_generator_lib)
set(EXT_ML_GENERATOR_LIB ${EXT_ML_GENERATOR_LIB} PARENT_SCOPE)

set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -gdwarf-4")

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Core)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Core)
find_package(pugixml REQUIRED)

set(SOURCES
    generator.cpp
)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${EXT_SRC_DIR}
)

link_directories(${EXT_LIB_DIR})

add_library(${EXT_ML_GENERATOR_LIB} STATIC ${SOURCES}
    main.cpp)

target_link_libraries(${EXT_ML_GENERATOR_LIB}
    PUBLIC
        ${EXT_ALGEBRA_LIB}
        ${EXT_GEOMETRY_LIB}
        ${EXT_TECHPROCESS_DESCRIPTION_LIB}
        ${EXT_TECHPROCESS_READER_LIB}
        ${EXT_PATTERN2D_LIB}
        ${EXT_FIELDSOLVER2D_LIB}
        ${EXT_TECH_CAPS_LIB}
        ${EXT_TECH_FILE_LIB}
        Qt${QT_VERSION_MAJOR}::Core
    PRIVATE
        pugixml::pugixml
)

add_executable(${EXT_ML_GENERATOR} main.cpp)

target_link_libraries(${EXT_ML_GENERATOR}
    ${EXT_ML_GENERATOR_LIB}
)

set_target_properties(${EXT_ML_GENERATOR} PROPERTIES
    DEBUG_POSTFIX ${CMAKE_DEBUG_POSTFIX}
)

install(TARGETS ${EXT_ML_GENERATOR})
