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
#include "mcp/McpNavigation.h"
#include "mcp/McpProps.h"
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
#include <algorithm>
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

  const auto uvPolicy = args.enumValue("uv", {"keep", "fit", "align"}, "keep");
  const auto collisions = applyCollisionPolicy(context, map, brushes, args, what);
  const auto builtCount = static_cast<int>(brushes.size());

  auto transaction = mdl::Transaction{map, what};
  const auto brushNodes = addBrushes(map, std::move(brushes), true);
  if (brushNodes.empty())
  {
    transaction.cancel();
    throwMcpError("{} could not be added to the map", what);
  }

  // While the new brushes are still the selection, before grouping takes them out of it.
  applyUvPolicy(map, uvPolicy);

  auto json = extra;
  json["brush_count"] = builtCount;
  for (auto it = collisions.begin(); it != collisions.end(); ++it)
  {
    json[it.key()] = it.value();
  }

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

/**
 * Where a run of railing is actually needed along one edge of a deck. An edge only needs
 * guarding where stepping off it means falling: against a wall, or where the deck runs on
 * into another deck or the floor at the same level, a railing is wrong - it fences off
 * the very connection the catwalk was built to make.
 */
struct RailRun
{
  vm::vec3d from;
  vm::vec3d to;
};

std::vector<RailRun> freeEdgeRuns(
  mdl::Map& map,
  const std::vector<vm::vec3d>& edge,
  const double deckZ,
  const double sideSign,
  const double probeDistance,
  const double stepHeight,
  const double railingHeight)
{
  constexpr auto SampleStep = 16.0;

  auto runs = std::vector<RailRun>{};
  auto runStart = std::optional<vm::vec3d>{};
  auto lastFree = vm::vec3d{};

  for (auto i = size_t{0}; i + 1u < edge.size(); ++i)
  {
    const auto& from = edge[i];
    const auto& to = edge[i + 1u];
    const auto along = to - from;
    const auto length = vm::length(vm::vec3d{along.x(), along.y(), 0});
    if (length < 1e-6)
    {
      continue;
    }
    const auto direction = vm::normalize(vm::vec3d{along.x(), along.y(), 0});
    const auto outward = vm::cross(direction, vm::vec3d{0, 0, 1}) * sideSign;
    const auto steps = std::max(1, static_cast<int>(std::ceil(length / SampleStep)));

    for (auto step = 0; step <= steps; ++step)
    {
      const auto t = static_cast<double>(step) / static_cast<double>(steps);
      const auto here = from + direction * (length * t);
      const auto probe = here + outward * probeDistance;

      // A wall beside the deck already stops the player; so does a surface they can just
      // walk onto. Only a genuine drop needs a rail.
      const auto blocked = nav::isSolidAt(map, vm::vec3d{probe.x(), probe.y(), deckZ + railingHeight / 2.0});
      const auto floor = nav::floorBelow(map, vm::vec3d{probe.x(), probe.y(), deckZ + 1.0});
      const auto continues = floor && std::abs(*floor - deckZ) <= stepHeight;
      const auto free = !blocked && !continues;

      if (free)
      {
        if (!runStart)
        {
          runStart = here;
        }
        lastFree = here;
      }
      else if (runStart)
      {
        if (vm::length(lastFree - *runStart) > SampleStep)
        {
          runs.push_back({*runStart, lastFree});
        }
        runStart.reset();
      }
    }
  }

  if (runStart && vm::length(lastFree - *runStart) > SampleStep)
  {
    runs.push_back({*runStart, lastFree});
  }
  return runs;
}

/**
 * A run of parallel pipes along a path, with brackets holding them to the wall.
 *
 * Services on display are what make an industrial interior read as one. A blank wall is
 * a blank wall at any texture resolution; a wall with a pipe run across it has a datum,
 * a rhythm from the brackets, and something for light to catch on.
 */
