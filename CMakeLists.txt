# The following lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.5)

# The signed release number must match esp_app_desc_t.version.
set(PROJECT_VER "1" CACHE STRING "Monotonically increasing unsigned firmware release")
option(MTG_RELEASE_BUILD "Show the numbered release in the tracker UI" OFF)
if(NOT PROJECT_VER MATCHES "^[1-9][0-9]*$" OR PROJECT_VER GREATER 4294967295)
    message(FATAL_ERROR "PROJECT_VER must be a decimal release number from 1 to 4294967295")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

add_compile_options(-Wno-format)
project(lvgl_demo_v9)

# Check the SNTP reply address, port and echoed transmit timestamp before
# using the sample for TLS certificate dates. This does not authenticate NTP.
idf_component_get_property(lwip_lib lwip COMPONENT_LIB)
target_compile_definitions(${lwip_lib} PRIVATE SNTP_CHECK_RESPONSE=2)
