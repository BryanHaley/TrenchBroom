add_executable(TbMcpLibTest)
EMBED_UTF8_MANIFEST(TbMcpLibTest)

target_sources(TbMcpLibTest PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src/tst_McpArgs.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/tst_McpBuildUtils.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/tst_McpJson.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/tst_McpNavigation.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/tst_McpPrefabLibrary.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/tst_McpShapes.cpp
)

add_compile_definitions(CATCH_CONFIG_ENABLE_ALL_STRINGMAKERS=1)

target_link_libraries(TbMcpLibTest
  PRIVATE
    CompilerConfig
    PrecompileStdHeaders
    Catch2::Catch2WithMain
    TbMcpLib
    TbMdlTestUtilsLib
)

# Copy fixtures next to the test binary; the library is exercised through real files on
# disk, which is how it works in the running editor.
set(TEST_FIXTURE_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/fixture)
set(TEST_FIXTURE_DEST_DIR $<TARGET_FILE_DIR:TbMcpLibTest>/fixture)

add_custom_command(TARGET TbMcpLibTest POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E rm -rf "${TEST_FIXTURE_DEST_DIR}"
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${TEST_FIXTURE_SOURCE_DIR}" "${TEST_FIXTURE_DEST_DIR}"
)

include(Catch)
catch_discover_tests(TbMcpLibTest WORKING_DIRECTORY $<TARGET_FILE_DIR:TbMcpLibTest>)
