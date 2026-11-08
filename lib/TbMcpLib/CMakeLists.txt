add_library(TbMcpLib STATIC)

target_sources(TbMcpLib
  PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpArchitecture.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpArgs.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpBuildUtils.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpCommands.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpCommandsBrushes.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpCommandsArchitecture.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpCommandsBuild.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpCommandsEntities.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpCommandsDesign.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpCommandsGeometry.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpCommandsMap.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpCommandsMeta.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpCommandsNav.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpCommandsPicking.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpCommandsPrefabs.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpCommandsQuery.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpCommandsSelection.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpCommandsTexturing.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpCommandsView.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpContext.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpError.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpJson.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpNavigation.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpNodeRegistry.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpPrefabLibrary.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpProps.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpQuery.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpSerialize.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpShapes.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/McpServer.cpp

  PUBLIC FILE_SET headers TYPE HEADERS
    BASE_DIRS ${CMAKE_CURRENT_SOURCE_DIR}/include
    FILES
    ${CMAKE_CURRENT_SOURCE_DIR}/include/mcp/McpArchitecture.h
    ${CMAKE_CURRENT_SOURCE_DIR}/include/mcp/McpArgs.h
    ${CMAKE_CURRENT_SOURCE_DIR}/include/mcp/McpBuildUtils.h
    ${CMAKE_CURRENT_SOURCE_DIR}/include/mcp/McpCommands.h
    ${CMAKE_CURRENT_SOURCE_DIR}/include/mcp/McpContext.h
    ${CMAKE_CURRENT_SOURCE_DIR}/include/mcp/McpError.h
    ${CMAKE_CURRENT_SOURCE_DIR}/include/mcp/McpJson.h
    ${CMAKE_CURRENT_SOURCE_DIR}/include/mcp/McpNavigation.h
    ${CMAKE_CURRENT_SOURCE_DIR}/include/mcp/McpProps.h
    ${CMAKE_CURRENT_SOURCE_DIR}/include/mcp/McpNodeRegistry.h
    ${CMAKE_CURRENT_SOURCE_DIR}/include/mcp/McpPrefabLibrary.h
    ${CMAKE_CURRENT_SOURCE_DIR}/include/mcp/McpQuery.h
    ${CMAKE_CURRENT_SOURCE_DIR}/include/mcp/McpSerialize.h
    ${CMAKE_CURRENT_SOURCE_DIR}/include/mcp/McpShapes.h
    ${CMAKE_CURRENT_SOURCE_DIR}/include/mcp/McpServer.h
)

target_link_libraries(TbMcpLib
  PRIVATE
    CompilerConfig
    PrecompileQtHeaders
    PrecompileStdHeaders
  PUBLIC
    KdLib
    Qt6::Gui
    Qt6::Network
    TbAppLib
    TbBaseLib
    TbGlLib
    TbMdlLib
    TbUiLib
    VmLib
)

set_target_properties(TbMcpLib PROPERTIES AUTOMOC TRUE)

add_subdirectory(test)
