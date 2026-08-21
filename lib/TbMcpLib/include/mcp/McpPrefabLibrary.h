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

#pragma once

#include <QJsonObject>

#include "vm/bbox.h"
#include "vm/vec.h"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace tb::mcp
{

/** One placeable prefab, as described by a collection's index.json. */
struct Prefab
{
  std::string id;
  std::string name;
  std::string collection;
  std::string category;
  std::string description;
  std::vector<std::string> tags;
  vm::vec3d size;
  vm::bbox3d bounds;
  int brushCount = 0;
  int entityCount = 0;
  QJsonObject entities;
  std::vector<std::string> materials;
  std::vector<std::string> textures;
  std::filesystem::path geometryPath;

  /** Reads the prefab's map text from disk, or throws McpError explaining why not. */
  std::string readGeometry() const;
};

struct PrefabCollection
{
  std::string name;
  std::filesystem::path path;
  std::string source;
  std::string credit;
  std::string license;
  std::string mapFormat;
  int prefabCount = 0;
};

/**
 * The prefab collections found on disk.
 *
 * Collections are directories containing an `index.json` and a `geometry/` folder, as
 * produced by tools/trenchbroom-mcp/extract_prefabs.py. They are looked for in
 * `$TB_MCP_PREFABS` (a path list), then in TrenchBroom's user data directory, then in
 * `~/.trenchbroom/prefabs`.
 */
class McpPrefabLibrary
{
private:
  std::vector<PrefabCollection> m_collections;
  std::vector<Prefab> m_prefabs;
  std::vector<std::string> m_problems;
  bool m_loaded = false;

public:
  /** Loads the library if it has not been loaded yet. */
  void ensureLoaded();
  void reload();

  /** Loads from explicit directories instead of the default search paths. */
  void loadFrom(const std::vector<std::filesystem::path>& paths);

  const std::vector<PrefabCollection>& collections() const;
  const std::vector<Prefab>& prefabs() const;
  const std::vector<std::string>& problems() const;

  const Prefab* find(const std::string& id) const;

  /** Returns the prefab with the given id, or throws McpError with close matches. */
  const Prefab& require(const std::string& id) const;

  static std::vector<std::filesystem::path> searchPaths();
};

} // namespace tb::mcp
