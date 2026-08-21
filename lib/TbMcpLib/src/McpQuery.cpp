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

#include "mcp/McpQuery.h"

#include "mcp/McpArgs.h"
#include "mcp/McpError.h"
#include "mcp/McpSerialize.h"
#include "mdl/Brush.h"
#include "mdl/BrushFace.h"
#include "mdl/BrushNode.h"
#include "mdl/Entity.h"
#include "mdl/EntityNodeBase.h"
#include "mdl/LayerNode.h"
#include "mdl/Map.h"
#include "mdl/Node.h"
#include "mdl/WorldNode.h"

#include "kd/string_compare.h"

#include <algorithm>

namespace tb::mcp
{
namespace
{

bool matchesGlob(const std::string& value, const std::string& pattern)
{
  return kdl::ci::str_matches_glob(value, pattern);
}

const mdl::LayerNode* containingLayer(const mdl::Node& node)
{
  for (const auto* current = &node; current != nullptr; current = current->parent())
  {
    if (const auto* layerNode = dynamic_cast<const mdl::LayerNode*>(current))
    {
      return layerNode;
    }
  }
  return nullptr;
}

bool matchesMaterial(const mdl::Node& node, const std::string& pattern)
{
  const auto* brushNode = dynamic_cast<const mdl::BrushNode*>(&node);
  if (!brushNode)
  {
    return false;
  }
  const auto& faces = brushNode->brush().faces();
  return std::any_of(faces.begin(), faces.end(), [&](const auto& face) {
    return matchesGlob(face.materialName(), pattern);
  });
}

bool matchesEntity(
  const mdl::Node& node,
  const std::optional<std::string>& classname,
  const std::optional<std::string>& propertyKey,
  const std::optional<std::string>& propertyValue)
{
  const auto* entityNode = dynamic_cast<const mdl::EntityNodeBase*>(&node);
  if (!entityNode)
  {
    return false;
  }

  const auto& entity = entityNode->entity();

  if (classname && !matchesGlob(entity.classname(), *classname))
  {
    return false;
  }

  if (propertyKey)
  {
    const auto* value = entity.property(*propertyKey);
    if (!value)
    {
      return false;
    }
    if (propertyValue && !matchesGlob(*value, *propertyValue))
    {
      return false;
    }
  }

  return true;
}

bool matches(const mdl::Node& node, const NodeFilter& filter)
{
  if (!filter.types.empty())
  {
    const auto type = nodeTypeName(node);
    if (std::find(filter.types.begin(), filter.types.end(), type) == filter.types.end())
    {
      return false;
    }
  }

  if (filter.selected && node.selected() != *filter.selected)
  {
    return false;
  }

  if (filter.visibleOnly && !node.visible())
  {
    return false;
  }

  if (filter.name && !matchesGlob(node.name(), *filter.name))
  {
    return false;
  }

  if (filter.classname || filter.propertyKey)
  {
    if (!matchesEntity(node, filter.classname, filter.propertyKey, filter.propertyValue))
    {
      return false;
    }
  }

  if (filter.material && !matchesMaterial(node, *filter.material))
  {
    return false;
  }

  if (filter.layer)
  {
    const auto* layerNode = containingLayer(node);
    if (!layerNode || !matchesGlob(layerNode->name(), *filter.layer))
    {
      return false;
    }
  }

  const auto bounds = node.logicalBounds();

  if (filter.within && !filter.within->contains(bounds))
  {
    return false;
  }

  if (filter.touching && !filter.touching->intersects(bounds))
  {
    return false;
  }

  if (filter.nearPoint)
  {
    // Distance to the node's bounding box, so a large brush counts as near when any part
    // of it is within the radius.
    const auto closest = vm::max(bounds.min, vm::min(bounds.max, *filter.nearPoint));
    if (vm::distance(closest, *filter.nearPoint) > filter.nearRadius)
    {
      return false;
    }
  }

  return true;
}

void collect(mdl::Node& node, const NodeFilter& filter, std::vector<mdl::Node*>& result)
{
  if (matches(node, filter))
  {
    result.push_back(&node);
  }
  for (auto* child : node.children())
  {
    collect(*child, filter, result);
  }
}

} // namespace

bool NodeFilter::isEmpty() const
{
  return types.empty() && !classname && !material && !name && !layer && !selected
         && !propertyKey && !within && !touching && !nearPoint && !visibleOnly;
}

NodeFilter parseNodeFilter(const McpArgs& args)
{
  auto filter = NodeFilter{};

  for (const auto& type : args.stringArray("type"))
  {
    if (
      type != "world" && type != "layer" && type != "group" && type != "entity"
      && type != "brush" && type != "patch")
    {
      throwMcpError(
        "type: expected one of [world, layer, group, entity, brush, patch], got \"{}\"",
        type);
    }
    filter.types.push_back(type);
  }

  filter.classname = args.optionalString("classname");
  filter.material = args.optionalString("material");
  filter.name = args.optionalString("name");
  filter.layer = args.optionalString("layer");
  filter.selected = args.optionalBoolean("selected");
  filter.within = args.optionalBounds("within");
  filter.touching = args.optionalBounds("touching");
  filter.visibleOnly = args.boolean("visible_only", false);

  if (const auto property = args.optionalObject("property"))
  {
    filter.propertyKey = property->requireString("key");
    filter.propertyValue = property->optionalString("value");
  }

  if (const auto nearArgs = args.optionalObject("near"))
  {
    filter.nearPoint = nearArgs->requireVec3("point");
    filter.nearRadius = nearArgs->requireNumber("radius");
    if (filter.nearRadius < 0.0)
    {
      throw McpError{"near.radius: expected a non-negative distance"};
    }
  }

  return filter;
}

std::vector<mdl::Node*> findNodes(mdl::Map& map, const NodeFilter& filter)
{
  auto result = std::vector<mdl::Node*>{};
  collect(map.worldNode(), filter, result);
  return result;
}

} // namespace tb::mcp
