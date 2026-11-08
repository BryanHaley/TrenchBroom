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
#include "mcp/McpArgs.h"
#include "mcp/McpCommands.h"
#include "mcp/McpBuildUtils.h"
#include "mcp/McpContext.h"
#include "mcp/McpError.h"
#include "mcp/McpJson.h"
#include "mcp/McpPrefabLibrary.h"
#include "mcp/McpSerialize.h"
#include "mdl/Brush.h"
#include "mdl/BrushFace.h"
#include "mdl/BrushNode.h"
#include "mdl/Grid.h"
#include "mdl/GroupNode.h"
#include "mdl/Map.h"
#include "mdl/MapFormat.h"
#include "mdl/Map_CopyPaste.h"
#include "mdl/Map_Geometry.h"
#include "mdl/BrushFaceHandle.h"
#include "gl/MaterialManager.h"
#include "gl/Material.h"
#include "mdl/Map_Brushes.h"
#include "mdl/UpdateBrushFaceAttributes.h"
#include "mdl/Map_Groups.h"
#include "mdl/Map_Selection.h"
#include "mdl/PasteType.h"
#include "mdl/Selection.h"
#include "mdl/Transaction.h"
#include "mdl/WorldNode.h"

#include "kd/string_compare.h"

#include "vm/scalar.h"

#include <algorithm>
#include <set>
#include <string>
#include <vector>