QJsonValue buildPipes(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  const auto builder = makeBrushBuilder(map);
  const auto material = args.string("material", map.currentMaterialName());

  const auto path = args.vec3Array("path");
  if (path.size() < 2u)
  {
    throw McpError{"path: a pipe run needs at least two points"};
  }

  const auto count = std::max(size_t{1}, args.count("count", 3u));
  const auto radius = args.number("radius", 8.0);
  const auto sides = std::max(size_t{3}, args.count("sides", 8u));
  const auto spacing = args.number("spacing", radius * 2.5);
  const auto stack = args.enumValue("stack", {"vertical", "horizontal"}, "horizontal");
  const auto bracketSpacing = args.number("bracket_spacing", 192.0);
  const auto withBrackets = args.boolean("brackets", true);

  // Offsets are measured from the centre of the bundle so the path stays its middle.
  const auto span = static_cast<double>(count - 1u) * spacing;
  auto brushSets = shapes::BrushSet{};

  for (auto i = size_t{0}; i < count; ++i)
  {
    const auto offsetAmount = -span / 2.0 + static_cast<double>(i) * spacing;
    for (auto segment = size_t{0}; segment + 1u < path.size(); ++segment)
    {
      const auto& from = path[segment];
      const auto& to = path[segment + 1u];
      const auto along = to - from;
      const auto horizontal = vm::vec3d{along.x(), along.y(), 0};

      auto offset = vm::vec3d{0, 0, offsetAmount};
      if (stack == "horizontal")
      {
        if (vm::length(horizontal) < 1e-6)
        {
          offset = vm::vec3d{offsetAmount, 0, 0};
        }
        else
        {
          const auto across =
            vm::normalize(vm::cross(vm::normalize(horizontal), vm::vec3d{0, 0, 1}));
          offset = across * offsetAmount;
        }
      }

      // Overlap the joints slightly so a corner does not open a gap between two runs.
      const auto direction = vm::normalize(along);
      const auto extend = direction * (segment + 2u < path.size() ? radius : 0.0);
      brushSets.push_back(
        shapes::pipeSegment(from + offset, to + offset + extend, radius, sides));
    }
  }

  auto bracketCount = 0;
  if (withBrackets && bracketSpacing > 0.0)
  {
    const auto bracketDepth = args.number("bracket_depth", radius * 0.75);
    const auto bracketWidth = span + radius * 2.5;

    for (auto segment = size_t{0}; segment + 1u < path.size(); ++segment)
    {
      const auto& from = path[segment];
      const auto& to = path[segment + 1u];
      const auto length = vm::length(to - from);
      if (length < 1e-6)
      {
        continue;
      }
      const auto direction = vm::normalize(to - from);
      const auto horizontal = vm::vec3d{direction.x(), direction.y(), 0};
      const auto across = vm::length(horizontal) < 1e-6
                            ? vm::vec3d{0, 1, 0}
                            : vm::normalize(vm::cross(vm::normalize(horizontal), vm::vec3d{0, 0, 1}));

      for (auto at = bracketSpacing / 2.0; at < length; at += bracketSpacing)
      {
        const auto here = from + direction * at;
        ++bracketCount;
        if (stack == "vertical")
        {
          brushSets.push_back(shapes::orientedBox(
            here - across * bracketDepth,
            here + across * bracketDepth,
            bracketDepth * 2.0,
            span + radius * 2.5));
        }
        else
        {
          brushSets.push_back(shapes::orientedBox(
            here - across * (bracketWidth / 2.0),
            here + across * (bracketWidth / 2.0),
            bracketDepth * 2.0,
            bracketDepth * 2.0));
        }
      }
    }
  }

  return finish(
    context,
    map,
    buildBrushes(builder, brushSets, material, "the pipe run"),
    args,
    "Build Pipes",
    QJsonObject{{"pipes", static_cast<int>(count)}, {"brackets", bracketCount}});
}

