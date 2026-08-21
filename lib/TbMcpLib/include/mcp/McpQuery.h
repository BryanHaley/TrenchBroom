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

#include "vm/bbox.h"
#include "vm/vec.h"

#include <optional>
#include <string>
#include <vector>

namespace tb::mdl
{
class Map;
class Node;
} // namespace tb::mdl

namespace tb::mcp
{
class McpArgs;

/**
 * The filter shared by `query.nodes` and `select`, so that anything findable can be
 * selected with the same parameters.
 *
 * All fields are conjunctive. Text fields are case insensitive glob patterns, which makes
 * `func_*` and `*door*` work the way a level designer would expect.
 */
struct NodeFilter
{
  std::vector<std::string> types;
  std::optional<std::string> classname;
  std::optional<std::string> material;
  std::optional<std::string> name;
  std::optional<std::string> layer;
  std::optional<bool> selected;
  std::optional<std::string> propertyKey;
  std::optional<std::string> propertyValue;
  std::optional<vm::bbox3d> within;
  std::optional<vm::bbox3d> touching;
  std::optional<vm::vec3d> nearPoint;
  double nearRadius = 0.0;
  /** Skips nodes hidden by a layer or by "hide selection". Defaults to false. */
  bool visibleOnly = false;

  bool isEmpty() const;
};

NodeFilter parseNodeFilter(const McpArgs& args);

/** Walks the whole map and returns the nodes matching the filter, in document order. */
std::vector<mdl::Node*> findNodes(mdl::Map& map, const NodeFilter& filter);

} // namespace tb::mcp
