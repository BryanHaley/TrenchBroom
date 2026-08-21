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

#include "gl/Material.h"
#include "gl/MaterialManager.h"
#include "gl/Texture.h"
#include "mcp/McpArgs.h"
#include "mcp/McpCommands.h"
#include "mcp/McpContext.h"
#include "mcp/McpError.h"
#include "mcp/McpJson.h"
#include "mcp/McpQuery.h"
#include "mcp/McpSerialize.h"
#include "mdl/Brush.h"
#include "mdl/BrushFace.h"
#include "mdl/BrushNode.h"
#include "mdl/Entity.h"
#include "mdl/EntityNode.h"
#include "mdl/EntityNodeBase.h"
#include "mdl/GroupNode.h"
#include "mdl/Issue.h"
#include "mdl/LayerNode.h"
#include "mdl/Map.h"
#include "mdl/Map_CopyPaste.h"
#include "mdl/Map_Selection.h"
#include "mdl/Node.h"
#include "mdl/PatchNode.h"
#include "mdl/PushSelection.h"
#include "mdl/Selection.h"
#include "mdl/Validator.h"
#include "mdl/WorldNode.h"

#include "kd/overload.h"
#include "kd/string_compare.h"

#include <algorithm>
#include <map>
#include <optional>
#include <string>

