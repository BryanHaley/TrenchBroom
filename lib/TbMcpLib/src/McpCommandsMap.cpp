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

#include "base/PreferenceManager.h"
#include "gl/MaterialManager.h"
#include "mcp/McpArgs.h"
#include "mcp/McpCommands.h"
#include "mcp/McpContext.h"
#include "mcp/McpError.h"
#include "mcp/McpJson.h"
#include "mcp/McpSerialize.h"
#include "mdl/EditorContext.h"
#include "mdl/EntityDefinitionManager.h"
#include "mdl/GameConfig.h"
#include "mdl/GameInfo.h"
#include "mdl/Grid.h"
#include "mdl/GroupNode.h"
#include "mdl/Layer.h"
#include "mdl/LayerNode.h"
#include "mdl/Map.h"
#include "mdl/MapFormat.h"
#include "mdl/Map_Groups.h"
#include "mdl/Map_Layers.h"
#include "mdl/Map_NodeLocking.h"
#include "mdl/Map_NodeVisibility.h"
#include "mdl/Map_Nodes.h"
#include "mdl/Map_Selection.h"
#include "mdl/Map_World.h"
#include "mdl/Node.h"
#include "mdl/SoftMapBounds.h"
#include "mdl/Transaction.h"
#include "mdl/WorldNode.h"
#include "ui/MapDocument.h"

#include "kd/overload.h"

#include <map>
#include <string>