/**
 * A band running round the inside of a room - a dado, a kick plate, a pipe support, a
 * hazard stripe.
 *
 * Real walls are not one flat plane: they have a base, a field and a top, and the joins
 * between them are where the eye finds scale. One band at waist height does more for a
 * blank room than any amount of texture resolution, because it gives the wall a size the
 * player can measure themselves against.
 *
 * The band straddles the wall face rather than being offset inside it, so half of it is
 * buried in the wall and half projects - which means the caller passes the room's own
 * footprint and does not have to compute an inset outline.
 */
QJsonValue buildTrim(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  const auto builder = makeBrushBuilder(map);
  const auto material = args.string("material", map.currentMaterialName());

  auto outline = std::vector<vm::vec3d>{};
  if (args.has("footprint"))
  {
    const auto footprint = parseFootprint(args, "footprint");
    outline.reserve(footprint.size());
    for (const auto& point : footprint)
    {
      outline.push_back(vm::vec3d{point.x(), point.y(), 0});
    }
  }
  else
  {
    outline = args.vec3Array("path");
  }
  if (outline.size() < 2u)
  {
    throw McpError{"footprint/path: a trim band needs at least two points"};
  }

  const auto z = args.requireNumber("z");
  const auto bandHeight = args.number("band_height", 16.0);
  const auto depth = args.number("depth", 6.0);
  const auto closed = args.boolean("closed", args.has("footprint"));

  for (auto& point : outline)
  {
    point = vm::vec3d{point.x(), point.y(), z};
  }

  auto brushSets = shapes::BrushSet{};
  auto skipped = 0;

  if (args.boolean("skip_openings", true))
  {
    // Only band the stretches that actually have a wall behind them. A band run blindly
    // round a footprint marches straight across every doorway, which looks wrong and, at
    // waist height, physically blocks the opening. Probing for the wall is the same test
    // the railings use for fall edges.
    // Sample a little way into the wall, not past it. The band is centred on the wall's
    // inner face and is `depth` proud of it, so the probe has to clear the band but stay
    // inside a wall that is typically only 16 units thick.
    const auto probe = args.number("probe", std::max(depth + 2.0, 8.0));
    const auto segments = closed ? outline.size() : outline.size() - 1u;
    for (auto i = size_t{0}; i < segments; ++i)
    {
      const auto& from = outline[i];
      const auto& to = outline[(i + 1u) % outline.size()];
      const auto along = to - from;
      const auto length = vm::length(vm::vec3d{along.x(), along.y(), 0});
      if (length < 1e-6)
      {
        continue;
      }
      const auto direction = vm::normalize(vm::vec3d{along.x(), along.y(), 0});
      // Outward is away from the interior. A counter-clockwise footprint keeps its
      // interior on the left of the direction of travel, so the right-hand normal -
      // cross(direction, up) - points at the wall.
      const auto outward = vm::cross(direction, vm::vec3d{0, 0, 1});

      const auto step = 16.0;
      const auto count = std::max(1, static_cast<int>(std::ceil(length / step)));
      auto runStart = std::optional<vm::vec3d>{};
      auto lastSolid = vm::vec3d{};

      for (auto k = 0; k <= count; ++k)
      {
        const auto t = static_cast<double>(k) / static_cast<double>(count);
        const auto here = from + direction * (length * t);
        const auto sample =
          vm::vec3d{here.x(), here.y(), z + bandHeight / 2.0} + outward * probe;
        const auto solid = nav::isSolidAt(map, sample);

        if (solid)
        {
          if (!runStart)
          {
            runStart = here;
          }
          lastSolid = here;
        }
        else if (runStart)
        {
          if (vm::length(lastSolid - *runStart) > step)
          {
            for (auto& piece : shapes::wallAlong(
                   {*runStart, lastSolid}, bandHeight, depth * 2.0, false))
            {
              brushSets.push_back(std::move(piece));
            }
          }
          runStart.reset();
          ++skipped;
        }
      }
      if (runStart && vm::length(lastSolid - *runStart) > step)
      {
        for (auto& piece :
             shapes::wallAlong({*runStart, lastSolid}, bandHeight, depth * 2.0, false))
        {
          brushSets.push_back(std::move(piece));
        }
      }
    }
  }
  else
  {
    brushSets = shapes::wallAlong(outline, bandHeight, depth * 2.0, closed);
  }

  if (brushSets.empty())
  {
    throw McpError{
      "no wall was found behind the band anywhere along that outline - check z is inside "
      "the room's height, or pass skip_openings false to band it regardless"};
  }

  return finish(
    context,
    map,
    buildBrushes(builder, brushSets, material, "the trim band"),
    args,
    "Build Trim",
    QJsonObject{{"gaps_left_for_openings", skipped}});
}

