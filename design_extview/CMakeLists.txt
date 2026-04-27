set(EXT_DESIGN_EXTVIEW design_extview)
set(EXT_DESIGN_EXTVIEW_LIB design_extview_lib)
set(EXT_DESIGN_EXTVIEW_DIR ${CMAKE_CURRENT_SOURCE_DIR})
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -gdwarf-4")

file(GLOB _DEBUGGER_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/debugger/*.cpp")
if(_DEBUGGER_SOURCES)
    set(_DEBUGGER_DEFAULT ON)
    message(STATUS "ENABLE_DEBUGGER: debugger/ found, default ON")
else()
    set(_DEBUGGER_DEFAULT OFF)
    message(STATUS "ENABLE_DEBUGGER: debugger/ not found, default OFF")
endif()
option(ENABLE_DEBUGGER "Build with visual scan debugger" ${_DEBUGGER_DEFAULT})

# Instruct CMake to run moc automatically when needed.
set(CMAKE_AUTOMOC ON)
# Instruct CMake to run uic automatically when needed.
set(CMAKE_AUTOUIC ON)
# Instruct CMake to run ??? automatically when needed.
set(CMAKE_AUTORCC ON)

set(ENABLE_ASAN OFF)

if(ENABLE_ASAN)
    message(STATUS "Enabling Address Sanitizer...")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS_ASAN}")
    set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -fsanitize=address")

    set(ENV{ASAN_OPTIONS} "detect_leaks=1:check_initialization_order=1:symbolize=1:log_path=${CMAKE_BINARY_DIR}/asan_logs/asan")

    set(ASAN_SUPPRESS_FILE "${CMAKE_CURRENT_SOURCE_DIR}/asan_suppressions.txt")
    set(ENV{LSAN_OPTIONS} "suppressions=${ASAN_SUPPRESS_FILE}")

    message(STATUS "Example run:")
    message(STATUS "    ASAN_OPTIONS=$ENV{ASAN_OPTIONS} LSAN_OPTIONS=$ENV{LSAN_OPTIONS} ./${EXT_DESIGN_EXTVIEW}")
endif()

find_package(QT NAMES Qt5)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Widgets Qml Quick QuickControls2 OpenGL)
find_package(TCL REQUIRED)
find_package(pugixml REQUIRED)
find_package(Git QUIET)

qt5_add_resources(QML_RESOURCES ui/qml.qrc)
if(ENABLE_DEBUGGER)
    qt5_add_resources(QML_RESOURCES debugger/qml_debugger.qrc)
endif()


set(DESIGN_EXTVIEW_GIT_VERSION "unknown")

if(GIT_FOUND)

    execute_process(
        COMMAND ${GIT_EXECUTABLE} describe --tags --always --dirty --long --match "?.?.?.?"
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        OUTPUT_VARIABLE _git_describe
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
        RESULT_VARIABLE _git_res
    )
    if(_git_res EQUAL 0 AND NOT _git_describe STREQUAL "")
        set(DESIGN_EXTVIEW_GIT_VERSION "${_git_describe}")
    endif()

endif()


string(REPLACE "\"" "\\\"" DESIGN_EXTVIEW_GIT_VERSION_ESC "${DESIGN_EXTVIEW_GIT_VERSION}")

set(SOURCES
        app.cpp
        app.h
        background_worker.h
        background_worker.cpp
        color_legend.cpp
        color_legend.h
        converter_pixel_micron.h
        design_geometry.cpp
        design_geometry.h
        design_indexer_grid.cpp
        design_indexer_grid.h
        design_object.h
        design_object_builder.cpp
        design_object_builder.h
        design_object_component.cpp
        design_object_component.h
        design_object_segment.cpp
        design_object_segment.h
        design_render_style.h
        design_renderer.cpp
        design_renderer.h
        design_renderer_cached.cpp
        design_renderer_cached.h
        design_renderer_cached_policy.cpp
        design_renderer_cached_policy.h
        design_renderer_deferred.cpp
        design_renderer_deferred.h
        design_renderer_interface.h
        design_renderer_null.h
        design_renderer_selected.cpp
        design_renderer_selected.h
        draw_options.cpp
        draw_options.h
        widget_design.cpp
        widget_design.h
        widget_design_tool.h
        widget_design_tool_navigate.cpp
        widget_design_tool_navigate.h
        widget_design_tool_zoom_rect.cpp
        widget_design_tool_zoom_rect.h
        designviewwidget.cpp
        designviewwidget.h
        extractor.h
        extractor.cpp
        extract_command.cpp
        extract_command.h
        output3d_command.cpp
        output3d_command.h
        extraction_setup_command.cpp
        extraction_setup_command.h
        gui_control.h
        gui_control.cpp
        input_db_command_line_parser.cpp
        input_db_command_line_parser.h
        input_db_command.cpp
        input_db_command.h
        mainwindow.cpp
        mainwindow.h
        mainwindow.ui
        output_db_command_line_parser.cpp
        output_db_command_line_parser.h
        output_db_command.cpp
        output_db_command.h
        neighbor_context_builder.cpp
        neighbor_context_builder.h
        model_project.cpp
        model_project.h
        model_draw_options.cpp
        model_draw_options.h
        model_layers.cpp
        model_layers.h
        model_nets.cpp
        model_nets.h
        project_storage.cpp
        project_storage.h
        project_creator.cpp
        project_creator.h
        pattern_descr.cpp
        pattern_descr.h
        pattern_engine.cpp
        pattern_engine.h
        pattern_types.h
        single_wire_pattern_rule.cpp
        single_wire_pattern_rule.h
        general_stack_pattern_rule.cpp
        general_stack_pattern_rule.h
        three_wires_pattern_rule.cpp
        three_wires_pattern_rule.h
        bem_fallback_solver.cpp
        bem_fallback_solver.h
        capacitance_solver.cpp
        capacitance_solver.h
        settings.cpp
        settings.h
        sfilteredlistwidget.cpp
        sfilteredlistwidget.h
        tcl_command_line_utils.cpp
        tcl_command_line_utils.h
        tcl_command_option_validator.cpp
        tcl_command_option_validator.h
        tcl_command.cpp
        tcl_command.h
        tcl_context.h
        tcl_interpreter_guard.cpp
        tcl_interpreter_guard.h
        tcl_interpreter.cpp
        tcl_interpreter.h
        utils.cpp
        utils.h
)

if(ENABLE_DEBUGGER)
    list(APPEND SOURCES
        debugger/widget_slice_view.cpp
        debugger/widget_slice_view.h
        debugger/widget_wires_sliced_gl.cpp
        debugger/widget_wires_sliced_gl.h
        debugger/widget_slice_3d_view.cpp
        debugger/widget_slice_3d_view.h
        debugger/design_renderer_debug.cpp
        debugger/design_renderer_debug.h
        debugger/model_scan_events.cpp
        debugger/model_scan_events.h
        debugger/scan_debug_collector.cpp
        debugger/scan_debug_collector.h
    )
endif()

link_directories   (${EXT_LIB_DIR})

add_library(${EXT_DESIGN_EXTVIEW_LIB} STATIC ${SOURCES}
    three_wires_ml_pattern_rule.h three_wires_ml_pattern_rule.cpp
    one_wires_ml_pattern_rule.h one_wires_ml_pattern_rule.cpp
    two_wires_left_ml_rattern_rule.h two_wires_left_ml_rattern_rule.cpp
    two_wires_right_ml_pattern_rule.h two_wires_right_ml_pattern_rule.cpp
    four_wires_left_ml_pattern_rule.h four_wires_left_ml_pattern_rule.cpp
    four_wires_right_ml_pattern_rule.h four_wires_right_ml_pattern_rule.cpp)

if(ENABLE_DEBUGGER)
    target_compile_definitions(${EXT_DESIGN_EXTVIEW_LIB} PUBLIC ENABLE_DEBUGGER)
    target_include_directories(${EXT_DESIGN_EXTVIEW_LIB} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/debugger)
endif()

if(${QT_VERSION_MAJOR} GREATER_EQUAL 6)
    qt_add_executable(${EXT_DESIGN_EXTVIEW}
        MANUAL_FINALIZATION
        main.cpp
    )
# Define target properties for Android with Qt 6 as:
#    set_property(TARGET design_extview APPEND PROPERTY QT_ANDROID_PACKAGE_SOURCE_DIR
#                 ${CMAKE_CURRENT_SOURCE_DIR}/android)
# For more information, see https://doc.qt.io/qt-6/qt-add-executable.html#target-creation
else()
    if(ANDROID)
        add_library(${EXT_DESIGN_EXTVIEW} SHARED
            main.cpp
        )
# Define properties for Android with Qt 5 after find_package() calls as:
#    set(ANDROID_PACKAGE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/android")
    else()
        add_executable(${EXT_DESIGN_EXTVIEW}
            main.cpp
            ${QML_RESOURCES}
        )
    endif()
endif()

target_link_libraries(${EXT_DESIGN_EXTVIEW_LIB}
                        PUBLIC ${EXT_ALGEBRA_LIB}
                        PUBLIC ${EXT_GEOMETRY_LIB}
                        PUBLIC ${EXT_TECHPROCESS_READER_LIB}
                        PUBLIC ${EXT_LEFDEFTOOLS_LIB}
                        PUBLIC ${EXT_GDSTOOLS_LIB}
                        PUBLIC ${EXT_PATTERN2D_LIB}
                        PUBLIC ${EXT_FIELDSOLVER2D_LIB}
                        PUBLIC ${EXT_CAPSDB_LIB}
                        PUBLIC ${EXT_TECH_CAPS_LIB}
                        PUBLIC ${EXT_TECH_FILE_LIB}
                        PUBLIC ${EXT_OUTPUTS_LIB}
                        PUBLIC app_cap2d_lib
                        PUBLIC Qt${QT_VERSION_MAJOR}::Widgets
                        PUBLIC Qt${QT_VERSION_MAJOR}::Qml
                        PUBLIC Qt${QT_VERSION_MAJOR}::Quick
                        PUBLIC Qt${QT_VERSION_MAJOR}::QuickControls2
                        PUBLIC Qt${QT_VERSION_MAJOR}::OpenGL
                        PRIVATE ${TCL_LIBRARY}
                        PRIVATE pugixml::pugixml
                        PUBLIC ${EXT_ML_SOLVER_LIB}
)

target_link_libraries(${EXT_DESIGN_EXTVIEW} PRIVATE ${EXT_DESIGN_EXTVIEW_LIB})

target_compile_definitions(${EXT_DESIGN_EXTVIEW} PRIVATE
    DESIGN_EXTVIEW_VERSION="${DESIGN_EXTVIEW_GIT_VERSION_ESC}"
)

target_compile_definitions(${EXT_DESIGN_EXTVIEW_LIB} PRIVATE
    DESIGN_EXTVIEW_VERSION="${DESIGN_EXTVIEW_GIT_VERSION_ESC}"
)
if (APPLE OR WIN32)
    # Qt for iOS sets MACOSX_BUNDLE_GUI_IDENTIFIER automatically since Qt 6.1.
    # If you are developing for iOS or macOS you should consider setting an
    # explicit, fixed bundle identifier manually though.
    if(${QT_VERSION} VERSION_LESS 6.1.0)
      set(BUNDLE_ID_OPTION MACOSX_BUNDLE_GUI_IDENTIFIER com.example.design_extview)
    endif()
    set_target_properties(${EXT_DESIGN_EXTVIEW} PROPERTIES
        ${BUNDLE_ID_OPTION}
        MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
        MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
        MACOSX_BUNDLE TRUE
        WIN32_EXECUTABLE TRUE
    )
endif()

include_directories(${CMAKE_CURRENT_SOURCE_DIR}
               ${EXT_SRC_DIR}
               ${EXT_FIELDSOLVER2D_LIB_DIR}
               ${EXT_APP_CAP2D_DIR}
               ${EXT_CAPSDB_LIBDIR}
               ${EXT_ICTFILE_READER_LIB_DIR}
)

include_directories(SYSTEM ${EXT_3RDPARTY_DIR}
                    PRIVATE ${TCL_INCLUDE_PATH})

include(GNUInstallDirs)
install(TARGETS ${EXT_DESIGN_EXTVIEW})

if(QT_VERSION_MAJOR EQUAL 6)
    qt_finalize_executable(${EXT_DESIGN_EXTVIEW})
endif()

add_subdirectory(test)

