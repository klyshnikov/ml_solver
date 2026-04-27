set(EXT_ML_PREPARATION ml_preparation)
set(EXT_ML_PREPARATION_LIB ml_preparation_lib)
set(EXT_ML_PREPARATION_LIB ${EXT_ML_PREPARATION_LIB} PARENT_SCOPE)

set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -gdwarf-4" )

# Instruct CMake to run moc automatically when needed.
set(CMAKE_AUTOMOC ON)
# Instruct CMake to run uic automatically when needed.
set(CMAKE_AUTOUIC ON)

set(SOURCES
    main.cpp
)

include_directories(${CMAKE_CURRENT_SOURCE_DIR} 
                    ${EXT_SRC_DIR}
                    )

link_directories(${EXT_LIB_DIR})

add_library (${EXT_ML_PREPARATION_LIB} STATIC ${SOURCES})

target_link_libraries(${EXT_ML_PREPARATION_LIB}
    PUBLIC ${EXT_ALGEBRA_LIB}
    PUBLIC ${EXT_GEOMETRY_LIB}
    PUBLIC ${EXT_TECHPROCESS_DESCRIPTION_LIB}
    PUBLIC ${EXT_TECHPROCESS_READER_LIB}
    PUBLIC ${EXT_PATTERN2D_LIB}
    PUBLIC ${EXT_FIELDSOLVER2D_LIB}
    PUBLIC ${EXT_TECH_CAPS_LIB}
    PUBLIC ${EXT_TECH_FILE_LIB})
                       
add_executable (${EXT_ML_PREPARATION} main.cpp)

target_link_libraries(${EXT_ML_PREPARATION} ${EXT_ML_PREPARATION_LIB})
set_target_properties(${EXT_ML_PREPARATION} PROPERTIES DEBUG_POSTFIX ${CMAKE_DEBUG_POSTFIX})

install (TARGETS ${EXT_ML_PREPARATION} )