QJsonValue buildProp(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  const auto builder = makeBrushBuilder(map);
  const auto material = args.string("material", map.currentMaterialName());

  const auto kindName = args.requireString("kind");
  const auto kind = props::propKindFromName(kindName);

  auto bounds = vm::bbox3d{};
  if (const auto explicitBounds = args.optionalBounds("bounds"))
  {
    bounds = *explicitBounds;
  }
  else
  {
    // Sizing a prop by where its feet go and how big it is reads better at the call site
    // than two opposite corners, because that is how you think about furniture.
    const auto position = args.requireVec3("position");
    const auto size = args.requireVec3("size");
    const auto anchor = args.enumValue("anchor", {"base", "center"}, "base");
    const auto half = size / 2.0;
    const auto center = anchor == "base" ? position + vm::vec3d{0, 0, half.z()} : position;
    bounds = vm::bbox3d{center - half, center + half};
  }
  if (args.boolean("snap", false))
  {
    bounds = snapBounds(map, bounds);
  }
  requireNonDegenerate(bounds, "the prop");

  auto options = props::PropOptions{};
  options.angle = args.number("angle", 0.0);
  options.sides = std::max(size_t{3}, args.count("sides", 12u));
  options.levels = std::max(size_t{2}, args.count("levels", 4u));
  const auto facing = args.enumValue("facing", {"-x", "+x", "-y", "+y"}, "-y");
  options.facing = facing == "-x"   ? props::PropFacing::NegX
                   : facing == "+x" ? props::PropFacing::PosX
                   : facing == "+y" ? props::PropFacing::PosY
                                    : props::PropFacing::NegY;

  auto brushSets = props::buildProp(kind, bounds, options);

  return finish(
    context,
    map,
    buildBrushes(builder, brushSets, material, "the " + kindName),
    args,
    "Build " + kindName,
    QJsonObject{{"kind", toQString(kindName)}, {"bounds", toJson(bounds)}});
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
    args.enumValue("railings", {"auto", "both", "left", "right", "none"}, "auto");
  const auto railingHeight = args.number("railing_height", 48.0);
  const auto railThickness = args.number("rail_thickness", 4.0);
  const auto withDeck = args.boolean("deck", true);
  const auto withSupports = args.boolean("supports", false);
  const auto supportSpacing = args.number("support_spacing", 256.0);
  const auto supportSize = args.number("support_size", 16.0);

  auto brushSets = shapes::BrushSet{};
  if (withDeck)
  {
    for (auto& brush : shapes::deckAlong(path, width, thickness))
    {
      brushSets.push_back(std::move(brush));
    }
  }

  const auto offset = width / 2.0 - railThickness / 2.0;
  const auto normalAt = [&](const size_t from, const size_t to) {
    const auto direction = vm::normalize(
      vm::vec3d{path[to].x() - path[from].x(), path[to].y() - path[from].y(), 0});
    return vm::cross(direction, vm::vec3d{0, 0, 1});
  };

  const auto sideOf = [&](const double sign) {
    const auto last = path.size() - 1u;
    auto side = std::vector<vm::vec3d>{};
    for (size_t i = 0u; i < path.size(); ++i)
    {
      // Offset each vertex perpendicular to the deck. The two segments meeting at a
      // corner have different normals, so the corner has to be mitered along their
      // bisector - offsetting it by just one of them leaves the next rail running
      // diagonally across the deck instead of along its edge.
      const auto incoming = i > 0u ? normalAt(i - 1u, i) : normalAt(0u, 1u);
      const auto outgoing = i < last ? normalAt(i, i + 1u) : normalAt(last - 1u, last);

      auto across = incoming;
      auto scale = offset;
      if (const auto bisector = incoming + outgoing; vm::length(bisector) > 1e-6)
      {
        across = vm::normalize(bisector);
        // 1/cos(half the turn) is what keeps the two offset edges meeting at the
        // corner; cap it so a hairpin turn throws out a bounded miter, not a spike.
        scale = offset / std::max(vm::dot(across, incoming), 0.25);
      }
      side.push_back(path[i] + across * (scale * sign));
    }
    return side;
  };

  auto railedRuns = 0;
  if (railings != "none")
  {
    const auto postSpacing = args.number("post_spacing", 64.0);
    const auto midRail = args.boolean("mid_rail", true);
    const auto posts = args.boolean("posts", true);
    const auto stepHeight = args.number("step_height", 18.0);

    for (const auto sign : {1.0, -1.0})
    {
      if ((sign > 0.0 && railings == "left") || (sign < 0.0 && railings == "right"))
      {
        continue;
      }

      const auto edge = sideOf(sign);
      auto runs = std::vector<RailRun>{};
      if (railings == "auto")
      {
        // Probe just past the rail, so the test is about what is beyond the deck rather
        // than about the deck itself.
        runs = freeEdgeRuns(
          map,
          edge,
          path.front().z(),
          sign,
          railThickness / 2.0 + 8.0,
          stepHeight,
          railingHeight);
      }
      else
      {
        for (auto i = size_t{0}; i + 1u < edge.size(); ++i)
        {
          runs.push_back({edge[i], edge[i + 1u]});
        }
      }

      for (const auto& run : runs)
      {
        ++railedRuns;
        for (auto& brush : shapes::railingAlong(
               {run.from, run.to},
               railingHeight,
               postSpacing,
               railThickness,
               midRail,
               posts,
               false))
        {
          brushSets.push_back(std::move(brush));
        }
      }
    }
  }

  auto supportCount = 0;
  if (withSupports)
  {
    // A walkway hanging in mid air reads as a mistake. Drop a post wherever there is
    // something below to land on, and skip the spots where there is not rather than
    // running a column into the void.
    const auto deckZ = path.front().z() - thickness;
    auto travelled = 0.0;
    for (auto i = size_t{0}; i + 1u < path.size(); ++i)
    {
      const auto along = path[i + 1u] - path[i];
      const auto length = vm::length(vm::vec3d{along.x(), along.y(), 0});
      if (length < 1e-6)
      {
        continue;
      }
      const auto direction = vm::normalize(vm::vec3d{along.x(), along.y(), 0});

      for (auto at = (i == 0u ? supportSpacing / 2.0 : travelled); at < length;
           at += supportSpacing)
      {
        const auto here = path[i] + direction * at;
        const auto floor = nav::floorBelow(map, vm::vec3d{here.x(), here.y(), deckZ - 1.0});
        if (!floor || deckZ - *floor < supportSize)
        {
          continue;
        }
        ++supportCount;
        const auto half = supportSize / 2.0;
        brushSets.push_back(shapes::boxPoints(vm::bbox3d{
          vm::vec3d{here.x() - half, here.y() - half, *floor},
          vm::vec3d{here.x() + half, here.y() + half, deckZ}}));
      }
      travelled = std::fmod(travelled + length, supportSpacing);
    }
  }

  auto extra = QJsonObject{};
  if (railings == "auto")
  {
    extra["railing_runs"] = railedRuns;
    if (railedRuns == 0)
    {
      extra["note"] =
        "no railing was needed: every edge of this deck either meets a wall or runs on "
        "into a surface at the same level";
    }
  }
  if (withSupports)
  {
    extra["supports"] = supportCount;
  }

  return finish(
    context,
    map,
    buildBrushes(builder, brushSets, material, "the catwalk"),
    args,
    withDeck ? "Build Catwalk" : "Build Railing",
    extra);
}

} // namespace