namespace tb::mcp
{
namespace
{

struct NodeCounts
{
  int layers = 0;
  int groups = 0;
  int entities = 0;
  int brushes = 0;
  int patches = 0;
};

void countNodes(const mdl::Node& node, NodeCounts& counts)
{
  for (const auto* child : node.children())
  {
    const auto type = nodeTypeName(*child);
    if (type == "layer")
    {
      ++counts.layers;
    }
    else if (type == "group")
    {
      ++counts.groups;
    }
    else if (type == "entity")
    {
      ++counts.entities;
    }
    else if (type == "brush")
    {
      ++counts.brushes;
    }
    else if (type == "patch")
    {
      ++counts.patches;
    }
    countNodes(*child, counts);
  }
}

mdl::LayerNode& requireLayer(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  if (const auto name = args.optionalString("layer"))
  {
    for (auto* layerNode : map.worldNode().allLayers())
    {
      if (layerNode->name() == *name)
      {
        return *layerNode;
      }
    }
    throwMcpError("layer: there is no layer named \"{}\"", *name);
  }

  if (const auto id = args.optionalInt("id"))
  {
    auto& node = context.requireNode(static_cast<uint64_t>(*id));
    if (auto* layerNode = dynamic_cast<mdl::LayerNode*>(&node))
    {
      return *layerNode;
    }
    throwMcpError("id: node {} is a {}, not a layer", *id, nodeTypeName(node));
  }

  throw McpError{"this action needs a \"layer\" name or an \"id\""};
}

QJsonValue status(McpContext& context, const McpArgs& args)
{
  unused(args);

  auto& document = context.requireDocument();
  auto& map = document.map();

  auto counts = NodeCounts{};
  countNodes(map.worldNode(), counts);

  const auto softBounds = mdl::softMapBounds(map);

  auto json = QJsonObject{
    {"path", toQString(map.path().string())},
    {"filename", toQString(map.filename())},
    {"persistent", map.persistent()},
    {"modified", map.modified()},
    {"game", toQString(map.gameInfo().gameConfig.name)},
    {"map_format", toQString(mdl::formatName(map.worldNode().mapFormat()))},
    {"world_bounds", toJson(map.worldBounds())},
    {"current_material", toQString(map.currentMaterialName())},
    {"game_path", toQString(pref(map.gameInfo().gamePathPreference).string())},
    {"material_count", static_cast<int>(map.materialManager().materials().size())},
    {"entity_definition_count",
     static_cast<int>(map.entityDefinitionManager().definitions().size())},
    {"grid",
     QJsonObject{
       {"size", map.grid().size()},
       {"actual_size", map.grid().actualSize()},
       {"snap", map.grid().snap()},
     }},
    {"counts",
     QJsonObject{
       {"layers", counts.layers},
       {"groups", counts.groups},
       {"entities", counts.entities},
       {"brushes", counts.brushes},
       {"patches", counts.patches},
     }},
    {"selection", selectionToJson(context, map, Detail::Summary)},
    {"undo",
     QJsonObject{
       {"can_undo", map.canUndoCommand()},
       {"can_redo", map.canRedoCommand()},
       {"next_undo",
        map.undoCommandName() ? QJsonValue{toQString(*map.undoCommandName())}
                              : QJsonValue{}},
       {"next_redo",
        map.redoCommandName() ? QJsonValue{toQString(*map.redoCommandName())}
                              : QJsonValue{}},
     }},
  };

  if (auto* currentLayer = map.editorContext().currentLayer())
  {
    json["current_layer"] = toQString(currentLayer->name());
  }

  // Assets not loading is the single most common reason a session goes wrong, so it is
  // reported up front rather than waiting to be noticed.
  if (
    map.materialManager().materials().empty()
    || map.entityDefinitionManager().definitions().empty())
  {
    json["assets_warning"] =
      "no materials and/or entity definitions are loaded - call map.game to check the "
      "game path and enabled mods";
  }

  if (softBounds.bounds)
  {
    json["soft_map_bounds"] = toJson(*softBounds.bounds);
  }

  const auto& enabledModsList = mdl::enabledMods(map);
  if (!enabledModsList.empty())
  {
    json["mods"] = toJson(enabledModsList);
  }

  return json;
}

QJsonValue save(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  if (const auto path = args.optionalString("path"))
  {
    requireSuccess(map.saveAs(std::filesystem::path{*path}), "could not save the map");
  }
  else
  {
    if (!map.persistent())
    {
      throw McpError{
        "this map has never been saved, so it has no path yet - pass \"path\""};
    }
    requireSuccess(map.save(), "could not save the map");
  }

  return QJsonObject{
    {"path", toQString(map.path().string())},
    {"modified", map.modified()},
  };
}

QJsonValue undo(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  const auto count = args.count("count", 1u);

  auto undone = QJsonArray{};
  for (size_t i = 0u; i < count && map.canUndoCommand(); ++i)
  {
    undone.append(toQString(*map.undoCommandName()));
    map.undoCommand();
  }

  return QJsonObject{
    {"undone", undone},
    {"can_undo", map.canUndoCommand()},
    {"can_redo", map.canRedoCommand()},
  };
}

QJsonValue redo(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  const auto count = args.count("count", 1u);

  auto redone = QJsonArray{};
  for (size_t i = 0u; i < count && map.canRedoCommand(); ++i)
  {
    redone.append(toQString(*map.redoCommandName()));
    map.redoCommand();
  }

  return QJsonObject{
    {"redone", redone},
    {"can_undo", map.canUndoCommand()},
    {"can_redo", map.canRedoCommand()},
  };
}

QJsonValue grid(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  auto& mapGrid = map.grid();

  if (const auto size = args.optionalInt("size"))
  {
    // Bound to locals because Grid::MinSize/MaxSize have no out-of-line definition.
    const auto minSize = int{mdl::Grid::MinSize};
    const auto maxSize = int{mdl::Grid::MaxSize};
    if (*size < minSize || *size > maxSize)
    {
      throwMcpError(
        "size: expected a power-of-two exponent between {} and {}; the grid spacing is "
        "2^size units",
        minSize,
        maxSize);
    }
    mapGrid.setSize(*size);
  }

  if (const auto snap = args.optionalBoolean("snap"); snap && *snap != mapGrid.snap())
  {
    mapGrid.toggleSnap();
  }

  return QJsonObject{
    {"size", mapGrid.size()},
    {"actual_size", mapGrid.actualSize()},
    {"snap", mapGrid.snap()},
  };
}

QJsonValue currentMaterial(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  if (const auto name = args.optionalString("name"))
  {
    map.setCurrentMaterialName(*name);
  }

  return QJsonObject{{"name", toQString(map.currentMaterialName())}};
}

QJsonValue layers(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  const auto action = args.enumValue(
    "action",
    {"list",
     "create",
     "rename",
     "set_current",
     "move_selection",
     "hide",
     "show",
     "isolate",
     "omit_from_export"},
    "list");

  if (action == "create")
  {
    const auto name = args.requireString("name");
    auto layer = mdl::Layer{name};

    const auto customLayers = map.worldNode().customLayersUserSorted();
    layer.setSortIndex(
      !customLayers.empty() ? customLayers.back()->layer().sortIndex() + 1 : 0);

    auto* layerNode = new mdl::LayerNode{std::move(layer)};

    auto transaction = mdl::Transaction{map, "Create Layer " + name};
    if (mdl::addNodes(map, {{&map.worldNode(), {layerNode}}}).empty())
    {
      transaction.cancel();
      throwMcpError("could not create the layer \"{}\"", name);
    }
    if (args.boolean("set_current", true))
    {
      mdl::setCurrentLayer(map, layerNode);
    }
    transaction.commit();

    return QJsonObject{{"layer", layerToJson(context, *layerNode)}};
  }

  if (action == "rename")
  {
    auto& layerNode = requireLayer(context, args);
    mdl::renameLayer(map, &layerNode, args.requireString("name"));
    return QJsonObject{{"layer", layerToJson(context, layerNode)}};
  }

  if (action == "set_current")
  {
    auto& layerNode = requireLayer(context, args);
    // Setting the layer that is already current is a no-op, not a mistake: a batch that
    // sets its layer up front should not fail because the previous batch left it there.
    if (mdl::canSetCurrentLayer(map, &layerNode))
    {
      mdl::setCurrentLayer(map, &layerNode);
    }
    return QJsonObject{{"current_layer", toQString(layerNode.name())}};
  }

  if (action == "move_selection")
  {
    auto& layerNode = requireLayer(context, args);
    if (!mdl::canMoveSelectedNodesToLayer(map, &layerNode))
    {
      throw McpError{
        "the selection cannot be moved to that layer - select whole objects first"};
    }
    mdl::moveSelectedNodesToLayer(map, &layerNode);
    return QJsonObject{{"moved_to", toQString(layerNode.name())}};
  }

  if (action == "hide" || action == "isolate")
  {
    auto& layerNode = requireLayer(context, args);
    const auto layerNodes = std::vector<mdl::LayerNode*>{&layerNode};
    if (action == "hide")
    {
      mdl::hideLayers(map, layerNodes);
    }
    else
    {
      mdl::isolateLayers(map, layerNodes);
    }
    return QJsonObject{{"layer", layerToJson(context, layerNode)}};
  }

  if (action == "show")
  {
    auto& layerNode = requireLayer(context, args);
    mdl::showNodes(map, {&layerNode});
    return QJsonObject{{"layer", layerToJson(context, layerNode)}};
  }

  if (action == "omit_from_export")
  {
    auto& layerNode = requireLayer(context, args);
    const auto omit = args.boolean("value", true);
    mdl::setOmitLayerFromExport(map, &layerNode, omit);
    return QJsonObject{{"layer", layerToJson(context, layerNode)}};
  }

  auto result = QJsonArray{};
  for (auto* layerNode : map.worldNode().allLayersUserSorted())
  {
    auto json = layerToJson(context, *layerNode);
    json["current"] = layerNode == map.editorContext().currentLayer();
    result.append(json);
  }
  return QJsonObject{{"layers", result}};
}

QJsonValue groups(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  const auto action = args.requireEnum(
    "action",
    {"create", "ungroup", "open", "close", "rename", "linked_duplicate", "separate"});

  if (action == "create")
  {
    const auto name = args.string("name", "Unnamed");
    if (auto* groupNode = mdl::groupSelectedNodes(map, name))
    {
      return QJsonObject{{"group", toJson(context, *groupNode, Detail::Summary)}};
    }
    throw McpError{"nothing groupable is selected"};
  }

  if (action == "ungroup")
  {
    mdl::ungroupSelectedNodes(map);
    return QJsonObject{{"selection", selectionToJson(context, map, Detail::Summary)}};
  }

  if (action == "open")
  {
    auto& node = context.requireNode(static_cast<uint64_t>(args.requireInt("id")));
    auto* groupNode = dynamic_cast<mdl::GroupNode*>(&node);
    if (!groupNode)
    {
      throwMcpError(
        "id: node {} is a {}, not a group", args.requireInt("id"), nodeTypeName(node));
    }
    mdl::openGroup(map, *groupNode);
    return QJsonObject{{"open_group", toJson(context, *groupNode, Detail::Summary)}};
  }

  if (action == "close")
  {
    mdl::closeGroup(map);
    return QJsonObject{{"ok", true}};
  }

  if (action == "rename")
  {
    mdl::renameSelectedGroups(map, args.requireString("name"));
    return QJsonObject{{"selection", selectionToJson(context, map, Detail::Summary)}};
  }

  if (action == "linked_duplicate")
  {
    if (!mdl::canCreateLinkedDuplicate(map))
    {
      throw McpError{"select exactly one group to create a linked duplicate of"};
    }
    if (auto* groupNode = mdl::createLinkedDuplicate(map))
    {
      return QJsonObject{{"group", toJson(context, *groupNode, Detail::Summary)}};
    }
    throw McpError{"the linked duplicate could not be created"};
  }

  if (!mdl::canSeparateSelectedLinkedGroups(map))
  {
    throw McpError{"the selected groups are not part of a link set"};
  }
  mdl::separateSelectedLinkedGroups(map, true);
  return QJsonObject{{"selection", selectionToJson(context, map, Detail::Summary)}};
}

QJsonValue visibility(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  const auto action = args.requireEnum(
    "action", {"hide", "isolate", "show_all", "reset", "lock", "unlock", "reset_lock"});

  const auto ids = args.idArray("ids");
  const auto nodes = context.requireNodes(ids);

  if (action == "hide")
  {
    if (nodes.empty())
    {
      mdl::hideSelectedNodes(map);
    }
    else
    {
      mdl::hideNodes(map, nodes);
    }
  }
  else if (action == "isolate")
  {
    mdl::isolateSelectedNodes(map);
  }
  else if (action == "show_all")
  {
    mdl::showAllNodes(map);
  }
  else if (action == "reset")
  {
    mdl::resetNodeVisibility(map, nodes.empty() ? map.selection().nodes : nodes);
  }
  else if (action == "lock")
  {
    mdl::lockNodes(map, nodes.empty() ? map.selection().nodes : nodes);
  }
  else if (action == "unlock")
  {
    mdl::unlockNodes(map, nodes.empty() ? map.selection().nodes : nodes);
  }
  else
  {
    mdl::resetNodeLockingState(map, nodes.empty() ? map.selection().nodes : nodes);
  }

  return QJsonObject{{"ok", true}, {"action", toQString(action)}};
}

} // namespace

void registerMapCommands(McpCommandRegistry& registry)
{
  registry.add(
    {"map.status",
     "Overview of the open map: path, format, game, grid, node counts, selection and "
     "undo state",
     ""},
    status);

  registry.add({"map.save", "Save the map, optionally to a new path", "path?"}, save);

  registry.add({"map.undo", "Undo the last edit(s)", "count?"}, undo);
  registry.add({"map.redo", "Redo the last undone edit(s)", "count?"}, redo);

  registry.add(
    {"map.grid",
     "Read or change the grid size (2^size units) and snapping",
     "size?, snap?"},
    grid);

  registry.add(
    {"map.material",
     "Read or set the material applied to newly created brushes",
     "name?"},
    currentMaterial);

  registry.add(
    {"map.layers",
     "List, create, rename, hide, isolate layers, or move the selection between them",
     "action, name?, id?, layer?, value?, set_current?"},
    layers);

  registry.add(
    {"map.groups",
     "Group or ungroup the selection, open/close a group, or work with linked groups",
     "action, name?, id?"},
    groups);

  registry.add(
    {"map.visibility",
     "Hide, isolate, show, lock or unlock nodes (defaults to the selection)",
     "action, ids?"},
    visibility);
}

} // namespace tb::mcp
