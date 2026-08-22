/*
 Copyright (C) 2025 Kristian Duske

 This file is part of TrenchBroom.

 TrenchBroom is free software: you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation, either version 3 of the License, or
 (at your option) any later version.

 TrenchBroom is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU General Public License for more details.

 You should have received a copy of the GNU General Public License
 along with TrenchBroom. If not, see <http://www.gnu.org/licenses/>.
 */

#include "mcp/McpNavigation.h"

#include "mdl/Brush.h"
#include "mdl/BrushBuilder.h"
#include "mdl/BrushNode.h"
#include "mdl/Map.h"
#include "mdl/MapFixture.h"
#include "mdl/Map_Nodes.h"
#include "mdl/WorldNode.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>

namespace tb::mcp::nav
{
namespace
{

/**
 * Builds a room as six slabs, the way build.room does, and returns nothing - the map owns
 * the brushes. Walls are `thickness` thick and sit outside the interior, so the interior
 * really is `min`..`max`.
 */
void addRoom(
  mdl::Map& map,
  const vm::vec3d& min,
  const vm::vec3d& max,
  const double thickness = 16.0,
  const bool ceiling = true)
{
  auto builder = mdl::BrushBuilder{map.worldNode().mapFormat(), map.worldBounds()};
  const auto t = vm::vec3d{thickness, thickness, thickness};

  auto boxes = std::vector<vm::bbox3d>{
    // floor
    {vm::vec3d{min.x() - t.x(), min.y() - t.y(), min.z() - t.z()},
     vm::vec3d{max.x() + t.x(), max.y() + t.y(), min.z()}},
    // four walls
    {vm::vec3d{min.x() - t.x(), min.y() - t.y(), min.z()},
     vm::vec3d{min.x(), max.y() + t.y(), max.z()}},
    {vm::vec3d{max.x(), min.y() - t.y(), min.z()},
     vm::vec3d{max.x() + t.x(), max.y() + t.y(), max.z()}},
    {vm::vec3d{min.x(), min.y() - t.y(), min.z()},
     vm::vec3d{max.x(), min.y(), max.z()}},
    {vm::vec3d{min.x(), max.y(), min.z()},
     vm::vec3d{max.x(), max.y() + t.y(), max.z()}},
  };
  if (ceiling)
  {
    boxes.push_back(
      {vm::vec3d{min.x() - t.x(), min.y() - t.y(), max.z()},
       vm::vec3d{max.x() + t.x(), max.y() + t.y(), max.z() + t.z()}});
  }

  auto nodes = std::vector<mdl::Node*>{};
  for (const auto& box : boxes)
  {
    auto brush = builder.createCuboid(box, "material");
    REQUIRE(brush.is_success());
    nodes.push_back(new mdl::BrushNode{std::move(brush).value()});
  }
  addNodes(map, {{&parentForNodes(map), nodes}});
}

void addBox(mdl::Map& map, const vm::bbox3d& box)
{
  auto builder = mdl::BrushBuilder{map.worldNode().mapFormat(), map.worldBounds()};
  auto brush = builder.createCuboid(box, "material");
  REQUIRE(brush.is_success());
  addNodes(map, {{&parentForNodes(map), {new mdl::BrushNode{std::move(brush).value()}}}});
}

} // namespace

TEST_CASE("buildNavGrid")
{
  auto fixture = mdl::MapFixture{};
  auto& map = fixture.create(mdl::QuakeFixtureConfig);

  SECTION("an empty map has nowhere to stand")
  {
    const auto grid = buildNavGrid(map, {}, vm::bbox3d{512.0});
    CHECK(grid.empty());
  }

  SECTION("a plain room is standable across its floor")
  {
    addRoom(map, {0, 0, 0}, {256, 256, 128});
    const auto grid = buildNavGrid(map, {}, defaultNavRegion(map));

    REQUIRE_FALSE(grid.empty());
    const auto span = grid.locate(vm::vec3d{128, 128, 0});
    REQUIRE(span);
    CHECK(grid.columns[span->first][span->second].floorZ == 0.0f);
    CHECK(grid.columns[span->first][span->second].clear);
  }

  SECTION("a ceiling lower than the agent leaves nowhere to stand")
  {
    // 48 units of headroom, against an agent that needs 72.
    addRoom(map, {0, 0, 0}, {256, 256, 48});
    const auto grid = buildNavGrid(map, {}, defaultNavRegion(map));
    CHECK(grid.locate(vm::vec3d{128, 128, 0}) == std::nullopt);
  }

  SECTION("stacked floors each get their own span")
  {
    // A room with a second floor slab through the middle of it.
    addRoom(map, {0, 0, 0}, {256, 256, 400});
    addBox(map, {vm::vec3d{0, 0, 180}, vm::vec3d{256, 256, 192}});

    const auto grid = buildNavGrid(map, {}, defaultNavRegion(map));
    auto ix = 0;
    auto iy = 0;
    REQUIRE(grid.cellAt(vm::vec3d{128, 128, 0}, ix, iy));
    const auto& column = grid.columns[grid.columnIndex(ix, iy)];

    // A third span sits on the roof outside the room, which is legitimately standable.
    REQUIRE(column.size() >= 2u);
    CHECK(column[0].floorZ == 0.0f);
    CHECK(column[0].ceilingZ == 180.0f);
    CHECK(column[1].floorZ == 192.0f);
    CHECK(column[1].ceilingZ == 400.0f);
  }

  SECTION("a column inside solid geometry is not standable")
  {
    addRoom(map, {0, 0, 0}, {256, 256, 128});
    addBox(map, {vm::vec3d{96, 96, 0}, vm::vec3d{160, 160, 128}});
    const auto grid = buildNavGrid(map, {}, defaultNavRegion(map));

    auto ix = 0;
    auto iy = 0;
    REQUIRE(grid.cellAt(vm::vec3d{128, 128, 0}, ix, iy));
    const auto& column = grid.columns[grid.columnIndex(ix, iy)];
    CHECK(std::ranges::none_of(column, [](const auto& span) {
      return span.clear && span.floorZ < 100.0f;
    }));
  }
}

TEST_CASE("findPath")
{
  auto fixture = mdl::MapFixture{};
  auto& map = fixture.create(mdl::QuakeFixtureConfig);

  SECTION("across one room")
  {
    addRoom(map, {0, 0, 0}, {512, 256, 128});
    const auto grid = buildNavGrid(map, {}, defaultNavRegion(map));

    const auto result = findPath(grid, {32, 128, 0}, {480, 128, 0});
    CHECK(result.found);
    CHECK(result.length >= 400.0);
    CHECK(result.points.size() >= 2u);
  }

  SECTION("a solid dividing wall leaves the two halves disconnected")
  {
    addRoom(map, {0, 0, 0}, {512, 256, 128});
    addBox(map, {vm::vec3d{240, 0, 0}, vm::vec3d{256, 256, 128}});
    const auto grid = buildNavGrid(map, {}, defaultNavRegion(map));

    const auto result = findPath(grid, {96, 128, 0}, {416, 128, 0});
    CHECK_FALSE(result.found);
    CHECK(result.failure == PathFailure::Disconnected);
    // The search should report where it ran out of room, so the caller knows where the
    // missing doorway belongs.
    REQUIRE(result.closestApproach);
    CHECK(result.closestApproach->x() < 250.0);
  }

  SECTION("a doorway cut through that wall connects them")
  {
    addRoom(map, {0, 0, 0}, {512, 256, 128});
    // The same divider, but built as two pieces with a 64-unit gap between them - which
    // is what cutting a doorway actually produces.
    addBox(map, {vm::vec3d{240, 0, 0}, vm::vec3d{256, 96, 128}});
    addBox(map, {vm::vec3d{240, 160, 0}, vm::vec3d{256, 256, 128}});
    const auto grid = buildNavGrid(map, {}, defaultNavRegion(map));

    const auto result = findPath(grid, {96, 128, 0}, {416, 128, 0});
    CHECK(result.found);
    // The route has to detour through the gap rather than going straight across.
    CHECK(result.length >= 320.0);
  }

  SECTION("a doorway narrower than the agent does not connect them")
  {
    addRoom(map, {0, 0, 0}, {512, 256, 128});
    addBox(map, {vm::vec3d{240, 0, 0}, vm::vec3d{256, 120, 128}});
    addBox(map, {vm::vec3d{240, 136, 0}, vm::vec3d{256, 256, 128}});
    const auto grid = buildNavGrid(map, {}, defaultNavRegion(map));

    const auto result = findPath(grid, {96, 128, 0}, {416, 128, 0});
    CHECK_FALSE(result.found);
  }

  SECTION("a step within the agent's stride is climbable, a wall is not")
  {
    addRoom(map, {0, 0, 0}, {512, 256, 200});
    addBox(map, {vm::vec3d{256, 0, 0}, vm::vec3d{512, 256, 16}});

    const auto grid = buildNavGrid(map, {}, defaultNavRegion(map));
    const auto climbable = findPath(grid, {64, 128, 0}, {448, 128, 16});
    CHECK(climbable.found);
    CHECK(climbable.maxStepUp <= 16.0);
  }

  SECTION("a ledge too tall to step onto blocks the route")
  {
    auto params = NavParams{};
    params.maxDrop = 0.0;

    addRoom(map, {0, 0, 0}, {512, 256, 400});
    addBox(map, {vm::vec3d{256, 0, 0}, vm::vec3d{512, 256, 96}});

    const auto grid = buildNavGrid(map, params, defaultNavRegion(map));
    const auto result = findPath(grid, {64, 128, 0}, {448, 128, 96});
    CHECK_FALSE(result.found);
    CHECK(result.failure == PathFailure::Disconnected);
  }

  SECTION("a point inside solid geometry is reported as such, not as disconnected")
  {
    addRoom(map, {0, 0, 0}, {256, 256, 128});
    const auto grid = buildNavGrid(map, {}, defaultNavRegion(map));

    const auto result = findPath(grid, {128, 128, 0}, {2000, 2000, 0});
    CHECK_FALSE(result.found);
    CHECK(result.failure == PathFailure::GoalNotWalkable);
  }
}

TEST_CASE("reachableFrom")
{
  auto fixture = mdl::MapFixture{};
  auto& map = fixture.create(mdl::QuakeFixtureConfig);

  SECTION("only reports the part of the map that is joined up")
  {
    addRoom(map, {0, 0, 0}, {256, 256, 128});
    addRoom(map, {512, 0, 0}, {768, 256, 128});

    const auto grid = buildNavGrid(map, {}, defaultNavRegion(map));
    const auto reach = reachableFrom(grid, {128, 128, 0});

    CHECK(reach.startWalkable);
    CHECK(reach.reachedSpans > 0u);
    // The sealed second room must not be counted.
    CHECK(reach.reachedSpans < grid.clearSpanCount);
    CHECK(reach.bounds.max.x() < 500.0);
  }
}

TEST_CASE("NavCache")
{
  auto fixture = mdl::MapFixture{};
  auto& map = fixture.create(mdl::QuakeFixtureConfig);
  addRoom(map, {0, 0, 0}, {256, 256, 128});

  auto cache = NavCache{map};
  const auto region = defaultNavRegion(map);

  auto rebuilt = false;
  cache.grid({}, region, &rebuilt);
  CHECK(rebuilt);

  SECTION("a second request for the same field is served from the cache")
  {
    cache.grid({}, region, &rebuilt);
    CHECK_FALSE(rebuilt);
  }

  SECTION("different parameters rebuild")
  {
    auto params = NavParams{};
    params.cellSize = 32.0;
    cache.grid(params, region, &rebuilt);
    CHECK(rebuilt);
  }

  SECTION("editing the map drops the cached field")
  {
    addBox(map, {vm::vec3d{64, 64, 0}, vm::vec3d{128, 128, 128}});
    CHECK(cache.isStale({}, region));
    cache.grid({}, region, &rebuilt);
    CHECK(rebuilt);
  }
}

} // namespace tb::mcp::nav
