cmake_minimum_required(VERSION 3.21)
# The DSP core and CLI build with the Makefile; this project is the window:
# a Qt6/QML app in src/gui over the same C core and the shared mmap file.
project(huruexciter-gui VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# The glue sources live in the huruverb repo. The container build mounts the
# parent directory (see bin/gui-build) and points this at the mounted copy;
# a host build falls back to the sibling path.
set(HURUVERB_GLUE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../huruverb/glue")
if(DEFINED ENV{HURUVERB_GLUE_DIR})
  set(HURUVERB_GLUE_DIR "$ENV{HURUVERB_GLUE_DIR}")
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Qml Quick QuickControls2 Test)

add_library(huruexciter_gui_core STATIC
  src/huruexciter_dsp.c
  src/huruexciter_presets.c
  src/huruexciter_shared.c
  ${HURUVERB_GLUE_DIR}/glue_shared.c
  ${HURUVERB_GLUE_DIR}/glue_spectrum.c
  src/gui/excmodel.cpp src/gui/excmodel.h
  src/gui/excengine.cpp src/gui/excengine.h
  src/gui/theme.cpp src/gui/theme.h)
target_include_directories(huruexciter_gui_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src/gui ${CMAKE_CURRENT_SOURCE_DIR}/src ${HURUVERB_GLUE_DIR})
target_link_libraries(huruexciter_gui_core PUBLIC Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::QuickControls2 m)
target_compile_options(huruexciter_gui_core PUBLIC -Wall -Wextra)
target_compile_definitions(huruexciter_gui_core PUBLIC HURUEXCITER_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

qt_add_executable(huruexciter-gui src/gui/main.cpp)
target_link_libraries(huruexciter-gui PRIVATE huruexciter_gui_core)
target_compile_definitions(huruexciter-gui PRIVATE HURUEXCITER_GUI_VERSION="${PROJECT_VERSION}")

set(qml_files Main.qml HardwarePanel.qml VuMeter.qml Knob.qml SelectorKnob.qml)
set(qml_sources "")
foreach(qml IN LISTS qml_files)
  set_source_files_properties(src/gui/${qml} PROPERTIES QT_RESOURCE_ALIAS ${qml})
  list(APPEND qml_sources src/gui/${qml})
endforeach()
qt_add_qml_module(huruexciter-gui
  URI HuruExciter
  VERSION 1.0
  RESOURCE_PREFIX /qt/qml
  OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/qml/HuruExciter
  QML_FILES ${qml_sources})

enable_testing()
add_executable(huruexciter_gui_tests tests/gui_tests.cpp)
target_link_libraries(huruexciter_gui_tests PRIVATE huruexciter_gui_core Qt6::Test)
add_test(NAME huruexciter_gui_tests COMMAND huruexciter_gui_tests)
set_tests_properties(huruexciter_gui_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(huruexciter_qml_wiring_tests tests/qml_wiring_tests.cpp)
target_link_libraries(huruexciter_qml_wiring_tests PRIVATE huruexciter_gui_core Qt6::Test Qt6::Quick)
target_compile_definitions(huruexciter_qml_wiring_tests PRIVATE HURUEXCITER_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME huruexciter_qml_wiring_tests COMMAND huruexciter_qml_wiring_tests)
set_tests_properties(huruexciter_qml_wiring_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")