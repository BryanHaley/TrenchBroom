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

#include "mcp/McpArchitecture.h"
#include "mcp/McpArgs.h"
#include "mcp/McpBuildUtils.h"
#include "mcp/McpCommands.h"
#include "mcp/McpContext.h"
#include "mcp/McpError.h"
#include "mcp/McpJson.h"
#include "mcp/McpSerialize.h"
#include "mcp/McpShapes.h"
#include "mdl/Brush.h"
#include "mdl/BrushNode.h"
#include "mdl/Grid.h"
#include "mdl/GroupNode.h"
#include "mdl/Map.h"
#include "mdl/Map_Geometry.h"
#include "mdl/Map_Groups.h"
#include "mdl/Map_Selection.h"
#include "mdl/Selection.h"
#include "mdl/Transaction.h"

#include "vm/scalar.h"

#include <string>
#include <vector>

namespace tb::mcp
{
namespace
{

QJsonValue finish(
  McpContext& context,
  mdl::Map& map,
  std::vector<mdl::Brush> brushes,
  const McpArgs& args,
  const std::string& what,
  QJsonObject extra = {})
{
  const auto count = static_cast<int>(brushes.size());

  auto transaction = mdl::Transaction{map, what};
  const auto brushNodes = addBrushes(map, std::move(brushes), true);
  if (brushNodes.empty())
  {
    transaction.cancel();
    throwMcpError("{} could not be added to the map", what);
  }

  auto json = extra;
  json["brush_count"] = count;

  if (const auto groupName = args.optionalString("group"))
  {
    if (auto* groupNode = mdl::groupSelectedNodes(map, *groupName))
    {
      json["group"] = toJson(context, *groupNode, Detail::Summary);
    }
  }

  json["bounds"] = toJson(*map.selectionBounds());
  json["selection"] = selectionToJson(context, map, Detail::Summary);

  transaction.commit();
  return json;
}

QJsonValue buildWall(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  const auto builder = makeBrushBuilder(map);
  const auto material = args.string("material", map.currentMaterialName());

  const auto path = parseWallPath(args);
  const auto height = args.number("height", 128.0);
  const auto thickness = args.number("thickness", std::max(map.grid().actualSize(), 8.0));
  const auto closed = args.boolean("closed", false);

  if (height <= 0.0 || thickness <= 0.0)
  {
    throw McpError{"height/thickness: both must be positive"};
  }

  auto brushSets = shapes::BrushSet{};
  const auto segments = closed ? path.size() : path.size() - 1u;
  for (size_t i = 0u; i < segments; ++i)
  {
    for (auto& piece : wallSegmentWithOpenings(
           path[i],
           path[(i + 1u) % path.size()],
           height,
           thickness,
           openingsForEdge(args, i, path[i], path[(i + 1u) % path.size()], path[i].z()),
           thickness,
           0.0))
    {
      brushSets.push_back(std::move(piece));
    }
  }

  return finish(
    context,
    map,
    buildBrushes(builder, brushSets, material, "the wall"),
    args,
    "Build Wall");
}

QJsonValue buildArch(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  const auto builder = makeBrushBuilder(map);
  const auto material = args.string("material", map.currentMaterialName());

  const auto style = archStyleFromString(args.enumValue(
    "style",
    {"round", "segmental", "pointed", "horseshoe", "elliptical", "flat"},
    "round"));
  const auto mode = args.enumValue("mode", {"cut", "void", "ring", "wall"}, "cut");
  const auto axis = args.axis("axis", vm::axis::y);
  const auto segments = args.count("segments", 12u);
  const auto width = args.number("width", 96.0);
  const auto rise = args.number("rise", width / 2.0);
  const auto springing = args.number("springing", 64.0);
  const auto depth = args.number("depth", 64.0);

  if (mode == "wall")
  {
    const auto panel = args.requireBounds("panel");
    const auto brushSets =
      shapes::wallWithArch(panel, width, rise, springing, style, axis, segments);
    return finish(
      context,
      map,
      buildBrushes(builder, brushSets, material, "the arched wall"),
      args,
      "Build Arched Wall");
  }

  auto position = args.requireVec3("position");
  if (args.boolean("snap", true))
  {
    position = map.grid().snap(position);
  }

  if (mode == "ring")
  {
    const auto brushSets = shapes::archRing(
      position,
      width,
      rise,
      springing,
      depth,
      args.number("ring_depth", 16.0),
      style,
      axis,
      segments);
    return finish(
      context,
      map,
      buildBrushes(builder, brushSets, material, "the arch ring"),
      args,
      "Build Arch Ring");
  }

  const auto brushSets =
    shapes::archVoid(position, width, rise, springing, depth, style, axis, segments);
  auto brushes = buildBrushes(builder, brushSets, material, "the arched opening");

  if (mode == "void")
  {
    return finish(context, map, std::move(brushes), args, "Build Arch Void");
  }

  auto transaction = mdl::Transaction{map, "Cut Arched Opening"};
  if (addBrushes(map, std::move(brushes), true).empty())
  {
    transaction.cancel();
    throw McpError{"the cutting brushes could not be added to the map"};
  }

  // As with build.doorway, the cut carves every brush the opening touches, which is what
  // you want for an arch through a shared wall.
  if (!mdl::csgSubtract(map))
  {
    transaction.cancel();
    throw McpError{
      "nothing was carved - the arch does not overlap any brush at that position"};
  }
  transaction.commit();

  return QJsonObject{
    {"mode", "cut"},
    {"position", toJson(position)},
    {"selection", selectionToJson(context, map, Detail::Summary)},
  };
}

QJsonValue buildVault(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  const auto builder = makeBrushBuilder(map);
  const auto material = args.string("material", map.currentMaterialName());

  const auto styleName = args.enumValue(
    "style", {"barrel", "groin", "cloister", "dome", "half_dome"}, "barrel");
  const auto style = styleName == "groin"       ? shapes::VaultStyle::Groin
                     : styleName == "cloister"  ? shapes::VaultStyle::Cloister
                     : styleName == "dome"      ? shapes::VaultStyle::Dome
                     : styleName == "half_dome" ? shapes::VaultStyle::HalfDome
                                                : shapes::VaultStyle::Barrel;

  auto bounds = args.requireBounds("bounds");
  if (args.boolean("snap", true))
  {
    bounds = snapBounds(map, bounds);
  }

  const auto brushSets = shapes::vault(
    bounds,
    style,
    args.number("thickness", 16.0),
    args.axis("axis", vm::axis::y),
    args.count("segments", 12u),
    args.count("rings", 5u));

  return finish(
    context,
    map,
    buildBrushes(builder, brushSets, material, "the vault"),
    args,
    "Build Vault",
    QJsonObject{{"style", toQString(styleName)}});
}

QJsonValue buildRoof(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  const auto builder = makeBrushBuilder(map);
  const auto material = args.string("material", map.currentMaterialName());

  const auto styleName = args.enumValue(
    "style",
    {"gable", "hip", "shed", "pyramid", "cone", "spire", "mansard", "sawtooth"},
    "gable");
  const auto style = styleName == "hip"        ? shapes::RoofStyle::Hip
                     : styleName == "shed"     ? shapes::RoofStyle::Shed
                     : styleName == "pyramid"  ? shapes::RoofStyle::Pyramid
                     : styleName == "cone"     ? shapes::RoofStyle::Cone
                     : styleName == "spire"    ? shapes::RoofStyle::Spire
                     : styleName == "mansard"  ? shapes::RoofStyle::Mansard
                     : styleName == "sawtooth" ? shapes::RoofStyle::Sawtooth
                                               : shapes::RoofStyle::Gable;

  auto bounds = args.requireBounds("bounds");
  if (args.boolean("snap", true))
  {
    bounds = snapBounds(map, bounds);
  }

  const auto brushSets = shapes::roof(
    bounds,
    style,
    args.number("peak_height", 96.0),
    args.number("overhang", 0.0),
    args.count("sides", 12u),
    args.count("bays", 4u),
    args.axis("ridge_axis", vm::axis::x));

  return finish(
    context,
    map,
    buildBrushes(builder, brushSets, material, "the roof"),
    args,
    "Build Roof",
    QJsonObject{{"style", toQString(styleName)}});
}

QJsonValue buildColumn(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  const auto builder = makeBrushBuilder(map);
  const auto material = args.string("material", map.currentMaterialName());

  const auto styleName =
    args.enumValue("style", {"round", "square", "fluted", "tapered"}, "round");
  const auto style = styleName == "square"    ? shapes::ColumnStyle::Square
                     : styleName == "fluted"  ? shapes::ColumnStyle::Fluted
                     : styleName == "tapered" ? shapes::ColumnStyle::Tapered
                                              : shapes::ColumnStyle::Round;

  const auto height = args.number("height", 192.0);
  const auto radius = args.number("radius", 24.0);
  const auto sides = args.count("sides", 12u);
  const auto withBase = args.boolean("base", true);
  const auto withCapital = args.boolean("capital", true);

  // A colonnade is the common case, so positions come from an explicit list, from a run
  // between two points, or from a single position.
  auto positions = std::vector<vm::vec3d>{};
  if (const auto along = args.optionalObject("along"))
  {
    const auto from = along->requireVec3("from");
    const auto to = along->requireVec3("to");
    const auto count = along->count("count", 0u);
    const auto spacing = along->number("spacing", 128.0);
    const auto span = vm::length(to - from);
    const auto n =
      count > 0u
        ? count
        : std::max<size_t>(2u, static_cast<size_t>(std::round(span / spacing)) + 1u);
    for (size_t i = 0u; i < n; ++i)
    {
      const auto t = n == 1u ? 0.0 : static_cast<double>(i) / static_cast<double>(n - 1u);
      positions.push_back(from + (to - from) * t);
    }
  }
  else if (args.has("positions"))
  {
    positions = args.vec3Array("positions");
  }
  else
  {
    positions.push_back(args.requireVec3("position"));
  }

  auto brushSets = shapes::BrushSet{};
  for (auto position : positions)
  {
    if (args.boolean("snap", true))
    {
      position = map.grid().snap(position);
    }
    for (auto& brush :
         shapes::column(position, height, radius, style, sides, withBase, withCapital))
    {
      brushSets.push_back(std::move(brush));
    }
  }

  return finish(
    context,
    map,
    buildBrushes(builder, brushSets, material, "the column"),
    args,
    positions.size() > 1u ? "Build Colonnade" : "Build Column",
    QJsonObject{{"columns", static_cast<int>(positions.size())}});
}

QJsonValue buildCatwalk(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  const auto builder = makeBrushBuilder(map);
  const auto material = args.string("material", map.currentMaterialName());

  const auto path = args.vec3Array("path");
  if (path.size() < 2u)
  {
    throw McpError{"path: a catwalk needs at least two points"};
  }

  const auto width = args.number("width", 96.0);
  const auto thickness = args.number("thickness", 8.0);
  const auto railings =
    args.enumValue("railings", {"both", "left", "right", "none"}, "both");
  const auto railingHeight = args.number("railing_height", 48.0);
  const auto railThickness = args.number("rail_thickness", 4.0);
  const auto withDeck = args.boolean("deck", true);

  auto brushSets = shapes::BrushSet{};
  if (withDeck)
  {
    for (auto& brush : shapes::deckAlong(path, width, thickness))
    {
      brushSets.push_back(std::move(brush));
    }
  }

  if (railings != "none")
  {
    // Rails run along the deck edges, inset by half their own thickness so they sit on
    // the deck rather than hanging off it.
    const auto offset = width / 2.0 - railThickness / 2.0;
    const auto sideOf = [&](const double sign) {
      auto side = std::vector<vm::vec3d>{};
      for (size_t i = 0u; i < path.size(); ++i)
      {
        const auto& a = path[i == 0u ? 0u : i - 1u];
        const auto& b = path[i == 0u ? 1u : i];
        const auto direction = vm::normalize(vm::vec3d{b.x() - a.x(), b.y() - a.y(), 0});
        const auto across = vm::cross(direction, vm::vec3d{0, 0, 1});
        side.push_back(path[i] + across * (offset * sign));
      }
      return side;
    };

    for (const auto sign : {1.0, -1.0})
    {
      if ((sign > 0.0 && railings == "left") || (sign < 0.0 && railings == "right"))
      {
        continue;
      }
      for (auto& brush : shapes::railingAlong(
             sideOf(sign),
             railingHeight,
             args.number("post_spacing", 64.0),
             railThickness,
             args.boolean("mid_rail", true),
             args.boolean("posts", true),
             false))
      {
        brushSets.push_back(std::move(brush));
      }
    }
  }

  return finish(
    context,
    map,
    buildBrushes(builder, brushSets, material, "the catwalk"),
    args,
    withDeck ? "Build Catwalk" : "Build Railing");
}

} // namespace

void registerArchitectureCommands(McpCommandRegistry& registry)
{
  registry.add(
    {"build.wall",
     "Build a wall along a path or an arc, with door and window openings cut into named "
     "segments - the way to make curved and angled walls",
     "path | arc, height?, thickness?, closed?, openings?, material?, group?"},
    buildWall);

  registry.add(
    {"build.arch",
     "Cut an arched opening, or build an arch ring or an arched wall panel. Styles: "
     "round, "
     "segmental, pointed, horseshoe, elliptical, flat",
     "position | panel, width?, rise?, springing?, depth?, style?, mode?, axis?, "
     "segments?"},
    buildArch);

  registry.add(
    {"build.vault",
     "Build the solid above a curved ceiling: barrel, groin, cloister, dome or half dome",
     "bounds, style?, thickness?, axis?, segments?, rings?, material?, group?"},
    buildVault);

  registry.add(
    {"build.roof",
     "Build a roof as a solid mass: gable, hip, shed, pyramid, cone, spire, mansard or "
     "sawtooth",
     "bounds, style?, peak_height?, overhang?, sides?, bays?, ridge_axis?, material?"},
    buildRoof);

  registry.add(
    {"build.column",
     "Build one column or a whole colonnade, round, square, fluted or tapered, with an "
     "optional base and capital",
     "position | positions | along, height?, radius?, style?, sides?, base?, capital?"},
    buildColumn);

  registry.add(
    {"build.catwalk",
     "Build a walkway with pipe railings along a path; set deck false for railings alone",
     "path, width?, thickness?, railings?, railing_height?, post_spacing?, deck?, "
     "material?"},
    buildCatwalk);
}

} // namespace tb::mcp
