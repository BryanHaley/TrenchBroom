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

#include <QJsonArray>
#include <QJsonObject>

#include "mcp/McpError.h"
#include "mcp/McpJson.h"

#include <catch2/catch_test_macros.hpp>

namespace tb::mcp
{

TEST_CASE("roundCoordinate")
{
  SECTION("trims the floating point noise that makes responses unreadable")
  {
    CHECK(roundCoordinate(1.00000000001) == 1.0);
    CHECK(roundCoordinate(-0.000004) == 0.0);
    CHECK(roundCoordinate(64.123456) == 64.1235);
  }
}

TEST_CASE("toJson")
{
  SECTION("a vector becomes a three element array")
  {
    const auto json = toJson(vm::vec3d{1, -2, 3.5});
    REQUIRE(json.size() == 3);
    CHECK(json.at(0).toDouble() == 1.0);
    CHECK(json.at(1).toDouble() == -2.0);
    CHECK(json.at(2).toDouble() == 3.5);
  }

  SECTION("a box reports its size and centre so a caller does not have to work them out")
  {
    const auto json = toJson(vm::bbox3d{vm::vec3d{0, 0, 0}, vm::vec3d{8, 16, 32}});
    CHECK(json.value("size").toArray().at(1).toDouble() == 16.0);
    CHECK(json.value("center").toArray().at(2).toDouble() == 16.0);
  }

  SECTION("an empty box is reported as empty rather than as a degenerate one")
  {
    CHECK(toJson(vm::bbox3d{}).value("empty").toBool());
  }
}

TEST_CASE("boundsFromJson")
{
  SECTION("a negative size still yields a valid box")
  {
    const auto json = QJsonObject{
      {"origin", toJson(vm::vec3d{0, 0, 0})}, {"size", toJson(vm::vec3d{-8, 8, 8})}};
    CHECK(
      boundsFromJson(json, "bounds")
      == vm::bbox3d{vm::vec3d{-8, 0, 0}, vm::vec3d{0, 8, 8}});
  }

  SECTION("a non-object is rejected with the parameter name")
  {
    CHECK_THROWS_AS(boundsFromJson(QJsonValue{3}, "bounds"), McpError);
  }
}

} // namespace tb::mcp
