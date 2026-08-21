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

#include <QCoreApplication>

#include "mcp/McpError.h"
#include "mcp/McpPrefabLibrary.h"

#include <algorithm>
#include <filesystem>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

namespace tb::mcp
{
namespace
{

std::filesystem::path fixtureDir()
{
  return std::filesystem::path{"fixture"} / "collections";
}

McpPrefabLibrary loadFixture()
{
  auto library = McpPrefabLibrary{};
  library.loadFrom({fixtureDir()});
  return library;
}

} // namespace

TEST_CASE("McpPrefabLibrary")
{
  SECTION("loads every collection under a search path")
  {
    const auto library = loadFixture();

    REQUIRE(library.prefabs().size() == 2u);
    REQUIRE(library.collections().size() == 1u);
    CHECK(library.collections().front().name == "demo");
    CHECK(library.collections().front().prefabCount == 2);
    CHECK(library.collections().front().credit == "Test fixture");
  }

  SECTION("a collection with an unreadable index is reported, not skipped silently")
  {
    const auto library = loadFixture();
    REQUIRE(library.problems().size() == 1u);
    CHECK_THAT(library.problems().front(), Catch::Matchers::ContainsSubstring("broken"));
  }

  SECTION("prefab fields survive the round trip")
  {
    const auto library = loadFixture();
    const auto& prefab = library.require("demo-wooden-crate");

    CHECK(prefab.name == "wooden crate");
    CHECK(prefab.collection == "demo");
    CHECK(prefab.category == "Crates & Containers");
    CHECK(prefab.size == vm::vec3d{64, 64, 64});
    CHECK(prefab.bounds == vm::bbox3d{vm::vec3d{0, 0, 0}, vm::vec3d{64, 64, 64}});
    CHECK(prefab.brushCount == 1);
    CHECK(prefab.materials == std::vector<std::string>{"wood"});
    CHECK(
      std::find(prefab.tags.begin(), prefab.tags.end(), "breakable")
      != prefab.tags.end());
  }

  SECTION("geometry is read from the path the index gives")
  {
    const auto library = loadFixture();
    CHECK_THAT(
      library.require("demo-wooden-crate").readGeometry(),
      Catch::Matchers::ContainsSubstring("CRATE13"));
  }

  SECTION("an unknown id suggests close matches rather than failing blankly")
  {
    const auto library = loadFixture();
    CHECK_THROWS_WITH(
      library.require("crate"), Catch::Matchers::ContainsSubstring("demo-wooden-crate"));
    CHECK_THROWS_AS(library.require("nothing-like-this"), McpError);
  }

  SECTION("an empty library explains how to build one")
  {
    auto library = McpPrefabLibrary{};
    library.loadFrom({std::filesystem::path{"fixture"} / "does-not-exist"});

    CHECK(library.prefabs().empty());
    CHECK_THROWS_WITH(
      library.require("anything"),
      Catch::Matchers::ContainsSubstring("extract_prefabs.py"));
  }

  SECTION("the default search paths include the user data directory")
  {
    // QCoreApplication must exist before SystemPaths can resolve the user data location.
    auto argc = 0;
    auto app = QCoreApplication{argc, nullptr};
    CHECK(McpPrefabLibrary::searchPaths().size() >= 2u);
  }
}

} // namespace tb::mcp
