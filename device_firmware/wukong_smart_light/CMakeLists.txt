# The following lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.5)

add_compile_options(-fdiagnostics-color=always)

# Use environment variables if set; otherwise fallback to default local paths
if(NOT DEFINED ENV{RAIMAKER_PATH})
    set(ENV{RAIMAKER_PATH} "D:/esp/esp-rainmaker")
endif()
if(NOT DEFINED ENV{IDF_PATH})
    set(ENV{IDF_PATH} "D:/esp/v6.1-beta1/esp-idf")
endif()

if(NOT EXISTS "$ENV{RAIMAKER_PATH}/components")
    message(FATAL_ERROR "Please set RAIMAKER_PATH to your esp-rainmaker repository")
endif()

# Add RainMaker components and shared application components (relative paths)
set(EXTRA_COMPONENT_DIRS ${CMAKE_CURRENT_LIST_DIR}/../components/light_driver
                        ${CMAKE_CURRENT_LIST_DIR}/../components/button
                        ${CMAKE_CURRENT_LIST_DIR}/../components/app_storage
                        ${CMAKE_CURRENT_LIST_DIR}/../components/app_wifi
                        ${CMAKE_CURRENT_LIST_DIR}/../components/led_strip
                        ${CMAKE_CURRENT_LIST_DIR}/../components/qrcode
                        ${CMAKE_CURRENT_LIST_DIR}/../components/app_insights
                        $ENV{RAIMAKER_PATH}/components
                        )

set(EXCLUDE_COMPONENTS "coap" "asio")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(wukong_smart_light)
