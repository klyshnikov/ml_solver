set(EXT_SRC_DIR ${CMAKE_CURRENT_SOURCE_DIR})
set(EXT_SRC_DIR ${EXT_SRC_DIR} PARENT_SCOPE)

add_subdirectory(log)
set(EXT_LOG_LIB ${EXT_LOG_LIB} PARENT_SCOPE)

add_subdirectory(techprocess_description)
set(EXT_TECHPROCESS_DESCRIPTION_LIB ${EXT_TECHPROCESS_DESCRIPTION_LIB} PARENT_SCOPE)

add_subdirectory(techprocess_reader)
set(EXT_TECHPROCESS_READER_LIB ${EXT_TECHPROCESS_READER_LIB} PARENT_SCOPE)

add_subdirectory(algebra)
set(EXT_ALGEBRA_LIB ${EXT_ALGEBRA_LIB} PARENT_SCOPE)

add_subdirectory(geometry)
set(EXT_GEOMETRY_LIB ${EXT_GEOMETRY_LIB} PARENT_SCOPE)

add_subdirectory(pattern2d)
set(EXT_PATTERN2D_LIB ${EXT_PATTERN2D_LIB} PARENT_SCOPE)

add_subdirectory(fieldsolver2d)
set(EXT_FIELDSOLVER2D_LIB ${EXT_FIELDSOLVER2D_LIB} PARENT_SCOPE)

add_subdirectory(tech_file)
set(EXT_TECH_FILE_LIB ${EXT_TECH_FILE_LIB} PARENT_SCOPE)

add_subdirectory(tech_dump)

add_subdirectory(gdstools)
set(EXT_GDSTOOLS_LIB ${EXT_GDSTOOLS_LIB} PARENT_SCOPE)

add_subdirectory(lefdeftools)
set(EXT_LEFDEFTOOLS_LIB ${EXT_LEFDEFTOOLS_LIB} PARENT_SCOPE)

add_subdirectory(liboutputs)
set(EXT_OUTPUTS_LIB ${EXT_OUTPUTS_LIB} PARENT_SCOPE)

add_subdirectory(ml_solver)
set(EXT_ML_SOLVER_LIB ${EXT_ML_SOLVER_LIB} PARENT_SCOPE)

add_subdirectory(ml_preparation)
set(EXT_ML_PREPARATION_LIB ${EXT_ML_PREPARATION_LIB} PARENT_SCOPE)

add_subdirectory(ml_generator)
set(EXT_ML_GENERATOR_LIB ${EXT_ML_GENERATOR_LIB} PARENT_SCOPE)

#apps
add_subdirectory(extruder)

add_subdirectory(box-extruder)

add_subdirectory(app_cap2d)
set(EXT_APP_CAP2D_LIB ${EXT_APP_CAP2D_LIB} PARENT_SCOPE)

add_subdirectory(design_extview)

add_subdirectory(cap2d)

add_subdirectory(fc3dplin)
set(EXT_FC3DSI ${EXT_FC3DSI} PARENT_SCOPE)

add_subdirectory(cap3d)

#pythonapps
add_subdirectory(pytools)
add_subdirectory(ict-viewer)
add_subdirectory(3dviewer)
