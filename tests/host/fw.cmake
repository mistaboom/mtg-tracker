# The same manifest verifier runs on both targets. Source ESP-IDF's export.sh
# before configuring to get its pinned mbedTLS and cryptography Python module.
set(_idf "$ENV{IDF_PATH}")
if(NOT _idf)
    set(_idf "$ENV{HOME}/esp/esp-idf")
endif()
set(FW_MBEDTLS "${_idf}/components/mbedtls/mbedtls" CACHE PATH "Host mbedTLS source")
set(FW_TEST_PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/${MAIN}/fw_public.pem" CACHE FILEPATH
    "Public key for the optional real release pair replay")
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(ENABLE_PROGRAMS OFF CACHE BOOL "Build mbedTLS programs")
set(ENABLE_TESTING OFF CACHE BOOL "Build mbedTLS tests")
set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "Treat mbedTLS warnings as errors")
add_compile_definitions(MBEDTLS_KEY_EXCHANGE_ECJPAKE_ENABLED)
add_subdirectory("${FW_MBEDTLS}" fw_mbedtls EXCLUDE_FROM_ALL)

set(fixtures "${CMAKE_CURRENT_BINARY_DIR}/fw_fixtures.h")
set(http_assets "${CMAKE_CURRENT_BINARY_DIR}/https_assets")
add_custom_command(OUTPUT "${fixtures}"
    BYPRODUCTS "${http_assets}/v1.manifest" "${http_assets}/v1.bin"
               "${http_assets}/v2.manifest" "${http_assets}/v2.bin"
               "${http_assets}/wrong_board.manifest" "${http_assets}/wrong_descriptor.manifest"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/fw_fixtures.py"
            "${fixtures}" "${FW_TEST_PUBLIC}"
    DEPENDS fw_fixtures.py "${FW_TEST_PUBLIC}" VERBATIM)
add_custom_target(mtg_fw_fixtures DEPENDS "${fixtures}")
foreach(suite mtg_fw_test mtg_fw_assets)
    add_executable(${suite} test_fw.c https_tls.c ${_idf}/components/http_parser/http_parser.c
        ${MAIN}/fw_http.c ${MAIN}/fw_download.c group_sim.c ${TRANSFER}
        ${MAIN}/tracker_group.c ${MAIN}/group_shutdown.c ${MAIN}/preference.c ${MAIN}/theme_catalog.c
        ${MAIN}/fw_peer.c ${MAIN}/fw_manual.c ${MAIN}/fw_install.c ${MAIN}/fw_crypto.c)
    add_dependencies(${suite} mtg_fw_fixtures)
    target_include_directories(${suite} PRIVATE ${MAIN} "${CMAKE_CURRENT_BINARY_DIR}" "${_idf}/components/http_parser")
    target_compile_options(${suite} PRIVATE -UNDEBUG)
    target_link_libraries(${suite} PRIVATE mbedtls)
endforeach()
target_compile_definitions(mtg_fw_assets PRIVATE FW_REAL_ASSETS)
add_test(NAME mtg_fw_test COMMAND mtg_fw_test)
add_test(NAME mtg_fw_tools COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/test_fw_tools.py")
add_test(NAME mtg_release_archive COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/test_release_build.py")
add_test(NAME mtg_factory COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/test_factory.py")
add_test(NAME mtg_update_diagnostics COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/test_update_diagnostics.py")
add_test(NAME mtg_https COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/https_fixture.py"
    $<TARGET_FILE:mtg_fw_test> "${http_assets}/v1.manifest" "${http_assets}/v1.bin"
    "${http_assets}/v2.manifest" "${http_assets}/v2.bin")
set_tests_properties(mtg_https PROPERTIES TIMEOUT 180)

add_executable(mtg_fw_online test_fw_online.c ${MAIN}/fw_online.c ${MAIN}/fw_download.c)
target_include_directories(mtg_fw_online PRIVATE online_stubs stubs ${MAIN})
target_compile_options(mtg_fw_online PRIVATE -UNDEBUG)
add_test(NAME mtg_fw_online COMMAND mtg_fw_online)

# The same numeric descriptor and signed image must obey identical update
# rules in local and release builds. Only the installed label differs.
foreach(suite mtg_device_update mtg_device_update_release)
    add_executable(${suite} test_device_update.c ${MAIN}/fw_manual.c ${MAIN}/fw_peer.c
        ${MAIN}/fw_install.c ${MAIN}/fw_crypto.c)
    add_dependencies(${suite} mtg_fw_fixtures)
    target_include_directories(${suite} PRIVATE update_stubs online_stubs stubs ${MAIN}
        "${CMAKE_CURRENT_BINARY_DIR}")
    target_compile_options(${suite} PRIVATE -UNDEBUG)
    target_link_libraries(${suite} PRIVATE mbedtls)
    add_test(NAME ${suite} COMMAND ${suite} "${http_assets}/v2.bin")
endforeach()
target_compile_definitions(mtg_device_update_release PRIVATE MTG_RELEASE_BUILD=1)
