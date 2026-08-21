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

#include <QJsonDocument>
#include <QJsonObject>

#include "mcp/McpArgs.h"
#include "mcp/McpError.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

namespace tb::mcp
{
namespace
{

McpArgs parse(const char* json)
{
  return McpArgs{QJsonDocument::fromJson(json).object()};
}

} // namespace

TEST_CASE("McpArgs")
{
  SECTION("requireNumber")
  {
    CHECK(parse(R"({"a": 2.5})").requireNumber("a") == 2.5);
    CHECK_THROWS_AS(parse(R"({"a": "x"})").requireNumber("a"), McpError);
    CHECK_THROWS_AS(parse(R"({})").requireNumber("a"), McpError);
  }

  SECTION("requireInt rejects a fractional value")
  {
    CHECK(parse(R"({"a": 3})").requireInt("a") == 3);
    CHECK_THROWS_AS(parse(R"({"a": 3.5})").requireInt("a"), McpError);
  }

  SECTION("count rejects a negative value")
  {
    CHECK(parse(R"({"a": 4})").count("a", 1u) == 4u);
    CHECK(parse(R"({})").count("a", 7u) == 7u);
    CHECK_THROWS_AS(parse(R"({"a": -1})").count("a", 1u), McpError);
  }

  SECTION("a null value counts as absent, so defaults still apply")
  {
    CHECK(parse(R"({"a": null})").number("a", 9.0) == 9.0);
    CHECK(!parse(R"({"a": null})").has("a"));
  }

  SECTION("requireEnum names the allowed values")
  {
    CHECK(parse(R"({"op": "add"})").requireEnum("op", {"set", "add"}) == "add");
    CHECK_THROWS_WITH(
      parse(R"({"op": "nope"})").requireEnum("op", {"set", "add"}),
      Catch::Matchers::ContainsSubstring("set, add"));
  }

  SECTION("requireVec3 accepts an array or an object")
  {
    CHECK(parse(R"({"p": [1, 2, 3]})").requireVec3("p") == vm::vec3d{1, 2, 3});
    CHECK(
      parse(R"({"p": {"x": 1, "y": 2, "z": 3}})").requireVec3("p") == vm::vec3d{1, 2, 3});
    CHECK_THROWS_AS(parse(R"({"p": [1, 2]})").requireVec3("p"), McpError);
  }

  SECTION("requireBounds accepts min/max, origin/size and center/size")
  {
    const auto expected = vm::bbox3d{vm::vec3d{0, 0, 0}, vm::vec3d{8, 8, 8}};
    CHECK(
      parse(R"({"b": {"min": [0,0,0], "max": [8,8,8]}})").requireBounds("b") == expected);
    CHECK(
      parse(R"({"b": {"origin": [0,0,0], "size": [8,8,8]}})").requireBounds("b")
      == expected);
    CHECK(
      parse(R"({"b": {"center": [4,4,4], "size": [8,8,8]}})").requireBounds("b")
      == expected);
  }

  SECTION("requireBounds normalizes swapped corners")
  {
    CHECK(
      parse(R"({"b": {"min": [8,8,8], "max": [0,0,0]}})").requireBounds("b")
      == vm::bbox3d{vm::vec3d{0, 0, 0}, vm::vec3d{8, 8, 8}});
  }

  SECTION("requireBounds rejects size without an anchor")
  {
    CHECK_THROWS_AS(parse(R"({"b": {"size": [8,8,8]}})").requireBounds("b"), McpError);
  }

  SECTION("stringArray accepts a bare string")
  {
    CHECK(parse(R"({"a": "one"})").stringArray("a") == std::vector<std::string>{"one"});
    CHECK(
      parse(R"({"a": ["one", "two"]})").stringArray("a")
      == std::vector<std::string>{"one", "two"});
    CHECK(parse(R"({})").stringArray("a").empty());
  }

  SECTION("idArray accepts a bare id")
  {
    CHECK(parse(R"({"ids": 7})").idArray("ids") == std::vector<uint64_t>{7});
    CHECK(parse(R"({"ids": [1, 2]})").idArray("ids") == std::vector<uint64_t>{1, 2});
  }

  SECTION("errors name the full path of a nested parameter")
  {
    CHECK_THROWS_WITH(
      parse(R"({"near": {"radius": "far"}})")
        .requireObject("near")
        .requireNumber("radius"),
      Catch::Matchers::ContainsSubstring("near.radius"));
  }

  SECTION("axis parses a name")
  {
    CHECK(parse(R"({"axis": "y"})").axis("axis", vm::axis::z) == vm::axis::y);
    CHECK(parse(R"({})").axis("axis", vm::axis::z) == vm::axis::z);
    CHECK_THROWS_AS(parse(R"({"axis": "w"})").axis("axis", vm::axis::z), McpError);
  }
}

} // namespace tb::mcp
