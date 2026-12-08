cmake_minimum_required(VERSION 3.21)
project(WITStereoViewReview LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.8 REQUIRED COMPONENTS Widgets Multimedia)
get_filename_component(APP_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
add_executable(review_checks review_checks.cpp
    ${APP_ROOT}/src/dshowcapture.cpp ${APP_ROOT}/src/dshowcapture.h
    ${APP_ROOT}/src/previewdecoder.cpp ${APP_ROOT}/src/uvccontrols.cpp ${APP_ROOT}/src/videorecorder.cpp
    ${APP_ROOT}/src/serialreceiver.cpp ${APP_ROOT}/src/serialreceiver.h
    ${APP_ROOT}/src/protocols.cpp ${APP_ROOT}/src/syncpanel.cpp ${APP_ROOT}/src/syncpanel.h
    ${APP_ROOT}/src/exposureanalysis.cpp ${APP_ROOT}/src/midpointcalibration.cpp
    ${APP_ROOT}/src/telemetryplot.cpp ${APP_ROOT}/src/timestamptimeline.cpp
    ${APP_ROOT}/src/timelineevents.cpp)
target_include_directories(review_checks PRIVATE ${APP_ROOT}/src)
target_compile_definitions(review_checks PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(review_checks PRIVATE -Wall -Wextra -Wpedantic -finput-charset=UTF-8 -fexec-charset=UTF-8)
target_link_libraries(review_checks PRIVATE Qt6::Widgets Qt6::Multimedia ole32 oleaut32 strmiids uuid setupapi advapi32)
