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
#include "mcp/McpSerialize.h"
#include "mdl/Brush.h"
#include "mdl/BrushFace.h"
#include "mdl/BrushFaceHandle.h"
#include "mdl/BrushNode.h"
#include "mdl/EntityNodeBase.h"
#include "mdl/Grid.h"
#include "mdl/Map.h"
#include "mdl/Map_Geometry.h"
#include "mdl/Map_Nodes.h"
#include "mdl/Map_Selection.h"
#include "mdl/Node.h"
#include "mdl/Selection.h"
#include "mdl/Transaction.h"

#include "vm/mat.h"
#include "vm/mat_ext.h"
#include "vm/scalar.h"
#include "vm/vec.h"

#include <string>
#include <algorithm>
#include <vector>

namespace tb::mcp
{
namespace
{

vm::bbox3d requireSelectionBounds(mdl::Map& map)
{
  if (const auto& bounds = map.selectionBounds())
  {
    return *bounds;
  }
  throw McpError{
    "nothing is selected - select something first (see the `select` command)"};
}

vm::vec3d axisVector(const McpArgs& args, const std::string& key)
{
  if (const auto vector = args.optionalVec3(key))
  {
    if (vm::is_zero(*vector, vm::Cd::almost_zero()))
    {
      throwMcpError("{}: expected a non-zero direction", key);
    }
    return vm::normalize(*vector);
  }

  const auto name = args.enumValue(key, {"x", "y", "z"}, "z");
  return name == "x"   ? vm::vec3d{1, 0, 0}
         : name == "y" ? vm::vec3d{0, 1, 0}
                       : vm::vec3d{0, 0, 1};
}

QJsonValue transform(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  if (!map.selection().hasAny())
  {
    throw McpError{"nothing is selected - select something first"};
  }

  const auto op =
    args.requireEnum("op", {"translate", "rotate", "scale", "flip", "shear"});

  auto ok = false;

  if (op == "translate")
  {
    auto delta = args.requireVec3("delta");
    if (args.boolean("snap", false))
    {
      delta = map.grid().snap(delta);
    }
    ok = mdl::translateSelection(map, delta);
  }
  else if (op == "rotate")
  {
    const auto bounds = requireSelectionBounds(map);
    const auto center = args.vec3("center", bounds.center());
    const auto angle = vm::to_radians(args.requireNumber("angle"));
    ok = mdl::rotateSelection(map, center, axisVector(args, "axis"), angle);
  }
  else if (op == "flip")
  {
    const auto bounds = requireSelectionBounds(map);
    const auto center = args.vec3("center", bounds.center());
    ok = mdl::flipSelection(map, center, args.axis("axis", vm::axis::x));
  }
  else if (op == "scale")
  {
    const auto bounds = requireSelectionBounds(map);
    if (const auto newBounds = args.optionalBounds("to_bounds"))
    {
      ok = mdl::scaleSelection(map, bounds, *newBounds);
    }
    else
    {
      const auto factors = args.requireVec3("factors");
      const auto center = args.vec3("center", bounds.center());
      ok = mdl::scaleSelection(map, center, factors);
    }
  }
  else
  {
    const auto bounds = requireSelectionBounds(map);
    ok = mdl::shearSelection(
      map, bounds, args.requireVec3("side"), args.requireVec3("delta"));
  }

  if (!ok)
  {
    throwMcpError(
      "the {} could not be applied - it may have pushed geometry outside the world "
      "bounds or made a brush invalid",
      op);
  }

  return QJsonObject{
    {"bounds", toJson(requireSelectionBounds(map))},
    {"selection", selectionToJson(context, map, Detail::Summary)},
  };
}

QJsonValue duplicate(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  if (!map.selection().hasNodes())
  {
    throw McpError{"nothing is selected - select the objects to duplicate first"};
  }

  auto transaction = mdl::Transaction{map, "Duplicate Objects"};
  mdl::duplicateSelectedNodes(map);

  if (const auto offset = args.optionalVec3("offset"))
  {
    if (!mdl::translateSelection(map, *offset))
    {
      transaction.cancel();
      throw McpError{"the duplicates could not be moved to the requested offset"};
    }
  }

  const auto repeat = args.count("count", 1u);
  for (size_t i = 1u; i < repeat; ++i)
  {
    mdl::duplicateSelectedNodes(map);
    if (const auto offset = args.optionalVec3("offset"))
    {
      mdl::translateSelection(map, *offset);
    }
  }

  transaction.commit();

  return QJsonObject{{"selection", selectionToJson(context, map, Detail::Summary)}};
}

QJsonValue deleteNodes(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  if (const auto ids = args.idArray("ids"); !ids.empty())
  {
    const auto nodes = context.requireNodes(ids);

    // Removing a node while it - or anything inside it - is still selected leaves the
    // selection holding dangling pointers, and the UI walks the selection as soon as the
    // transaction ends. Drop those nodes from the selection first, the way
    // removeSelectedNodes does.
    auto stale = std::vector<mdl::Node*>{};
    for (auto* selected : map.selection().nodes)
    {
      if (
        std::ranges::find(nodes, selected) != nodes.end()
        || selected->isDescendantOf(nodes))
      {
        stale.push_back(selected);
      }
    }

    auto transaction = mdl::Transaction{map, "Delete Objects"};
    if (!stale.empty())
    {
      mdl::deselectNodes(map, stale);
    }
    mdl::removeNodes(map, nodes);
    if (!transaction.commit())
    {
      throwMcpError("the objects could not be deleted");
    }

    return QJsonObject{{"removed", static_cast<int>(nodes.size())}};
  }

  if (!map.selection().hasNodes())
  {
    throw McpError{"nothing is selected - select the objects to delete or pass \"ids\""};
  }

  const auto count = static_cast<int>(map.selection().nodes.size());
  mdl::removeSelectedNodes(map);
  return QJsonObject{{"removed", count}};
}

QJsonValue vertices(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  const auto action = args.requireEnum("action", {"snap", "move", "add", "remove"});

  if (action == "snap")
  {
    const auto snapTo = args.number("snap_to", map.grid().actualSize());
    if (!mdl::snapVertices(map, snapTo))
    {
      throw McpError{"the vertices could not be snapped without making a brush invalid"};
    }
  }
  else if (action == "move")
  {
    const auto positions = args.vec3Array("positions");
    const auto delta = args.requireVec3("delta");
    const auto result =
      mdl::transformVertices(map, positions, vm::translation_matrix(delta));
    if (!result.success)
    {
      throw McpError{"the vertices could not be moved without making a brush invalid"};
    }
  }
  else if (action == "add")
  {
    if (!mdl::addVertex(map, args.requireVec3("position")))
    {
      throw McpError{"a vertex could not be added at that position"};
    }
  }
  else
  {
    if (!mdl::removeVertices(map, "Remove Vertices", args.vec3Array("positions")))
    {
      throw McpError{"those vertices could not be removed"};
    }
  }

  return QJsonObject{{"selection", selectionToJson(context, map, Detail::Summary)}};
}

QJsonValue extrude(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  const auto& faces = map.selection().brushFaces;
  if (faces.empty())
  {
    throw McpError{
      "no faces are selected - select faces first, for example with "
      "`select {action:\"faces\", facing:\"up\"}`"};
  }

  auto polygons = std::vector<vm::polygon3d>{};
  polygons.reserve(faces.size());
  for (const auto& handle : faces)
  {
    polygons.push_back(handle.face().polygon());
  }

  auto delta = vm::vec3d{};
  if (const auto explicitDelta = args.optionalVec3("delta"))
  {
    delta = *explicitDelta;
  }
  else
  {
    // Extruding "by distance" moves each face along its own normal, which is what the
    // Extrude tool does when you drag a face handle.
    const auto distance = args.requireNumber("distance");
    delta = faces.front().face().normal() * distance;
  }

  if (!mdl::extrudeBrushes(map, polygons, delta))
  {
    throw McpError{"the faces could not be extruded by that amount"};
  }

  return QJsonObject{{"selection", selectionToJson(context, map, Detail::Summary)}};
}

QJsonValue moveToEntity(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  auto& target = context.requireNode(static_cast<uint64_t>(args.requireInt("entity_id")));
  if (!dynamic_cast<mdl::EntityNodeBase*>(&target))
  {
    throwMcpError(
      "entity_id: node {} is a {}, not an entity",
      args.requireInt("entity_id"),
      nodeTypeName(target));
  }

  auto nodes = context.requireNodes(args.idArray("ids"));
  if (nodes.empty())
  {
    nodes = map.selection().nodes;
  }
  if (nodes.empty())
  {
    throw McpError{"nothing is selected - select the brushes to move or pass \"ids\""};
  }

  if (!mdl::moveToEntity(map, nodes, target))
  {
    throw McpError{"those nodes could not be moved into that entity"};
  }

  return QJsonObject{{"entity", toJson(context, target, Detail::Standard)}};
}

} // namespace

void registerGeometryCommands(McpCommandRegistry& registry)
{
  registry.add(
    {"transform",
     "Move, rotate, scale, flip or shear the selection",
     "op, delta?, angle?, axis?, center?, factors?, to_bounds?, side?, snap?"},
    transform);

  registry.add(
    {"edit.duplicate",
     "Duplicate the selection, optionally offsetting and repeating it",
     "offset?, count?"},
    duplicate);

  registry.add(
    {"edit.delete", "Delete the selection, or specific nodes", "ids?"}, deleteNodes);

  registry.add(
    {"edit.vertices",
     "Snap, move, add or remove brush vertices",
     "action, positions?, delta?, position?, snap_to?"},
    vertices);

  registry.add(
    {"edit.extrude",
     "Push the selected faces along their normal (or by an explicit delta)",
     "distance | delta"},
    extrude);

  registry.add(
    {"edit.move_to_entity",
     "Move brushes into an existing brush entity",
     "entity_id, ids?"},
    moveToEntity);
}

} // namespace tb::mcp
