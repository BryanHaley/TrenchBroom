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

#include "mcp/McpArgs.h"
#include "mcp/McpCommands.h"
#include "mcp/McpContext.h"
#include "mcp/McpError.h"
#include "mcp/McpJson.h"
#include "mcp/McpQuery.h"
#include "mcp/McpSerialize.h"
#include "mdl/Brush.h"
#include "mdl/BrushFace.h"
#include "mdl/BrushFaceHandle.h"
#include "mdl/BrushNode.h"
#include "mdl/Map.h"
#include "mdl/Map_Selection.h"
#include "mdl/Node.h"
#include "mdl/Selection.h"
#include "mdl/WorldNode.h"

#include "vm/vec.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace tb::mcp
{
namespace
{

/** Named directions, so a caller can say "the floors" without doing vector maths. */
std::optional<vm::vec3d> directionFromName(const std::string& name)
{
  if (name == "up")
  {
    return vm::vec3d{0, 0, 1};
  }
  if (name == "down")
  {
    return vm::vec3d{0, 0, -1};
  }
  if (name == "north" || name == "+y")
  {
    return vm::vec3d{0, 1, 0};
  }
  if (name == "south" || name == "-y")
  {
    return vm::vec3d{0, -1, 0};
  }
  if (name == "east" || name == "+x")
  {
    return vm::vec3d{1, 0, 0};
  }
  if (name == "west" || name == "-x")
  {
    return vm::vec3d{-1, 0, 0};
  }
  if (name == "side" || name == "horizontal")
  {
    return std::nullopt;
  }
  return std::nullopt;
}

std::vector<mdl::BrushNode*> allBrushes(mdl::Map& map)
{
  auto result = std::vector<mdl::BrushNode*>{};
  const auto collect = [&](auto&& self, mdl::Node& node) -> void {
    if (auto* brushNode = dynamic_cast<mdl::BrushNode*>(&node))
    {
      result.push_back(brushNode);
      return;
    }
    for (auto* child : node.children())
    {
      self(self, *child);
    }
  };
  collect(collect, map.worldNode());
  return result;
}

/**
 * Which brushes a face filter runs over. "ids" and "bounds" both narrow it, and they have
 * to: a face filter that quietly ignores them is far worse than one that errors, because
 * "retexture these two brushes" silently becomes "retexture every face in the map with
 * this material" - which looks like it worked until you look at the level.
 *
 * With nothing to narrow by, a filter that can stand on its own map-wide (a material) runs
 * over the whole map, while one that cannot (a direction) runs over the selection.
 */
std::vector<mdl::BrushNode*> brushesToConsider(
  McpContext& context, mdl::Map& map, const McpArgs& args, const bool allWhenUnfiltered)
{
  if (const auto bounds = args.optionalBounds("bounds"))
  {
    auto result = std::vector<mdl::BrushNode*>{};
    for (auto* brushNode : allBrushes(map))
    {
      if (brushNode->brush().bounds().intersects(*bounds))
      {
        result.push_back(brushNode);
      }
    }
    return result;
  }

  const auto ids = args.idArray("ids");
  if (ids.empty())
  {
    return allWhenUnfiltered ? allBrushes(map) : map.selection().allBrushes();
  }

  auto result = std::vector<mdl::BrushNode*>{};
  for (auto* node : context.requireNodes(ids))
  {
    if (auto* brushNode = dynamic_cast<mdl::BrushNode*>(node))
    {
      result.push_back(brushNode);
    }
  }
  return result;
}

std::vector<mdl::BrushFaceHandle> facesFromArgs(
  McpContext& context, mdl::Map& map, const McpArgs& args)
{
  auto handles = std::vector<mdl::BrushFaceHandle>{};

  for (const auto& faceArgs : args.objectArray("faces"))
  {
    auto& node =
      context.requireNode(static_cast<uint64_t>(faceArgs.requireInt("brush_id")));
    auto* brushNode = dynamic_cast<mdl::BrushNode*>(&node);
    if (!brushNode)
    {
      throwMcpError(
        "faces.brush_id: node {} is a {}, not a brush",
        faceArgs.requireInt("brush_id"),
        nodeTypeName(node));
    }

    const auto faceIndex = faceArgs.count("face_index", 0u);
    if (faceIndex >= brushNode->brush().faceCount())
    {
      throwMcpError(
        "faces.face_index: brush {} has {} faces, so index {} is out of range",
        faceArgs.requireInt("brush_id"),
        brushNode->brush().faceCount(),
        faceIndex);
    }
    handles.emplace_back(brushNode, faceIndex);
  }

  const auto facing = args.optionalString("facing");
  const auto material = args.optionalString("material");
  if (!facing && !material)
  {
    return handles;
  }

  // Every filter that is present has to hold at once. Treating them as alternatives is how
  // "the up-facing sides of these five brushes" turns into "every up-facing side in the
  // map, plus every face with this material".
  const auto tolerance = args.number("tolerance", 0.01);
  const auto wantsSides = facing && (*facing == "horizontal" || *facing == "side");

  auto direction = vm::vec3d{0, 0, 1};
  if (facing && !wantsSides)
  {
    if (const auto named = directionFromName(*facing))
    {
      direction = *named;
    }
    else if (const auto explicitDirection = args.optionalVec3("facing_vector"))
    {
      direction = vm::normalize(*explicitDirection);
    }
    else
    {
      throwMcpError(
        "facing: \"{}\" is not a direction I know - use up, down, north, south, east, "
        "west, side, or pass facing_vector",
        *facing);
    }
  }

  for (auto* brushNode : brushesToConsider(context, map, args, material.has_value()))
  {
    const auto& brush = brushNode->brush();
    for (size_t i = 0u; i < brush.faceCount(); ++i)
    {
      const auto& face = brush.face(i);
      if (facing)
      {
        const auto& normal = face.normal();
        const auto matches = wantsSides ? std::abs(normal.z()) < 0.5
                                        : vm::dot(normal, direction) >= 1.0 - tolerance;
        if (!matches)
        {
          continue;
        }
      }
      if (material && face.materialName() != *material)
      {
        continue;
      }
      handles.emplace_back(brushNode, i);
    }
  }

  return handles;
}

QJsonValue select(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  const auto action = args.enumValue(
    "action",
    {"all",
     "none",
     "invert",
     "nodes",
     "query",
     "touching",
     "contained",
     "siblings",
     "faces",
     "linked_groups"},
    "query");

  const auto mode = args.enumValue("mode", {"replace", "add", "remove"}, "replace");

  const auto replaceSelection = [&]() {
    if (mode == "replace")
    {
      mdl::deselectAll(map);
    }
  };

  if (action == "none")
  {
    mdl::deselectAll(map);
  }
  else if (action == "all")
  {
    mdl::selectAllNodes(map);
  }
  else if (action == "invert")
  {
    mdl::invertNodeSelection(map);
  }
  else if (action == "siblings")
  {
    mdl::selectSiblingNodes(map);
  }
  else if (action == "linked_groups")
  {
    if (!mdl::canSelectLinkedGroups(map))
    {
      throw McpError{"select a group that belongs to a link set first"};
    }
    mdl::selectLinkedGroups(map);
  }
  else if (action == "touching" || action == "contained")
  {
    if (const auto bounds = args.optionalBounds("bounds"))
    {
      // Selecting against an explicit box is the common case for an agent, and does not
      // require a helper brush to exist in the map.
      auto filter = NodeFilter{};
      filter.types = {"brush", "entity", "group", "patch"};
      (action == "touching" ? filter.touching : filter.within) = *bounds;

      replaceSelection();
      const auto nodes = findNodes(map, filter);
      if (mode == "remove")
      {
        mdl::deselectNodes(map, nodes);
      }
      else
      {
        mdl::selectNodes(map, nodes);
      }
    }
    else
    {
      if (!map.selection().hasBrushes())
      {
        throw McpError{
          "select brushes to test against, or pass \"bounds\" to test against a box"};
      }
      const auto removeOriginals = args.boolean("remove_originals", false);
      if (action == "touching")
      {
        mdl::selectTouchingNodes(map, removeOriginals);
      }
      else
      {
        mdl::selectContainedNodes(map, removeOriginals);
      }
    }
  }
  else if (action == "nodes")
  {
    const auto nodes = context.requireNodes(args.idArray("ids"));
    if (nodes.empty())
    {
      throw McpError{"ids: expected at least one node id"};
    }
    if (mode == "remove")
    {
      mdl::deselectNodes(map, nodes);
    }
    else
    {
      replaceSelection();
      mdl::selectNodes(map, nodes);
    }
  }
  else if (action == "faces")
  {
    if (args.boolean("from_selection", false))
    {
      mdl::convertToFaceSelection(map);
    }
    else if (
      const auto material = args.optionalString("material");
      material && !args.has("ids") && !args.has("bounds") && !args.has("facing")
      && !args.has("faces"))
    {
      replaceSelection();
      mdl::selectBrushFacesWithMaterial(map, *material);
    }
    else
    {
      const auto handles = facesFromArgs(context, map, args);
      if (handles.empty())
      {
        throw McpError{
          "no faces matched - pass \"faces\", \"material\", \"facing\", or set "
          "\"from_selection\""};
      }
      if (mode == "remove")
      {
        mdl::deselectBrushFaces(map, handles);
      }
      else
      {
        replaceSelection();
        mdl::selectBrushFaces(map, handles);
      }
    }
  }
  else
  {
    const auto filter = parseNodeFilter(args);
    if (filter.isEmpty())
    {
      throw McpError{
        "action \"query\" needs at least one filter, for example classname, material or "
        "touching; use action \"all\" to select everything"};
    }

    auto nodes = findNodes(map, filter);
    // Layers and the world node are containers, not objects a user selects.
    nodes.erase(
      std::remove_if(
        nodes.begin(),
        nodes.end(),
        [](const auto* node) {
          const auto type = nodeTypeName(*node);
          return type == "world" || type == "layer";
        }),
      nodes.end());

    if (mode == "remove")
    {
      mdl::deselectNodes(map, nodes);
    }
    else
    {
      replaceSelection();
      mdl::selectNodes(map, nodes);
    }
  }

  return selectionToJson(
    context, map, detailFromString(args.string("detail", "summary")));
}

} // namespace

void registerSelectionCommands(McpCommandRegistry& registry)
{
  registry.add(
    {"select",
     "Change the selection: everything, nothing, specific ids, a query, faces by "
     "material or facing direction, or objects touching a box. With action \"faces\", "
     "\"material\", \"facing\", \"ids\" and \"bounds\" all narrow together, so pass ids or "
     "bounds whenever you mean a few brushes rather than the whole map",
     "action?, mode?, ids?, faces?, material?, facing?, bounds?, plus any query.nodes "
     "filter"},
    select);
}

} // namespace tb::mcp
