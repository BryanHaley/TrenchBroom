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

#include "mcp/McpBuildUtils.h"
#include "mcp/McpError.h"

#include "vm/bbox.h"

#include <catch2/catch_test_macros.hpp>

namespace tb::mcp
{
namespace
{

bool hasPiece(
  const std::vector<WallPiece>& pieces,
  const double h0,
  const double h1,
  const double z0,
  const double z1)
{
  return std::find(pieces.begin(), pieces.end(), WallPiece{h0, h1, z0, z1})
         != pieces.end();
}

/** The area a wall covers once its openings are removed. */
double solidArea(const std::vector<WallPiece>& pieces)
{
  auto area = 0.0;
  for (const auto& [h0, h1, z0, z1] : pieces)
  {
    area += (h1 - h0) * (z1 - z0);
  }
  return area;
}

} // namespace

TEST_CASE("splitWall")
{
  SECTION("a wall without openings stays a single piece")
  {
    const auto pieces = splitWall(0, 512, 0, 128, {});
    CHECK(pieces.size() == 1u);
    CHECK(hasPiece(pieces, 0, 512, 0, 128));
  }

  SECTION("a doorway reaching the floor splits the wall in two, plus a header")
  {
    const auto pieces = splitWall(0, 512, 0, 128, {Opening{224, 288, 0, 96}});

    CHECK(pieces.size() == 3u);
    CHECK(hasPiece(pieces, 0, 224, 0, 128));    // left of the door
    CHECK(hasPiece(pieces, 288, 512, 0, 128));  // right of the door
    CHECK(hasPiece(pieces, 224, 288, 96, 128)); // header above it
    CHECK(solidArea(pieces) == 512.0 * 128.0 - 64.0 * 96.0);
  }

  SECTION("a window leaves a sill below and a header above")
  {
    const auto pieces = splitWall(0, 256, 0, 128, {Opening{96, 160, 48, 96}});

    CHECK(pieces.size() == 4u);
    CHECK(hasPiece(pieces, 96, 160, 0, 48));   // sill
    CHECK(hasPiece(pieces, 96, 160, 96, 128)); // header
    CHECK(solidArea(pieces) == 256.0 * 128.0 - 64.0 * 48.0);
  }

  SECTION("several openings on one wall are all cut")
  {
    const auto pieces =
      splitWall(0, 512, 0, 128, {Opening{64, 128, 0, 96}, Opening{320, 384, 32, 96}});

    CHECK(solidArea(pieces) == 512.0 * 128.0 - 64.0 * 96.0 - 64.0 * 64.0);
  }

  SECTION("overlapping openings are not double counted")
  {
    const auto pieces =
      splitWall(0, 256, 0, 128, {Opening{64, 160, 0, 96}, Opening{96, 192, 0, 96}});

    CHECK(solidArea(pieces) == 256.0 * 128.0 - 128.0 * 96.0);
  }

  SECTION("an opening taller than the wall removes the full height")
  {
    const auto pieces = splitWall(0, 256, 0, 128, {Opening{64, 192, -32, 256}});

    CHECK(solidArea(pieces) == 256.0 * 128.0 - 128.0 * 128.0);
    CHECK(!hasPiece(pieces, 64, 192, 0, 128));
  }

  SECTION("an opening spanning the whole wall removes it entirely")
  {
    CHECK(splitWall(0, 256, 0, 128, {Opening{0, 256, 0, 128}}).empty());
  }
}

TEST_CASE("requireNonDegenerate")
{
  SECTION("accepts a box with extent on every axis")
  {
    CHECK_NOTHROW(
      requireNonDegenerate(vm::bbox3d{vm::vec3d{0, 0, 0}, vm::vec3d{8, 8, 8}}, "bounds"));
  }

  SECTION("rejects a box that is flat on one axis")
  {
    CHECK_THROWS_AS(
      requireNonDegenerate(vm::bbox3d{vm::vec3d{0, 0, 0}, vm::vec3d{8, 8, 0}}, "bounds"),
      McpError);
  }
}

} // namespace tb::mcp
