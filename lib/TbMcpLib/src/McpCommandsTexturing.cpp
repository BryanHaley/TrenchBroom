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
#include "fs/DiskIO.h"
#include "fs/PathInfo.h"
#include "fs/TraversalMode.h"
#include "gl/MaterialManager.h"
#include "mcp/McpArgs.h"
#include "mcp/McpBuildUtils.h"
#include "mcp/McpCommands.h"
#include "mcp/McpContext.h"
#include "mcp/McpError.h"
#include "mcp/McpJson.h"
#include "mcp/McpSerialize.h"
#include "mdl/Brush.h"
#include "mdl/BrushFace.h"
#include "mdl/BrushFaceHandle.h"
#include "mdl/BrushNode.h"
#include "mdl/EditorContext.h"
#include "mdl/EntityDefinitionManager.h"
#include "mdl/GameConfig.h"
#include "mdl/GameInfo.h"
#include "mdl/Map.h"
#include "mdl/Map_Assets.h"
#include "mdl/Map_Brushes.h"
#include "mdl/Map_Entities.h"
#include "mdl/Map_Selection.h"
#include "mdl/Map_World.h"
#include "mdl/PushSelection.h"
#include "mdl/Selection.h"
#include "mdl/Transaction.h"
#include "mdl/UpdateBrushFaceAttributes.h"
#include "mdl/UvCoordSystem.h"
#include "mdl/WadPropertyUtils.h"
#include "mdl/WorldNode.h"

#include "kd/string_compare.h"

#include <algorithm>
#include <string>
#include <vector>

