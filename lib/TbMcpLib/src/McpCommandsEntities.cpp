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
#include "mdl/Entity.h"
#include "mdl/EntityDefinition.h"
#include "mdl/EntityDefinitionManager.h"
#include "mdl/EntityNode.h"
#include "mdl/EntityProperties.h"
#include "mdl/Grid.h"
#include "mdl/Map.h"
#include "mdl/Map_Brushes.h"
#include "mdl/Map_Entities.h"
#include "mdl/Map_Selection.h"
#include "mdl/PropertyDefinition.h"
#include "mdl/PushSelection.h"
#include "mdl/Selection.h"
#include "mdl/UpdateBrushFaceAttributes.h"
#include "mdl/Transaction.h"

#include "kd/string_compare.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

namespace tb::mcp
{
namespace
{

const mdl::EntityDefinition& requireDefinition(
  mdl::Map& map, const std::string& classname)
{
  const auto& manager = map.entityDefinitionManager();
  if (const auto* definition = manager.definition(classname))
  {
    return *definition;
  }

  // A wrong classname is the most common mistake here, so spend a little effort on
  // pointing at the intended one.
  auto suggestions = std::vector<std::string>{};
  for (const auto& definition : manager.definitions())
  {
    if (kdl::ci::str_contains(definition.name, classname))
    {
      suggestions.push_back(definition.name);
      if (suggestions.size() >= 8u)
      {
        break;
      }
    }
  }

  if (!suggestions.empty())
  {
    throwMcpError(
      "there is no entity definition for \"{}\" in this game's FGD - did you mean one of "
      "[{}]?",
      classname,
      kdl::str_join(suggestions, ", "));
  }
  throwMcpError(
    "there is no entity definition for \"{}\" in this game's FGD - use fgd.search to "
    "find one",
    classname);
}

void applyProperties(mdl::Map& map, const McpArgs& args)
{
  if (const auto properties = args.optionalObject("properties"))
  {
    for (const auto& key : properties->keys())
    {
      mdl::setEntityProperty(map, key, properties->requireString(key));
    }
  }
}

QJsonValue fgdSearch(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  const auto text = args.string("text", "");
  const auto type = args.enumValue("type", {"any", "point", "brush"}, "any");
  const auto usedOnly = args.boolean("used_only", false);
  const auto limit = args.count("limit", 50u);

  auto matches = std::vector<const mdl::EntityDefinition*>{};
  for (const auto& definition : map.entityDefinitionManager().definitions())
  {
    const auto definitionType = mdl::getType(definition);
    if (type == "point" && definitionType != mdl::EntityDefinitionType::Point)
    {
      continue;
    }
    if (type == "brush" && definitionType != mdl::EntityDefinitionType::Brush)
    {
      continue;
    }
    if (usedOnly && definition.usageCount() == 0u)
    {
      continue;
    }
    if (
      !text.empty() && !kdl::ci::str_contains(definition.name, text)
      && !kdl::ci::str_contains(definition.description, text)
      && !kdl::ci::str_matches_glob(definition.name, text))
    {
      continue;
    }
    matches.push_back(&definition);
  }

  // Exact and prefix matches first: searching for "light" should not bury `light` under
  // `light_fluoro`.
  std::stable_sort(matches.begin(), matches.end(), [&](const auto* lhs, const auto* rhs) {
    const auto rank = [&](const mdl::EntityDefinition* definition) {
      if (text.empty())
      {
        return 2;
      }
      if (kdl::ci::str_is_equal(definition->name, text))
      {
        return 0;
      }
      return kdl::ci::str_is_prefix(definition->name, text) ? 1 : 2;
    };
    return rank(lhs) < rank(rhs);
  });

  auto result = QJsonArray{};
  for (size_t i = 0u; i < matches.size() && (limit == 0u || i < limit); ++i)
  {
    result.append(entityDefinitionToJson(*matches[i], false));
  }

  return QJsonObject{
    {"total", static_cast<int>(matches.size())},
    {"returned", result.size()},
    {"definitions", result},
  };
}

QJsonValue fgdDescribe(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  auto result = QJsonArray{};
  auto classnames = args.stringArray("classname");
  if (classnames.empty())
  {
    classnames.push_back(args.requireString("classname"));
  }

  for (const auto& classname : classnames)
  {
    result.append(entityDefinitionToJson(requireDefinition(map, classname), true));
  }

  return QJsonObject{{"definitions", result}};
}

/**
 * The tool material a brush entity's faces should carry, or empty when it renders
 * normally.
 *
 * Trigger volumes, clip and ladder brushes are invisible at runtime, and giving them a
 * real material is a mistake with two costs: the compiler builds and lights faces nobody
 * will ever see, and the editor fills up with large solid-looking boxes that hide the
 * geometry behind them. Every mapper knows to reach for SKIP here; nothing was reminding
 * this one, so it is now the default.
 */
std::string toolMaterialFor(const std::string& classname)
{
  if (classname.starts_with("trigger_"))
  {
    return "SKIP";
  }
  if (classname == "func_ladder" || classname == "func_monsterclip")
  {
    return "CLIP";
  }
  return {};
}

QJsonValue entityCreate(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  const auto classname = args.requireString("classname");
  const auto& definition = requireDefinition(map, classname);
  const auto isPointEntity = mdl::getType(definition) == mdl::EntityDefinitionType::Point;

  auto transaction = mdl::Transaction{map, "Create " + classname};

  if (isPointEntity)
  {
    auto origin = args.vec3("origin", vm::vec3d{0, 0, 0});
    if (args.boolean("snap", true))
    {
      origin = map.grid().snap(origin);
    }

    auto* entityNode = mdl::createPointEntity(map, definition, origin);
    if (!entityNode)
    {
      transaction.cancel();
      throwMcpError("could not create \"{}\" at {}", classname, toString(origin));
    }

    applyProperties(map, args);

    if (!transaction.commit())
    {
      throwMcpError("could not create \"{}\"", classname);
    }
    return QJsonObject{{"entity", toJson(context, *entityNode, Detail::Standard)}};
  }

  if (const auto ids = args.idArray("ids"); !ids.empty())
  {
    mdl::deselectAll(map);
    mdl::selectNodes(map, context.requireNodes(ids));
  }

  if (!map.selection().hasOnlyGeometryNodes() || !map.selection().hasNodes())
  {
    transaction.cancel();
    throwMcpError(
      "\"{}\" is a brush entity, so it needs brushes: select them first or pass \"ids\"",
      classname);
  }

  // Retexture before the brushes become the entity, while they are still the selection.
  const auto toolMaterial = args.string("tool_material", toolMaterialFor(classname));
  if (!toolMaterial.empty())
  {
    auto request = mdl::UpdateBrushFaceAttributes{};
    request.materialName = toolMaterial;
    mdl::setBrushFaceAttributes(map, request);
  }

  auto* entityNode = mdl::createBrushEntity(map, definition);
  if (!entityNode)
  {
    transaction.cancel();
    throwMcpError("could not create the brush entity \"{}\"", classname);
  }

  applyProperties(map, args);

  if (!transaction.commit())
  {
    throwMcpError("could not create \"{}\"", classname);
  }
  auto json = QJsonObject{{"entity", toJson(context, *entityNode, Detail::Standard)}};
  if (!toolMaterial.empty())
  {
    json["tool_material"] = toQString(toolMaterial);
  }
  return json;
}

QJsonValue entityProperties(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  const auto action =
    args.enumValue("action", {"set", "remove", "rename", "flag"}, "set");

  // Working on explicit ids is a convenience: the underlying operations all act on the
  // selection, so the selection is swapped in and restored around the change.
  const auto ids = args.idArray("ids");
  auto pushSelection = std::optional<mdl::PushSelection>{};
  if (!ids.empty())
  {
    pushSelection.emplace(map);
    mdl::deselectAll(map);
    mdl::selectNodes(map, context.requireNodes(ids));
  }

  if (!map.selection().hasAny())
  {
    throw McpError{"no entity is selected - select one or pass \"ids\""};
  }

  auto transaction = mdl::Transaction{map, "Change Entity Properties"};
  auto changed = 0;

  if (action == "set")
  {
    if (const auto properties = args.optionalObject("properties"))
    {
      for (const auto& key : properties->keys())
      {
        if (mdl::setEntityProperty(map, key, properties->requireString(key)))
        {
          ++changed;
        }
      }
    }
    else
    {
      if (mdl::setEntityProperty(
            map, args.requireString("key"), args.requireString("value")))
      {
        ++changed;
      }
    }
  }
  else if (action == "remove")
  {
    auto keys = args.stringArray("keys");
    if (keys.empty())
    {
      keys.push_back(args.requireString("key"));
    }
    for (const auto& key : keys)
    {
      if (mdl::removeEntityProperty(map, key))
      {
        ++changed;
      }
    }
  }
  else if (action == "rename")
  {
    if (mdl::renameEntityProperty(
          map, args.requireString("key"), args.requireString("new_key")))
    {
      ++changed;
    }
  }
  else
  {
    const auto key = args.string("key", mdl::EntityPropertyKeys::Spawnflags);
    const auto value = args.boolean("value", true);

    auto flagIndex = std::optional<size_t>{};
    if (const auto index = args.optionalInt("flag_index"))
    {
      flagIndex = static_cast<size_t>(*index);
    }
    else
    {
      // FGD flags are written as bit values (1, 2, 4, …) but the map operation takes a
      // bit index, so convert.
      const auto flagValue = args.requireInt("flag_value");
      if (flagValue <= 0 || (flagValue & (flagValue - 1)) != 0)
      {
        throwMcpError("flag_value: expected a single power of two, got {}", flagValue);
      }
      flagIndex = static_cast<size_t>(std::lround(std::log2(double(flagValue))));
    }

    if (mdl::updateEntitySpawnflag(map, key, *flagIndex, value))
    {
      ++changed;
    }
  }

  if (changed == 0)
  {
    transaction.cancel();
    throw McpError{"nothing changed - the selection may not contain any entity"};
  }
  transaction.commit();

  return QJsonObject{
    {"changed", changed},
    {"selection", selectionToJson(context, map, Detail::Standard)},
  };
}

} // namespace

void registerEntityCommands(McpCommandRegistry& registry)
{
  registry.add(
    {"fgd.search",
     "Search the game's entity definitions by name or description",
     "text?, type?, used_only?, limit?"},
    fgdSearch);

  registry.add(
    {"fgd.describe",
     "Full FGD detail for a classname: every property, its type, default, choices and "
     "spawnflags",
     "classname"},
    fgdDescribe);

  registry.add(
    {"entity.create",
     "Create a point entity at a position, or turn the selected brushes into a brush "
     "entity",
     "classname, origin?, properties?, ids?, snap?, tool_material?"},
    entityCreate);

  registry.add(
    {"entity.properties",
     "Set, remove or rename properties, or toggle a spawnflag, on the selected entities",
     "action?, key?, value?, properties?, keys?, new_key?, flag_index?, flag_value?, "
     "ids?"},
    entityProperties);
}

} // namespace tb::mcp