void registerArchitectureCommands(McpCommandRegistry& registry)
{
  registry.add(
    {"build.wall",
     "Build a wall along a path or an arc, with door and window openings cut into named "
     "segments - the way to make curved and angled walls",
     "path | arc, height?, thickness?, closed?, openings?, material?, group?, uv?, collide?, joint_tolerance?, collide_limit?, min_length?"},
    buildWall);

  registry.add(
    {"build.arch",
     "Cut an arched opening, or build an arch ring or an arched wall panel. Styles: "
     "round, segmental, pointed, horseshoe, elliptical, flat",
     "position | panel, width?, rise?, springing?, depth?, ring_depth?, style?, mode?, "
     "axis?, segments?, material?, snap?, uv?, collide?, joint_tolerance?, collide_limit?, min_length?"},
    buildArch);

  registry.add(
    {"build.vault",
     "Build the solid above a curved ceiling: barrel, groin, cloister, dome or half "
     "dome",
     "bounds, style?, thickness?, axis?, segments?, rings?, material?, group?, snap?, uv?, collide?, joint_tolerance?, collide_limit?, min_length?"},
    buildVault);

  registry.add(
    {"build.roof",
     "Build a roof as a solid mass: gable, hip, shed, pyramid, cone, spire, mansard or "
     "sawtooth",
     "bounds, style?, peak_height?, overhang?, sides?, bays?, ridge_axis?, material?, "
     "snap?, uv?, collide?, joint_tolerance?, collide_limit?, min_length?"},
    buildRoof);

  registry.add(
    {"build.column",
     "Build one column or a whole colonnade, round, square, fluted or tapered, with an "
     "optional base and capital",
     "position | positions | along, height?, radius?, style?, sides?, base?, capital?, "
     "material?, snap?, uv?, collide?, joint_tolerance?, collide_limit?, min_length?"},
    buildColumn);

  registry.add(
    {"build.prop",
     "Build a piece of low-resolution furniture filling a box: table, bench, block, "
     "shelf, drum, tank, cabinet, bin, panel, saw, hook, trolley. Architecture makes a "
     "room; props make it a place - the work surfaces, racks and machines are what say "
     "what happens here and let the player name the room, and a room with a name is a "
     "landmark they can navigate by",
     "kind, bounds | position, size?, anchor?, angle?, facing?, sides?, levels?, "
     "material?, group?, snap?, uv?, collide?, joint_tolerance?, collide_limit?, "
     "min_length?"},
    buildProp);

  registry.add(
    {"build.pipes",
     "Run a bundle of parallel pipes along a path, with brackets at intervals. Services "
     "on display are the single cheapest way to make an industrial interior stop reading "
     "as an empty box - they give a wall a datum, a rhythm and something for light to "
     "catch",
     "path, count?, radius?, sides?, spacing?, stack?, brackets?, bracket_spacing?, "
     "bracket_depth?, material?, group?, snap?, uv?, collide?, joint_tolerance?, "
     "collide_limit?, min_length?"},
    buildPipes);

  registry.add(
    {"build.trim",
     "Run a band round the inside of a room at a given height - a dado, a kick plate, a "
     "pipe support, a hazard stripe. Pass the room's own footprint; the band straddles "
     "the wall face so half is buried and half projects. A blank wall has no scale until "
     "something horizontal crosses it",
     "footprint | path, z, band_height?, depth?, closed?, skip_openings?, probe?, material?, group?, snap?, uv?, "
     "collide?, joint_tolerance?, collide_limit?, min_length?"},
    buildTrim);

  registry.add(
    {"build.catwalk",
     "Build a walkway with pipe railings along a path; set deck false for railings alone",
     "path, width?, thickness?, railings?, railing_height?, rail_thickness?, "
     "post_spacing?, mid_rail?, posts?, deck?, supports?, support_spacing?, "
     "support_size?, step_height?, material?, group?, snap?, uv?, collide?, joint_tolerance?, collide_limit?, min_length?"},
    buildCatwalk);
}

} // namespace tb::mcp