namespace tb::mcp
{
namespace
{

QJsonArray flagsToJson(const mdl::FlagsConfig& config)
{
  auto result = QJsonArray{};
  for (const auto& flag : config.flags)
  {
    result.append(QJsonObject{
      {"name", toQString(flag.name)},
      {"value", flag.value},
      {"description", toQString(flag.description)},
    });
  }
  return result;
}

/**
 * The mods a game directory offers, which is every subdirectory except the game's own
 * default one. TrenchBroom finds textures and entity definitions through the mod search
 * path, so a map with no mod set usually cannot resolve either.
 */
std::vector<std::string> availableMods(const mdl::GameInfo& gameInfo)
{
  const auto gamePath = pref(gameInfo.gamePathPreference);
  if (gamePath.empty() || fs::Disk::pathInfo(gamePath) != fs::PathInfo::Directory)
  {
    return {};
  }

  const auto defaultMod =
    gameInfo.gameConfig.fileSystemConfig.searchPath.filename().string();

  auto result = std::vector<std::string>{};
  fs::Disk::find(
    gamePath,
    fs::TraversalMode::Flat,
    fs::makePathInfoPathMatcher({fs::PathInfo::Directory}))
    | kdl::transform([&](const auto& subDirs) {
        for (const auto& subDir : subDirs)
        {
          auto name = subDir.filename().string();
          if (!kdl::ci::str_is_equal(name, defaultMod))
          {
            result.push_back(std::move(name));
          }
        }
      })
    | kdl::transform_error([](auto) {});

  std::sort(result.begin(), result.end());
  return result;
}

QJsonValue game(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  const auto& gameInfo = map.gameInfo();

  const auto action = args.enumValue(
    "action",
    {"info", "set_path", "set_mods", "add_mod", "remove_mod", "reload"},
    "info");

  if (action == "set_path")
  {
    const auto path = std::filesystem::path{args.requireString("path")};
    if (fs::Disk::pathInfo(path) != fs::PathInfo::Directory)
    {
      throwMcpError("path: \"{}\" is not a directory", path.string());
    }
    auto& prefs = PreferenceManager::instance();
    prefs.set(gameInfo.gamePathPreference, path);
    prefs.saveChanges();
    mdl::reloadMaterialCollections(map);
    mdl::reloadEntityDefinitions(map);
  }
  else if (action == "set_mods" || action == "add_mod" || action == "remove_mod")
  {
    auto mods = action == "set_mods" ? std::vector<std::string>{} : mdl::enabledMods(map);
    for (const auto& mod : args.stringArray("mods"))
    {
      if (action == "remove_mod")
      {
        mods.erase(std::remove(mods.begin(), mods.end(), mod), mods.end());
      }
      else if (std::find(mods.begin(), mods.end(), mod) == mods.end())
      {
        mods.push_back(mod);
      }
    }
    mdl::setEnabledMods(map, mods);
  }
  else if (action == "reload")
  {
    mdl::reloadMaterialCollections(map);
    mdl::reloadEntityDefinitions(map);
  }

  const auto gamePath = pref(gameInfo.gamePathPreference);
  const auto materialCount = map.materialManager().materials().size();
  const auto definitionCount = map.entityDefinitionManager().definitions().size();

  auto json = QJsonObject{
    {"game", toQString(gameInfo.gameConfig.name)},
    {"game_path", toQString(gamePath.string())},
    {"game_path_exists", fs::Disk::pathInfo(gamePath) == fs::PathInfo::Directory},
    {"default_mod", toQString(mdl::defaultMod(map))},
    {"enabled_mods", toJson(mdl::enabledMods(map))},
    {"available_mods", toJson(availableMods(gameInfo))},
    {"material_count", static_cast<int>(materialCount)},
    {"entity_definition_count", static_cast<int>(definitionCount)},
  };

  auto searchPaths = QJsonArray{};
  for (const auto& path : mdl::externalSearchPaths(map))
  {
    searchPaths.append(toQString(path.string()));
  }
  json["search_paths"] = searchPaths;

  // Without a game path and a mod, TrenchBroom cannot find the palette, the WADs or the
  // FGD, and every face comes out untextured. Say so rather than leaving it to be
  // discovered in a screenshot.
  auto problems = QJsonArray{};
  if (gamePath.empty())
  {
    problems.append("no game path is set - use action \"set_path\"");
  }
  else if (fs::Disk::pathInfo(gamePath) != fs::PathInfo::Directory)
  {
    problems.append(toQString("the game path " + gamePath.string() + " does not exist"));
  }
  if (materialCount == 0u)
  {
    problems.append(
      "no materials are loaded - check the game path, the enabled mods, and map.wads");
  }
  if (definitionCount == 0u)
  {
    problems.append("no entity definitions are loaded - check the game path and mods");
  }
  if (!problems.isEmpty())
  {
    json["problems"] = problems;
  }

  return json;
}

QJsonValue textureLock(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  auto& editorContext = map.editorContext();

  // Alignment lock keeps textures put when brushes move or rotate; UV lock does the same
  // while vertices are dragged. Both are off-by-default traps when editing textured
  // geometry from a script, because the texture silently slides.
  if (const auto alignment = args.optionalBoolean("alignment"))
  {
    editorContext.setAlignmentLock(*alignment);
  }
  if (const auto uv = args.optionalBoolean("uv"))
  {
    editorContext.setUvLock(*uv);
  }

  return QJsonObject{
    {"alignment", editorContext.alignmentLock()},
    {"uv", editorContext.uvLock()},
  };
}

QJsonValue surfaceFlags(McpContext& context, const McpArgs& args)
{
  unused(args);
  auto& map = context.requireMap();
  const auto& config = map.gameInfo().gameConfig.faceAttribsConfig;

  return QJsonObject{
    {"game", toQString(map.gameInfo().gameConfig.name)},
    {"surface_flags", flagsToJson(config.surfaceFlags)},
    {"content_flags", flagsToJson(config.contentFlags)},
  };
}

std::vector<std::string> wadPaths(mdl::Map& map, const std::string& key)
{
  if (const auto* value = map.worldNode().entity().property(key))
  {
    return mdl::splitWadProperty(*value);
  }
  return {};
}

QJsonValue wads(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  const auto action = args.enumValue(
    "action", {"list", "add", "remove", "set", "enable", "disable", "reload"}, "list");

  const auto& materialConfig = map.gameInfo().gameConfig.materialConfig;
  const auto wadKey = materialConfig.property;

  if (action == "reload")
  {
    mdl::reloadMaterialCollections(map);
  }
  else if (action == "add" || action == "remove" || action == "set")
  {
    if (!wadKey)
    {
      throwMcpError(
        "this game ({}) does not load materials from a worldspawn key - use the enable "
        "and disable actions to choose material collections instead",
        map.gameInfo().gameConfig.name);
    }

    auto paths = action == "set" ? std::vector<std::string>{} : wadPaths(map, *wadKey);
    for (const auto& path : args.stringArray("paths"))
    {
      if (action == "remove")
      {
        paths.erase(std::remove(paths.begin(), paths.end(), path), paths.end());
      }
      else if (std::find(paths.begin(), paths.end(), path) == paths.end())
      {
        paths.push_back(path);
      }
    }

    // The key lives on worldspawn, which is what an empty selection targets.
    const auto pushSelection = mdl::PushSelection{map};
    auto transaction = mdl::Transaction{map, "Set " + *wadKey};
    mdl::deselectAll(map);
    if (!mdl::setEntityProperty(map, *wadKey, mdl::joinWadProperty(paths)))
    {
      transaction.cancel();
      throwMcpError("the {} property could not be set", *wadKey);
    }
    transaction.commit();
  }
  else if (action == "enable" || action == "disable")
  {
    auto enabled = mdl::enabledMaterialCollections(map);
    for (const auto& path : args.stringArray("paths"))
    {
      const auto asPath = std::filesystem::path{path};
      if (action == "disable")
      {
        enabled.erase(std::remove(enabled.begin(), enabled.end(), asPath), enabled.end());
      }
      else if (std::find(enabled.begin(), enabled.end(), asPath) == enabled.end())
      {
        enabled.push_back(asPath);
      }
    }
    mdl::setEnabledMaterialCollections(map, enabled);
  }

  auto json = QJsonObject{};
  if (wadKey)
  {
    json["property"] = toQString(*wadKey);
    auto list = QJsonArray{};
    for (const auto& path : wadPaths(map, *wadKey))
    {
      list.append(toQString(path));
    }
    json["wads"] = list;
  }

  const auto toArray = [](const std::vector<std::filesystem::path>& paths) {
    auto array = QJsonArray{};
    for (const auto& path : paths)
    {
      array.append(toQString(path.string()));
    }
    return array;
  };
  json["enabled_collections"] = toArray(mdl::enabledMaterialCollections(map));
  json["disabled_collections"] = toArray(mdl::disabledMaterialCollections(map));
  json["material_count"] = static_cast<int>(map.materialManager().materials().size());

  return json;
}

/** The face a UV copy reads from, given a brush id and a face index. */
mdl::BrushFaceHandle requireFaceHandle(McpContext& context, const McpArgs& args)
{
  auto& node = context.requireNode(static_cast<uint64_t>(args.requireInt("brush_id")));
  auto* brushNode = dynamic_cast<mdl::BrushNode*>(&node);
  if (!brushNode)
  {
    throwMcpError(
      "brush_id: node {} is a {}, not a brush",
      args.requireInt("brush_id"),
      nodeTypeName(node));
  }

  const auto faceIndex = args.count("face_index", 0u);
  if (faceIndex >= brushNode->brush().faceCount())
  {
    throwMcpError(
      "face_index: brush {} has {} faces, so index {} is out of range",
      args.requireInt("brush_id"),
      brushNode->brush().faceCount(),
      faceIndex);
  }
  return mdl::BrushFaceHandle{brushNode, faceIndex};
}

QJsonValue uvTransfer(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  if (!map.selection().hasAnyBrushFaces())
  {
    throw McpError{"no faces are selected - select the faces to change first"};
  }

  const auto action = args.requireEnum("action", {"copy", "shear", "rotate", "reset"});

  if (action == "copy")
  {
    const auto source = requireFaceHandle(context, args.requireObject("from"));
    const auto snapshot = source.face().takeUvCoordSystemSnapshot();
    if (!snapshot)
    {
      throw McpError{
        "the source face's UV coordinate system cannot be copied in this map format"};
    }

    const auto wrapName = args.enumValue("wrap", {"projection", "rotation"}, "rotation");
    const auto wrap =
      wrapName == "projection" ? mdl::WrapStyle::Projection : mdl::WrapStyle::Rotation;

    if (!mdl::copyUv(
          map, *snapshot, source.face().uvAttributes(), source.face().boundary(), wrap))
    {
      throw McpError{"the UV alignment could not be copied to the selected faces"};
    }
  }
  else if (action == "shear")
  {
    if (!mdl::shearUv(map, args.requireVec2("factors")))
    {
      throw McpError{"the selected faces could not be sheared"};
    }
  }
  else if (action == "rotate")
  {
    // This turns the UV axes themselves, which is not the same as setting the rotation
    // attribute; use face.attributes for that.
    if (!mdl::rotateUv(map, static_cast<float>(args.requireNumber("angle"))))
    {
      throw McpError{"the selected faces' UV axes could not be rotated"};
    }
  }
  else
  {
    const auto& defaults =
      map.gameInfo().gameConfig.faceAttribsConfig.defaultUvAttributes;
    const auto toParaxial = args.boolean("paraxial", false);
    if (!mdl::setBrushFaceAttributes(
          map, toParaxial ? mdl::resetAllToParaxial(defaults) : mdl::resetAll(defaults)))
    {
      throw McpError{"the selected faces could not be reset"};
    }
  }

  return QJsonObject{
    {"action", toQString(action)},
    {"faces", static_cast<int>(map.selection().allBrushFaces().size())},
  };
}

} // namespace

void registerTexturingCommands(McpCommandRegistry& registry)
{
  registry.add(
    {"map.game",
     "Read or set the game directory and the enabled mods, and reload assets. "
     "TrenchBroom "
     "finds textures, palettes and entity definitions through these, so check here first "
     "when nothing is loaded",
     "action?, path?, mods?"},
    game);

  registry.add(
    {"map.texture_lock",
     "Read or set alignment lock and UV lock. Turn alignment lock on before moving or "
     "rotating textured geometry, or the textures slide",
     "alignment?, uv?"},
    textureLock);

  registry.add(
    {"query.surface_flags",
     "The surface and content flags this game defines, with their names and bit values",
     ""},
    surfaceFlags);

  registry.add(
    {"map.wads",
     "List, add, remove or replace the WADs a map loads, enable or disable material "
     "collections, or reload them from disk",
     "action?, paths?"},
    wads);

  registry.add(
    {"face.uv_transfer",
     "Copy UV alignment from one face onto the selected faces, shear them, turn their UV "
     "axes, or reset them to the game defaults",
     "action, from?, factors?, angle?, wrap?, paraxial?"},
    uvTransfer);
}

} // namespace tb::mcp