namespace tb::mcp
{
namespace
{

std::vector<const mdl::Issue*> collectIssues(mdl::Map& map)
{
  const auto validators = map.worldNode().registeredValidators();

  auto issues = std::vector<const mdl::Issue*>{};
  const auto collect = [&](auto& node) {
    for (auto* issue : node.issues(validators))
    {
      if (!issue->hidden())
      {
        issues.push_back(issue);
      }
    }
  };

  map.worldNode().accept(kdl::overload(
    [&](auto&& thisLambda, mdl::WorldNode& worldNode) {
      collect(worldNode);
      worldNode.visitChildren(thisLambda);
    },
    [&](auto&& thisLambda, mdl::LayerNode& layerNode) {
      collect(layerNode);
      layerNode.visitChildren(thisLambda);
    },
    [&](auto&& thisLambda, mdl::GroupNode& groupNode) {
      collect(groupNode);
      groupNode.visitChildren(thisLambda);
    },
    [&](auto&& thisLambda, mdl::EntityNode& entityNode) {
      collect(entityNode);
      entityNode.visitChildren(thisLambda);
    },
    [&](mdl::BrushNode& brushNode) { collect(brushNode); },
    [&](mdl::PatchNode& patchNode) { collect(patchNode); }));

  return issues;
}

QJsonValue queryNodes(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  const auto filter = parseNodeFilter(args);
  const auto detail = detailFromString(args.string("detail", "summary"));
  const auto offset = args.count("offset", 0u);
  const auto limit = args.count("limit", 100u);

  auto nodes = findNodes(map, filter);

  // The world node matches an empty filter but is never what a caller means by "the
  // objects in my map", so it is only returned when explicitly asked for by type.
  if (filter.types.empty())
  {
    nodes.erase(
      std::remove_if(
        nodes.begin(),
        nodes.end(),
        [](const auto* node) {
          const auto type = nodeTypeName(*node);
          return type == "world" || type == "layer";
        }),
      nodes.end());
  }

  const auto total = nodes.size();
  const auto begin = std::min(offset, total);
  const auto end = limit == 0u ? total : std::min(begin + limit, total);

  auto page = std::vector<mdl::Node*>{
    nodes.begin() + static_cast<ptrdiff_t>(begin),
    nodes.begin() + static_cast<ptrdiff_t>(end)};

  return QJsonObject{
    {"total", static_cast<int>(total)},
    {"offset", static_cast<int>(begin)},
    {"returned", static_cast<int>(page.size())},
    {"truncated", end < total},
    {"nodes", toJson(context, page, detail)},
  };
}

QJsonValue queryNode(McpContext& context, const McpArgs& args)
{
  const auto detail = detailFromString(args.string("detail", "full"));

  auto ids = args.idArray("ids");
  if (ids.empty())
  {
    ids.push_back(static_cast<uint64_t>(args.requireInt("id")));
  }

  auto nodes = context.requireNodes(ids);
  const auto includeChildren = args.boolean("include_children", false);

  if (includeChildren)
  {
    auto expanded = std::vector<mdl::Node*>{};
    for (auto* node : nodes)
    {
      expanded.push_back(node);
      for (auto* child : node->children())
      {
        expanded.push_back(child);
      }
    }
    nodes = std::move(expanded);
  }

  return QJsonObject{{"nodes", toJson(context, nodes, detail)}};
}

QJsonValue querySelection(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  const auto detail = detailFromString(args.string("detail", "summary"));
  return selectionToJson(context, map, detail);
}

QJsonValue queryMaterials(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  const auto search = args.string("search", "");
  const auto usedOnly = args.boolean("used_only", false);
  const auto limit = args.count("limit", 200u);

  auto matches = std::vector<const gl::Material*>{};
  for (const auto* material : map.materialManager().materials())
  {
    if (usedOnly && material->usageCount() == 0u)
    {
      continue;
    }
    if (
      !search.empty() && !kdl::ci::str_matches_glob(material->name(), search)
      && !kdl::ci::str_contains(material->name(), search))
    {
      continue;
    }
    matches.push_back(material);
  }

  auto result = QJsonArray{};
  for (size_t i = 0u; i < matches.size() && (limit == 0u || i < limit); ++i)
  {
    const auto* material = matches[i];
    auto materialJson = QJsonObject{
      {"name", toQString(material->name())},
      {"usage_count", static_cast<int>(material->usageCount())},
    };
    if (const auto* texture = gl::getTexture(material))
    {
      materialJson["width"] = static_cast<int>(texture->width());
      materialJson["height"] = static_cast<int>(texture->height());
    }
    result.append(materialJson);
  }

  return QJsonObject{
    {"total", static_cast<int>(matches.size())},
    {"returned", result.size()},
    {"materials", result},
  };
}

QJsonValue queryIssues(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  const auto limit = args.count("limit", 100u);

  const auto issues = collectIssues(map);

  auto byDescription = std::map<std::string, int>{};
  auto result = QJsonArray{};
  for (const auto* issue : issues)
  {
    ++byDescription[issue->description()];
    if (limit == 0u || static_cast<size_t>(result.size()) < limit)
    {
      result.append(QJsonObject{
        {"description", toQString(issue->description())},
        {"line", static_cast<int>(issue->lineNumber())},
        {"node", toJson(context, issue->node(), Detail::Summary)},
      });
    }
  }

  auto summary = QJsonArray{};
  for (const auto& [description, count] : byDescription)
  {
    summary.append(
      QJsonObject{{"description", toQString(description)}, {"count", count}});
  }

  return QJsonObject{
    {"total", static_cast<int>(issues.size())},
    {"by_kind", summary},
    {"issues", result},
  };
}

QJsonValue queryMapText(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  const auto ids = args.idArray("ids");
  if (!ids.empty())
  {
    // Serializing arbitrary nodes means selecting them; the previous selection is put
    // back so this stays a read-only operation from the caller's point of view.
    const auto pushSelection = mdl::PushSelection{map};
    mdl::deselectAll(map);
    mdl::selectNodes(map, context.requireNodes(ids));
    return QJsonObject{{"text", toQString(mdl::serializeSelectedNodes(map))}};
  }

  if (!map.selection().hasAny())
  {
    throw McpError{"nothing is selected - select something or pass \"ids\""};
  }

  const auto text = map.selection().hasBrushFaces() && !map.selection().hasNodes()
                      ? mdl::serializeSelectedBrushFaces(map)
                      : mdl::serializeSelectedNodes(map);
  return QJsonObject{{"text", toQString(text)}};
}

QJsonValue queryStats(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  const auto limit = args.count("limit", 40u);

  auto byClassname = std::map<std::string, int>{};
  auto byMaterial = std::map<std::string, int>{};
  auto brushCount = 0;
  auto faceCount = 0;
  auto contentBounds = std::optional<vm::bbox3d>{};

  const auto allNodes = findNodes(map, NodeFilter{});
  for (auto* node : allNodes)
  {
    if (const auto* entityNode = dynamic_cast<const mdl::EntityNodeBase*>(node))
    {
      ++byClassname[entityNode->entity().classname()];
    }
    if (const auto* brushNode = dynamic_cast<const mdl::BrushNode*>(node))
    {
      ++brushCount;
      for (const auto& face : brushNode->brush().faces())
      {
        ++faceCount;
        ++byMaterial[face.materialName()];
      }
    }

    // The world node has no bounds of its own, so the extent of the map is the union of
    // what it actually contains.
    if (const auto& bounds = node->logicalBounds(); !bounds.is_empty())
    {
      contentBounds = contentBounds ? vm::merge(*contentBounds, bounds) : bounds;
    }
  }

  const auto toSortedArray = [&](const std::map<std::string, int>& counts) {
    auto entries = std::vector<std::pair<std::string, int>>{counts.begin(), counts.end()};
    std::sort(entries.begin(), entries.end(), [](const auto& lhs, const auto& rhs) {
      return lhs.second != rhs.second ? lhs.second > rhs.second : lhs.first < rhs.first;
    });

    auto array = QJsonArray{};
    for (size_t i = 0u; i < entries.size() && (limit == 0u || i < limit); ++i)
    {
      array.append(QJsonObject{
        {"name", toQString(entries[i].first)},
        {"count", entries[i].second},
      });
    }
    return array;
  };

  return QJsonObject{
    {"brush_count", brushCount},
    {"face_count", faceCount},
    {"bounds", contentBounds ? toJson(*contentBounds) : QJsonObject{{"empty", true}}},
    {"classnames", toSortedArray(byClassname)},
    {"materials", toSortedArray(byMaterial)},
  };
}

} // namespace

void registerQueryCommands(McpCommandRegistry& registry)
{
  registry.add(
    {"query.nodes",
     "Find nodes by type, classname, material, name, layer, property or bounds; the same "
     "filter that `select` takes",
     "type?, classname?, material?, name?, layer?, selected?, property?, within?, "
     "touching?, near?, visible_only?, detail?, offset?, limit?"},
    queryNodes);

  registry.add(
    {"query.node",
     "Full detail for specific nodes: entity properties, brush faces, planes and "
     "vertices",
     "id | ids, detail?, include_children?"},
    queryNode);

  registry.add(
    {"query.selection", "What is currently selected, and its combined bounds", "detail?"},
    querySelection);

  registry.add(
    {"query.materials",
     "List or search the materials (textures) available in this map",
     "search?, used_only?, limit?"},
    queryMaterials);

  registry.add(
    {"query.issues",
     "Run TrenchBroom's map validators and report what they find",
     "limit?"},
    queryIssues);

  registry.add(
    {"query.map_text",
     "The exact .map source for the selection or for specific nodes - use when you need "
     "precise plane definitions",
     "ids?"},
    queryMapText);

  registry.add(
    {"query.stats",
     "Cheap overview of the whole map: counts by classname and by material",
     "limit?"},
    queryStats);
}

} // namespace tb::mcp
