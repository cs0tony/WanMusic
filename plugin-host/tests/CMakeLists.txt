find_package(Qt6 6.5 REQUIRED COMPONENTS Test)
# The runtime and its eraser, compiled of this directory's own sources the way
# the host builds them, so a test may hold one in its own process.
add_executable(wan_test_sourceruntime tst_sourceruntime.cpp
    ../SourceRuntime.cpp ../TypeErasure.cpp ../ts-erase.qrc)
file(GLOB HOST_WEB CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../web/*.cpp")
target_sources(wan_test_sourceruntime PRIVATE ${HOST_WEB})
target_compile_features(wan_test_sourceruntime PRIVATE cxx_std_20)
target_include_directories(wan_test_sourceruntime PRIVATE ..)
set_target_properties(wan_test_sourceruntime PROPERTIES AUTOMOC ON AUTORCC ON)
target_link_libraries(wan_test_sourceruntime PRIVATE Qt6::Test Qt6::Network WanMusicQuickJS OpenSSL::Crypto)
add_executable(wan_test_spawn_helper spawn_helper.cpp)
target_compile_features(wan_test_spawn_helper PRIVATE cxx_std_17)
add_dependencies(wan_test_sourceruntime WanMusicPluginHost wan_test_spawn_helper)
add_test(NAME source_runtime COMMAND wan_test_sourceruntime)
set_tests_properties(source_runtime PROPERTIES
    ENVIRONMENT "WAN_TEST_HOST=$<TARGET_FILE:WanMusicPluginHost>"
    TIMEOUT 600)

# The web API layer's own test: the globals against a stub HTTP server.
file(GLOB WEB_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../web/*.cpp")
add_executable(wan_test_webapi tst_webapi.cpp ${WEB_SOURCES})
target_link_libraries(wan_test_webapi PRIVATE Qt6::Test Qt6::Network WanMusicQuickJS)
target_compile_features(wan_test_webapi PRIVATE cxx_std_20)
set_target_properties(wan_test_webapi PROPERTIES AUTOMOC ON)
add_test(NAME webapi COMMAND wan_test_webapi)
set_tests_properties(webapi PROPERTIES TIMEOUT 120)

if(WIN32)
    # Keep QtTest failures visible to CTest when there is no attached console.
    set_property(TEST source_runtime webapi APPEND PROPERTY ENVIRONMENT "QT_FORCE_STDERR_LOGGING=1")
endif()
