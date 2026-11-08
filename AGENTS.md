# TrenchBroom Coding Agent Guidance

## Project structure
- The project contains several applications under /app. The main application target is TrenchBroom.
- Most code lives in libraries under /lib.
- Each application target and library target has its own CMakeLists.txt file.
- Shared CMake utilities are in /cmake.
- Each library usually has a <Name>LibTest target for its tests, for example TbMdlLibTest.
- Some libraries also have a <Name>TestUtilsLib target for shared test helpers, and some of those have a matching <Name>TestUtilsLibTest target.

## Build and test
- TrenchBroom uses CMake as its build system.
- In Visual Studio Code, prefer CMake Tools for builds.
- Build the narrowest relevant target instead of building the whole workspace when possible.
- For library changes, prefer the corresponding <Name>LibTest target to validate the change.
- Always build the relevant test target before running tests.
- Tests use Catch2.
- If VS Code test discovery is unavailable, run the built test executable directly from the build tree, for example build/lib/TbMdlLib/test/TbMdlLibTest.
- Use --list-tests to discover available tests and Catch2 filters to run a focused subset.
- Prefer `ctest --test-dir <build>/lib/<Name>/test -j` over invoking the test binary directly. `catch_discover_tests` registers every Catch2 test case as its own CTest test, so `-j` (no thread count — let ctest pick) runs them in parallel and is markedly faster than one sequential process. Build the test target first; ctest does not build.
- Use Build.md for platform-specific setup and dependency details.

### Code coverage
- **Enable coverage instrumentation**: Pass `-DTB_ENABLE_GCOV=1` for gcov-compatible coverage (works with GCC or Clang) or `-DTB_ENABLE_LCOV=1` for LLVM source-based coverage (Clang only).
- **Generate coverage data**: 
  - For gcov: Build and run tests normally. `.gcno` and `.gcda` files are automatically generated in the build tree.
  - For LLVM/lcov: Run tests with `LLVM_PROFILE_FILE=default.profraw <test-executable>` to generate `.profraw` profile data.
- **Analyze coverage**: Use coverage tools to identify uncovered code paths, untested branches, and low-coverage functions.
- **Guide test improvements**: When reviewing or creating tests, examine coverage reports to identify and address gaps:
  - Suggest new tests for uncovered code paths or error conditions.
  - Improve existing tests to cover branch conditions not yet exercised.
  - Identify edge cases or exception handling that lack test coverage.
- **Reference coverage in commit messages**: When submitting test improvements motivated by coverage analysis, mention that coverage-guided testing was used to identify gaps.

## Driving the editor (MCP)

- TrenchBroom can be driven from an MCP client. This build starts the command server automatically on port 24380 (loopback only); `--no-mcp` or `TB_MCP_PORT=off` disables it, `--mcp-port` changes the port. Point the client at `tools/trenchbroom-mcp/trenchbroom_mcp.py`; the repository's `.mcp.json` already wires this up for Claude Code.
- The in-process command server lives in `/lib/TbMcpLib`. Commands are registered in the `McpCommands*.cpp` modules and share one vocabulary with the MCP tool names and `mcp.batch`, so a new command only has to be added once, in `McpCommandRegistry`.
- Prefer editing maps through these commands over rewriting `.map` files: edits go through the undo stack and respect the grid, the current layer and the open group.
- `tools/trenchbroom-mcp/README.md` covers the tools, the wire protocol and the node id lifetime rules.
- Texture descriptions are kept in a catalogue built by `tools/trenchbroom-mcp/texture_catalog.py` and driven by the `texture-catalog` skill; scanning is deliberately split from describing so the model calls only ever run on textures that are new. The catalogue is served by the MCP bridge rather than by TrenchBroom, because it describes files on disk rather than the open map.
- Architectural shape generation lives in `McpShapes` as pure geometry: each generator returns one point set per brush and the caller hulls them, so curved and concave forms are decomposed into convex pieces and the whole library is testable without a Map. `McpArchitecture` adapts those generators to command parameters.
- Spatial verification lives in `McpNavigation`: the map is sampled into a Recast-style walkable height field (one column per grid cell, every standable surface in it kept as a span), which `nav.path`, `nav.reachable` and `query.validate` all run on. The field is cached per map and invalidated by the node notifiers, because sampling a whole map is far too slow to redo per query. The same column machinery is exposed as `solidColumn`/`isSolidAt`/`floorBelow` so builders can ask what is next to the thing they are about to build - that is how catwalk railings decide which edges are real fall edges. `blocksMovement` decides what counts as a wall: doors (`func_door` and friends) are passable because in a Half-Life-style level a door in a doorway is how two rooms connect, while moving platforms stay solid because at rest they are usually the floor the player is standing on. Both directions of that choice produce false reports if you get them the wrong way round.
- Leaks are found by flooding the empty space from outside the sampled region and seeing whether it reaches roofed standable space; `query.leaks` optionally traces a route from an interior point back out, which is the only part of a leak report that can be acted on. Occupancy is tested with `Brush::intersects` against each cell rather than by sampling the cell centre - point sampling misses any wall thinner than the cell, which is every wall in a normal map, and reports a sealed map as riddled with holes.
- Placement collisions are classified rather than merely detected, in `McpBuildUtils`: an overlap at an end of the new brush is a joint (bearing, embedding, a corner), one in its interior is a penetration. Plain overlap tests are useless here because brushes are meant to meet - the same reason `query.validate` only reports overlaps that cross group boundaries. Every builder routes new geometry through `applyCollisionPolicy` before adding it.
- `carveOut` in `McpBuildUtils` cuts an opening out of the geometry directly rather than through the selection. TrenchBroom's `csgSubtract` works on selected brushes and a closed group is selected as one object, so a selection-based cut silently carves nothing on a grouped room; every room these commands build is grouped, so openings have to be cut this way to work at all.
- Design guidance for laying out maps is in the `level-design` skill rather than here, since it is about what to build rather than how the code is arranged.
- Prefab libraries are built from an editor `.rmf` by `tools/trenchbroom-mcp/extract_prefabs.py` and read at runtime by `McpPrefabLibrary`. Prefab names and descriptions are derived from geometry and entity data, with per-prefab overrides in `tools/trenchbroom-mcp/curation/`; extracted collections live outside the repository, under the user's data directory.

## Test structure
- For each compilation unit, tests are usually in one file named tst_<CompilationUnit>.cpp.
- Prefer one test case per class.
- Prefer one section per member function.
- For free functions, prefer one test case per file and one section per function.

## Code style
- Format changes with clang-format. The repository style is defined in /.clang-format.
- Respect the existing include ordering rules from /.clang-format. In particular, Qt headers must come first.
- Follow the surrounding file's style and patterns unless there is a clear reason not to.

## Git History
- Keep the git history as clean as possible.
- Avoid unnecessary churn, including changing the same code multiple times in a branch when a cleaner edit is possible.
- Prefer changes that read like a clean transformation from the original state to the desired result.
- When creating a series of commits, keep each commit coherent, buildable, and with the relevant tests passing when practical.
- When asked to write commit messages, explain why the change was made in the context of a feature or bug fix, not just what changed.