namespace tb::mcp
{
namespace
{

McpPrefabLibrary& library()
{
  // One library for the process; cheap to keep, and reloaded on request.
  static auto instance = McpPrefabLibrary{};
  return instance;
}

QJsonObject collectionToJson(const PrefabCollection& collection)
{
  auto json = QJsonObject{
    {"name", toQString(collection.name)},
    {"prefab_count", collection.prefabCount},
    {"path", toQString(collection.path.string())},
  };
  if (!collection.credit.empty())
  {
    json["credit"] = toQString(collection.credit);
  }
  if (!collection.license.empty())
  {
    json["license"] = toQString(collection.license);
  }
  if (!collection.mapFormat.empty())
  {
    json["map_format"] = toQString(collection.mapFormat);
  }
  return json;
}

QJsonObject prefabToJson(const Prefab& prefab, const bool full)
{
  auto tags = QJsonArray{};
  for (const auto& tag : prefab.tags)
  {
    tags.append(toQString(tag));
  }

  auto json = QJsonObject{
    {"id", toQString(prefab.id)},
    {"name", toQString(prefab.name)},
    {"category", toQString(prefab.category)},
    {"collection", toQString(prefab.collection)},
    {"size", toJson(prefab.size)},
    {"tags", tags},
    {"description", toQString(prefab.description)},
  };

  if (!full)
  {
    return json;
  }

  json["brush_count"] = prefab.brushCount;
  json["entity_count"] = prefab.entityCount;
  json["entities"] = prefab.entities;
  json["source_bounds"] = toJson(prefab.bounds);
  json["geometry"] = toQString(prefab.geometryPath.string());

  auto materials = QJsonArray{};
  for (const auto& material : prefab.materials)
  {
    materials.append(toQString(material));
  }
  if (!materials.isEmpty())
  {
    json["break_materials"] = materials;
  }

  auto textures = QJsonArray{};
  for (const auto& texture : prefab.textures)
  {
    textures.append(toQString(texture));
  }
  json["textures"] = textures;

  return json;
}

/**
 * How well a prefab answers a free-text search; 0 means it does not.
 *
 * Name, id and tag hits rank far above description hits, because every prefab's
 * description ends with a sentence about what its whole category is good for - searching
 * for "charger" should not return every interactive prefab just because that sentence
 * mentions chargers.
 */
int searchScore(const Prefab& prefab, const std::string& search)
{
  if (search.empty())
  {
    return 1;
  }

  auto score = 0;
  if (
    kdl::ci::str_is_equal(prefab.name, search)
    || kdl::ci::str_is_equal(prefab.id, search))
  {
    score += 100;
  }
  if (kdl::ci::str_contains(prefab.name, search))
  {
    score += 50;
  }
  if (kdl::ci::str_contains(prefab.id, search))
  {
    score += 30;
  }
  for (const auto& tag : prefab.tags)
  {
    if (kdl::ci::str_is_equal(tag, search))
    {
      score += 40;
    }
    else if (kdl::ci::str_contains(tag, search))
    {
      score += 15;
    }
  }
  if (kdl::ci::str_contains(prefab.category, search))
  {
    score += 20;
  }
  if (kdl::ci::str_contains(prefab.description, search))
  {
    score += 1;
  }
  return score;
}

QJsonValue list(McpContext& context, const McpArgs& args)
{
  unused(context);

  auto& prefabLibrary = library();
  if (args.boolean("reload", false))
  {
    prefabLibrary.reload();
  }
  else
  {
    prefabLibrary.ensureLoaded();
  }

  const auto search = args.string("search", "");
  const auto category = args.string("category", "");
  const auto collection = args.string("collection", "");
  const auto requiredTags = args.stringArray("tags");
  const auto maxSize = args.optionalVec3("max_size");
  const auto offset = args.count("offset", 0u);
  const auto limit = args.count("limit", 40u);

  auto found = std::vector<std::pair<int, const Prefab*>>{};
  for (const auto& prefab : prefabLibrary.prefabs())
  {
    const auto score = searchScore(prefab, search);
    if (score == 0)
    {
      continue;
    }
    if (!category.empty() && !kdl::ci::str_contains(prefab.category, category))
    {
      continue;
    }
    if (!collection.empty() && !kdl::ci::str_is_equal(prefab.collection, collection))
    {
      continue;
    }
    if (maxSize && (prefab.size.x() > maxSize->x() || prefab.size.y() > maxSize->y()
                    || prefab.size.z() > maxSize->z()))
    {
      continue;
    }
    const auto hasAllTags =
      std::all_of(requiredTags.begin(), requiredTags.end(), [&](const auto& tag) {
        return std::find(prefab.tags.begin(), prefab.tags.end(), tag)
               != prefab.tags.end();
      });
    if (!hasAllTags)
    {
      continue;
    }
    found.emplace_back(score, &prefab);
  }

  // Best matches first; ties keep the library's own order, which is by category and size.
  std::stable_sort(found.begin(), found.end(), [](const auto& lhs, const auto& rhs) {
    return lhs.first > rhs.first;
  });

  auto results = QJsonArray{};
  for (size_t i = offset;
       i < found.size() && (limit == 0u || results.size() < static_cast<int>(limit));
       ++i)
  {
    results.append(prefabToJson(*found[i].second, false));
  }

  auto categories = QJsonArray{};
  for (const auto& name : [&] {
         auto names = std::set<std::string>{};
         for (const auto& prefab : prefabLibrary.prefabs())
         {
           names.insert(prefab.category);
         }
         return names;
       }())
  {
    categories.append(toQString(name));
  }

  auto collections = QJsonArray{};
  for (const auto& installed : prefabLibrary.collections())
  {
    collections.append(collectionToJson(installed));
  }

  auto json = QJsonObject{
    {"total", static_cast<int>(found.size())},
    {"offset", static_cast<int>(offset)},
    {"returned", results.size()},
    {"categories", categories},
    {"collections", collections},
    {"prefabs", results},
  };

  if (prefabLibrary.prefabs().empty())
  {
    auto paths = QJsonArray{};
    for (const auto& path : McpPrefabLibrary::searchPaths())
    {
      paths.append(toQString(path.string()));
    }
    json["hint"] =
      "no prefab collections found; build one with "
      "tools/trenchbroom-mcp/extract_prefabs.py";
    json["searched"] = paths;
  }

  if (!prefabLibrary.problems().empty())
  {
    auto problems = QJsonArray{};
    for (const auto& problem : prefabLibrary.problems())
    {
      problems.append(toQString(problem));
    }
    json["problems"] = problems;
  }

  return json;
}

QJsonValue describe(McpContext& context, const McpArgs& args)
{
  unused(context);

  auto& prefabLibrary = library();
  prefabLibrary.ensureLoaded();

  auto ids = args.stringArray("id");
  if (ids.empty())
  {
    ids.push_back(args.requireString("id"));
  }

  auto results = QJsonArray{};
  for (const auto& id : ids)
  {
    results.append(prefabToJson(prefabLibrary.require(id), true));
  }
  return QJsonObject{{"prefabs", results}};
}

/** Where in the prefab's own bounds the caller's position refers to. */
vm::vec3d anchorPoint(const vm::bbox3d& bounds, const std::string& anchor)
{
  const auto center = bounds.center();
  if (anchor == "center")
  {
    return center;
  }
  if (anchor == "min")
  {
    return bounds.min;
  }
  if (anchor == "top")
  {
    return vm::vec3d{center.x(), center.y(), bounds.max.z()};
  }
  // "base": the middle of the footprint, at floor level, which is how a designer thinks
  // about dropping an object into a room.
  return vm::vec3d{center.x(), center.y(), bounds.min.z()};
}

QJsonValue place(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  auto& prefabLibrary = library();
  prefabLibrary.ensureLoaded();

  const auto& prefab = prefabLibrary.require(args.requireString("id"));
  const auto anchor =
    args.enumValue("anchor", {"base", "center", "min", "top", "source"}, "base");
  const auto rotation = args.number("rotation", 0.0);

  const auto text = prefab.readGeometry();

  auto transaction = mdl::Transaction{map, "Place " + prefab.name};

  if (mdl::paste(map, text) != mdl::PasteType::Node)
  {
    transaction.cancel();
    throwMcpError(
      "prefab \"{}\" could not be pasted into a {} map - check the TrenchBroom console "
      "for the parse error",
      prefab.id,
      mdl::formatName(map.worldNode().mapFormat()));
  }

  const auto pastedBounds = map.selectionBounds();
  if (!pastedBounds)
  {
    transaction.cancel();
    throwMcpError("prefab \"{}\" pasted no geometry", prefab.id);
  }

  auto target = vm::vec3d{};
  if (anchor != "source")
  {
    target = args.requireVec3("position");
    if (args.boolean("snap", true))
    {
      target = map.grid().snap(target);
    }

    const auto delta = target - anchorPoint(*pastedBounds, anchor);
    if (
      !vm::is_zero(delta, vm::Cd::almost_zero()) && !mdl::translateSelection(map, delta))
    {
      transaction.cancel();
      throwMcpError(
        "prefab \"{}\" could not be moved to {} - it may fall outside the world bounds",
        prefab.id,
        toString(target));
    }
  }
  else
  {
    target = anchorPoint(*pastedBounds, "base");
  }

  if (rotation != 0.0)
  {
    // Rotating about the anchor keeps the prefab where it was placed.
    const auto center = anchor == "source" ? map.selectionBounds()->center() : target;
    if (!mdl::rotateSelection(map, center, vm::vec3d{0, 0, 1}, vm::to_radians(rotation)))
    {
      transaction.cancel();
      throwMcpError(
        "prefab \"{}\" could not be rotated by {} degrees", prefab.id, rotation);
    }
  }

  // A prefab is dropped at a position the caller worked out from a plan, which knows
  // nothing about what is already standing there. Check it the same way the builders do.
  const auto collidePolicy =
    args.enumValue("collide", {"off", "warn", "refuse"}, "warn");
  auto collisions = QJsonObject{};
  if (collidePolicy != "off")
  {
    auto placed = std::vector<mdl::Brush>{};
    auto placedNodes = std::vector<const mdl::Node*>{};
    for (const auto* brushNode : map.selection().allBrushes())
    {
      placed.push_back(brushNode->brush());
      placedNodes.push_back(brushNode);
    }

    const auto report = findCollisions(
      map, placed, args.number("joint_tolerance", 16.0), placedNodes);
    if (report.penetrations > 0u)
    {
      if (collidePolicy == "refuse")
      {
        transaction.cancel();
        throwMcpError(
          "prefab \"{}\" would pass through geometry that is already at {} - move it, or "
          "pass collide \"warn\" to place it anyway",
          prefab.id,
          toString(target));
      }
      collisions["penetrations"] = static_cast<int>(report.penetrations);
      collisions["warning"] =
        "this prefab passes through geometry that was already there - it was placed "
        "anyway; check it or move it";
    }
  }

  // Half-Life prefabs reference Half-Life textures. If the open map does not have those
  // WADs loaded the geometry is still correct, but every face will be untextured, and it
  // is much better to say so than to let it be discovered in a screenshot.
  auto missing = std::set<std::string>{};
  for (const auto* brushNode : map.selection().allBrushes())
  {
    for (const auto& face : brushNode->brush().faces())
    {
      if (!face.material())
      {
        missing.insert(face.materialName());
      }
    }
  }

  // Prefabs name their materials the way the editor they came from did - bare, with no
  // collection prefix. A map whose materials live in folders therefore resolves none of
  // them, and the prefab arrives as a featureless grey mass that reads as unfinished
  // geometry rather than as a crate. Where the same name exists under some collection,
  // point the face at it; the whole library is unusable otherwise.
  auto remapped = QJsonObject{};
  if (!missing.empty() && args.boolean("remap_materials", true))
  {
    const auto prefabBrushes = map.selection().allBrushes();

    for (const auto& name : missing)
    {
      auto replacement = std::string{};
      for (const auto* candidate : map.materialManager().materials())
      {
        const auto& full = candidate->name();
        const auto slash = full.find_last_of('/');
        const auto base = slash == std::string::npos ? full : full.substr(slash + 1u);
        if (kdl::ci::str_is_equal(base, name))
        {
          replacement = full;
          break;
        }
      }
      if (replacement.empty())
      {
        continue;
      }

      auto handles = std::vector<mdl::BrushFaceHandle>{};
      for (auto* brushNode : prefabBrushes)
      {
        const auto& faces = brushNode->brush().faces();
        for (auto i = size_t{0}; i < faces.size(); ++i)
        {
          if (faces[i].materialName() == name)
          {
            handles.emplace_back(brushNode, i);
          }
        }
      }
      if (handles.empty())
      {
        continue;
      }

      mdl::deselectAll(map);
      mdl::selectBrushFaces(map, handles);
      auto request = mdl::UpdateBrushFaceAttributes{};
      request.materialName = replacement;
      mdl::setBrushFaceAttributes(map, request);
      remapped[toQString(name)] = toQString(replacement);
    }

    mdl::deselectAll(map);
    mdl::selectNodes(map, {prefabBrushes.begin(), prefabBrushes.end()});

    for (const auto& key : remapped.keys())
    {
      missing.erase(key.toStdString());
    }
  }

  auto json = QJsonObject{
    {"prefab", prefabToJson(prefab, false)},
    {"placed_at", toJson(target)},
    {"anchor", toQString(anchor)},
    {"rotation", rotation},
  };
  for (auto it = collisions.begin(); it != collisions.end(); ++it)
  {
    json[it.key()] = it.value();
  }
  if (!remapped.isEmpty())
  {
    json["remapped_materials"] = remapped;
  }

  if (args.boolean("group", true))
  {
    const auto groupName = args.string("group_name", prefab.name);
    if (auto* groupNode = mdl::groupSelectedNodes(map, groupName))
    {
      json["group"] = toJson(context, *groupNode, Detail::Summary);
    }
  }

  json["bounds"] = toJson(*map.selectionBounds());
  json["selection"] = selectionToJson(context, map, Detail::Summary);

  if (!missing.empty())
  {
    auto names = QJsonArray{};
    auto shown = 0;
    for (const auto& name : missing)
    {
      if (shown++ < 12)
      {
        names.append(toQString(name));
      }
    }
    json["missing_materials"] = names;
    json["missing_material_count"] = static_cast<int>(missing.size());
    json["missing_materials_hint"] =
      "these textures are not loaded in this map; add the matching WADs (Map > Map "
      "Properties) or the prefab will render untextured";
  }

  transaction.commit();
  return json;
}

} // namespace

void registerPrefabCommands(McpCommandRegistry& registry)
{
  registry.add(
    {"prefab.list",
     "Browse the installed prefab collections by category, tag, size or free text",
     "search?, category?, collection?, tags?, max_size?, offset?, limit?, reload?"},
    list);

  registry.add(
    {"prefab.describe",
     "Full detail for one or more prefabs: entities, break materials, textures and "
     "source "
     "bounds",
     "id, filter?"},
    describe);

  registry.add(
    {"prefab.place",
     "Place a prefab in the map at a position, optionally rotated and grouped",
     "id, position, anchor?, rotation?, snap?, group?, group_name?, collide?, joint_tolerance?, remap_materials?"},
    place);
}

} // namespace tb::mcp
