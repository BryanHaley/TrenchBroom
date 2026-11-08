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

#include "vm/bbox.h"
#include "vm/vec.h"

#include <algorithm>
#include <array>
#include <string>
#include <vector>

namespace tb::mcp
{
namespace
{

/** Which material each surface of a generated shell gets. */
struct ShellMaterials
{
  std::string wall;
  std::string floor;
  std::string ceiling;
  std::string trim;
};

ShellMaterials parseMaterials(const mdl::Map& map, const McpArgs& args)
{
  const auto materials = args.optionalObject("materials");
  const auto fallback = materials
                          ? materials->string("default", map.currentMaterialName())
                          : map.currentMaterialName();

  auto result = ShellMaterials{fallback, fallback, fallback, fallback};
  if (materials)
  {
    result.wall = materials->string("wall", fallback);
    result.floor = materials->string("floor", result.wall);
    result.ceiling = materials->string("ceiling", result.wall);
    result.trim = materials->string("trim", result.wall);
  }
  return result;
}

enum class BoxKind
{
  Wall,
  Floor,
  Ceiling,
  Step,
};

mdl::Brush makeBox(
  const mdl::BrushBuilder& builder,
  const vm::bbox3d& bounds,
  const ShellMaterials& materials,
  const BoxKind kind,
  const std::string& what)
{
  requireNonDegenerate(bounds, what);

  // createCuboid takes the six face materials in the order left(-x), right(+x),
  // front(-y), back(+y), top(+z), bottom(-z).
  const auto& sides = kind == BoxKind::Step ? materials.trim : materials.wall;
  const auto& top = kind == BoxKind::Floor  ? materials.floor
                    : kind == BoxKind::Step ? materials.floor
                                            : sides;
  const auto& bottom = kind == BoxKind::Ceiling ? materials.ceiling : sides;

  return requireValue(
    builder.createCuboid(bounds, sides, sides, sides, sides, top, bottom),
    "could not build " + what);
}

std::string oppositeSide(const std::string& side)
{
  return side == "north"   ? "south"
         : side == "south" ? "north"
         : side == "east"  ? "west"
                           : "east";
}

QJsonValue finishBuild(
  McpContext& context,
  mdl::Map& map,
  std::vector<mdl::Brush> brushes,
  const McpArgs& args,
  const std::string& what)
{
  if (brushes.empty())
  {
    throwMcpError("{} produced no geometry - check the sizes you passed", what);
  }

  auto brushCount = static_cast<int>(brushes.size());

  const auto collisions = applyCollisionPolicy(context, map, brushes, args, what);
  brushCount = static_cast<int>(brushes.size());

  auto transaction = mdl::Transaction{map, what};
  const auto brushNodes = addBrushes(map, std::move(brushes), true);
  if (brushNodes.empty())
  {
    transaction.cancel();
    throwMcpError("{} could not be added to the map", what);
  }

  applyUvPolicy(map, args.enumValue("uv", {"keep", "fit", "align"}, "keep"));

  auto json = QJsonObject{{"brush_count", brushCount}};
  for (auto it = collisions.begin(); it != collisions.end(); ++it)
  {
    json[it.key()] = it.value();
  }

  // Grouping reparents the brushes, which retires their node ids, so the ids are only
  // read out once the geometry has reached its final home.
  if (const auto groupName = args.optionalString("group"))
  {
    if (auto* groupNode = mdl::groupSelectedNodes(map, *groupName))
    {
      json["group"] = toJson(context, *groupNode, Detail::Summary);
    }
  }

  json["brushes"] = toJson(context, toNodeVector(brushNodes), Detail::Summary);
  json["bounds"] = toJson(*map.selectionBounds());

  transaction.commit();
  return json;
}

/** Shared implementation behind build.room and build.hallway. */
QJsonValue buildShell(
  McpContext& context,
  const McpArgs& args,
  vm::bbox3d outerBounds,
  const std::vector<std::string>& sides,
  const bool buildFloor,
  const bool buildCeiling,
  const double thickness,
  const std::string& what)
{
  auto& map = context.requireMap();
  const auto builder = makeBrushBuilder(map);
  const auto materials = parseMaterials(map, args);

  requireNonDegenerate(outerBounds, "bounds");

  const auto size = outerBounds.size();
  const auto minimum = 2.0 * thickness;
  if (size.x() <= minimum || size.y() <= minimum)
  {
    throwMcpError(
      "the shell is {} x {} units but the walls are {} units thick on each side, so "
      "there would be no space left inside",
      roundCoordinate(size.x()),
      roundCoordinate(size.y()),
      roundCoordinate(thickness));
  }

  const auto hasSide = [&](const std::string& side) {
    return std::find(sides.begin(), sides.end(), side) != sides.end();
  };

  const auto zFloorTop = outerBounds.min.z() + (buildFloor ? thickness : 0.0);
  const auto zCeilingBottom = outerBounds.max.z() - (buildCeiling ? thickness : 0.0);

  if (zCeilingBottom <= zFloorTop)
  {
    throwMcpError(
      "the shell is {} units tall, which leaves no headroom once the {} unit floor and "
      "ceiling are subtracted",
      roundCoordinate(size.z()),
      roundCoordinate(thickness));
  }

  auto brushes = std::vector<mdl::Brush>{};

  if (buildFloor)
  {
    brushes.push_back(makeBox(
      builder,
      vm::bbox3d{
        outerBounds.min, vm::vec3d{outerBounds.max.x(), outerBounds.max.y(), zFloorTop}},
      materials,
      BoxKind::Floor,
      "the floor"));
  }

  if (buildCeiling)
  {
    brushes.push_back(makeBox(
      builder,
      vm::bbox3d{
        vm::vec3d{outerBounds.min.x(), outerBounds.min.y(), zCeilingBottom},
        outerBounds.max},
      materials,
      BoxKind::Ceiling,
      "the ceiling"));
  }

  // Openings are grouped per side so each wall can be split in one pass.
  auto openingsBySide = std::map<std::string, std::vector<Opening>>{};
  for (const auto& openingArgs : args.objectArray("openings"))
  {
    const auto side = openingArgs.requireEnum("side", {"north", "south", "east", "west"});
    if (!hasSide(side))
    {
      throwMcpError("openings.side: this shell has no {} wall to cut through", side);
    }

    const auto alongX = side == "north" || side == "south";
    const auto wallMin = alongX ? outerBounds.min.x() : outerBounds.min.y();
    const auto wallMax = alongX ? outerBounds.max.x() : outerBounds.max.y();

    const auto width = openingArgs.number("width", 64.0);
    const auto height = openingArgs.number("height", 96.0);
    const auto sill = openingArgs.number("sill", 0.0);

    if (width <= 0.0 || height <= 0.0)
    {
      throw McpError{"openings.width/height: expected positive sizes"};
    }

    const auto center = openingArgs.has("center")
                          ? openingArgs.requireNumber("center")
                          : (wallMin + wallMax) / 2.0 + openingArgs.number("offset", 0.0);

    auto opening = Opening{
      center - width / 2.0,
      center + width / 2.0,
      zFloorTop + sill,
      zFloorTop + sill + height,
    };

    if (opening.h0 < wallMin || opening.h1 > wallMax)
    {
      throwMcpError(
        "openings: a {} unit wide opening centred at {} does not fit in the {} wall, "
        "which runs from {} to {}",
        roundCoordinate(width),
        roundCoordinate(center),
        side,
        roundCoordinate(wallMin),
        roundCoordinate(wallMax));
    }
    if (opening.z1 > zCeilingBottom)
    {
      throwMcpError(
        "openings: a {} unit opening with a {} unit sill reaches {} but the ceiling "
        "starts at {}",
        roundCoordinate(height),
        roundCoordinate(sill),
        roundCoordinate(opening.z1),
        roundCoordinate(zCeilingBottom));
    }

    openingsBySide[side].push_back(opening);

    if (openingArgs.boolean("through", false))
    {
      openingsBySide[oppositeSide(side)].push_back(opening);
    }
  }

  const auto xInsetMin = hasSide("west") ? thickness : 0.0;
  const auto xInsetMax = hasSide("east") ? thickness : 0.0;

  const auto addWall = [&](const std::string& side) {
    if (!hasSide(side))
    {
      return;
    }

    const auto alongX = side == "north" || side == "south";
    const auto hMin = alongX ? outerBounds.min.x() + xInsetMin : outerBounds.min.y();
    const auto hMax = alongX ? outerBounds.max.x() - xInsetMax : outerBounds.max.y();

    const auto fixedMin = side == "west"    ? outerBounds.min.x()
                          : side == "east"  ? outerBounds.max.x() - thickness
                          : side == "south" ? outerBounds.min.y()
                                            : outerBounds.max.y() - thickness;
    const auto fixedMax = fixedMin + thickness;

    const auto& openings = openingsBySide[side];
    for (const auto& [h0, h1, z0, z1] :
         splitWall(hMin, hMax, zFloorTop, zCeilingBottom, openings))
    {
      const auto bounds =
        alongX ? vm::bbox3d{vm::vec3d{h0, fixedMin, z0}, vm::vec3d{h1, fixedMax, z1}}
               : vm::bbox3d{vm::vec3d{fixedMin, h0, z0}, vm::vec3d{fixedMax, h1, z1}};
      brushes.push_back(makeBox(builder, bounds, materials, BoxKind::Wall, "a wall"));
    }
  };

  addWall("west");
  addWall("east");
  addWall("south");
  addWall("north");

  return finishBuild(context, map, std::move(brushes), args, what);
}

double wallThickness(const mdl::Map& map, const McpArgs& args)
{
  const auto thickness = args.number("thickness", std::max(map.grid().actualSize(), 8.0));
  if (thickness <= 0.0)
  {
    throw McpError{"thickness: expected a positive wall thickness"};
  }
  return thickness;
}

/**
 * A room on any outline: L-shaped, octagonal, round, trapezoidal. Walls run along the
 * edges of the outline and openings are placed by edge index rather than by compass
 * point, because a nine-sided room has no north wall.
 */
QJsonValue buildShapedRoom(
  McpContext& context, const McpArgs& args, const double thickness)
{
  auto& map = context.requireMap();
  const auto builder = makeBrushBuilder(map);
  const auto materials = parseMaterials(map, args);

  auto outline = parseFootprint(args, "footprint");
  if (!shapes::isCounterClockwise(outline))
  {
    // Walls are pushed out along the edge normal, which only points outward for a
    // counter-clockwise outline.
    std::reverse(outline.begin(), outline.end());
  }

  const auto floorZ = args.number("floor_z", 0.0);
  const auto height = args.number("height", 192.0);
  if (height <= 0.0)
  {
    throw McpError{"height: a room needs interior height"};
  }

  const auto buildFloor = args.boolean("floor", true);
  const auto buildCeiling = args.boolean("ceiling", true);

  auto brushSets = shapes::BrushSet{};
  auto materialFor = std::vector<const std::string*>{};

  const auto append = [&](shapes::BrushSet&& set, const std::string& material) {
    for (auto& brush : set)
    {
      brushSets.push_back(std::move(brush));
      materialFor.push_back(&material);
    }
  };

  if (buildFloor)
  {
    append(shapes::prism(outline, floorZ - thickness, floorZ), materials.floor);
  }
  if (buildCeiling)
  {
    append(
      shapes::prism(outline, floorZ + height, floorZ + height + thickness),
      materials.ceiling);
  }

  // Walls run the full shell height so they close against the floor and ceiling slabs,
  // while the openings only cut the part of that range the player can walk through.
  const auto wallBase = floorZ - thickness;
  const auto wallHeight = height + 2.0 * thickness;
  for (size_t i = 0u; i < outline.size(); ++i)
  {
    const auto a = vm::vec3d{outline[i].x(), outline[i].y(), wallBase};
    const auto b = vm::vec3d{
      outline[(i + 1u) % outline.size()].x(),
      outline[(i + 1u) % outline.size()].y(),
      wallBase};
    append(
      wallSegmentWithOpenings(
        a,
        b,
        wallHeight,
        thickness,
        openingsForEdge(args, i, a, b, floorZ),
        thickness,
        thickness / 2.0),
      materials.wall);
  }

  auto brushes = std::vector<mdl::Brush>{};
  brushes.reserve(brushSets.size());
  for (size_t i = 0u; i < brushSets.size(); ++i)
  {
    for (auto& brush : buildBrushes(builder, {brushSets[i]}, *materialFor[i], "the room"))
    {
      brushes.push_back(std::move(brush));
    }
  }

  return finishBuild(context, map, std::move(brushes), args, "Build Room");
}

QJsonValue buildRoom(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  const auto thickness = wallThickness(map, args);

  if (args.has("footprint"))
  {
    return buildShapedRoom(context, args, thickness);
  }

  auto bounds = args.requireBounds("bounds");
  if (args.boolean("snap", true))
  {
    bounds = snapBounds(map, bounds);
  }

  // "interior" means the caller measured the space they want to stand in, so the shell
  // grows outwards instead of eating into it.
  if (args.boolean("interior", false))
  {
    bounds = vm::bbox3d{
      bounds.min - vm::vec3d::fill(thickness), bounds.max + vm::vec3d::fill(thickness)};
  }

  auto sides = args.stringArray("walls");
  if (sides.empty())
  {
    sides = {"north", "south", "east", "west"};
  }
  for (const auto& side : sides)
  {
    if (side != "north" && side != "south" && side != "east" && side != "west")
    {
      throwMcpError(
        "walls: expected any of [north, south, east, west], got \"{}\"", side);
    }
  }

  return buildShell(
    context,
    args,
    bounds,
    sides,
    args.boolean("floor", true),
    args.boolean("ceiling", true),
    thickness,
    "Build Room");
}

QJsonValue buildHallway(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  const auto thickness = wallThickness(map, args);

  const auto from = args.requireVec3("from");
  const auto to = args.requireVec3("to");
  const auto width = args.number("width", 128.0);
  const auto height = args.number("height", 128.0);

  if (width <= 0.0 || height <= 0.0)
  {
    throw McpError{"width/height: expected positive interior dimensions"};
  }

  const auto delta = to - from;
  if (std::abs(delta.x()) < 1.0 && std::abs(delta.y()) < 1.0)
  {
    throw McpError{
      "from/to: a hallway needs horizontal length - the two points are on top of each "
      "other"};
  }

  // Hallways are axis aligned, so the dominant horizontal axis wins and the other is
  // treated as the width direction.
  const auto alongX = std::abs(delta.x()) >= std::abs(delta.y());

  const auto axisMin = std::min(alongX ? from.x() : from.y(), alongX ? to.x() : to.y());
  const auto axisMax = std::max(alongX ? from.x() : from.y(), alongX ? to.x() : to.y());
  const auto crossCenter = alongX ? (from.y() + to.y()) / 2.0 : (from.x() + to.x()) / 2.0;
  const auto floorZ = std::min(from.z(), to.z());

  // from/to are floor-centre points, so the interior is centred on the cross axis and
  // sits on top of the floor slab.
  const auto interior =
    alongX
      ? vm::
          bbox3d{vm::vec3d{axisMin, crossCenter - width / 2.0, floorZ}, vm::vec3d{axisMax, crossCenter + width / 2.0, floorZ + height}}
      : vm::bbox3d{
          vm::vec3d{crossCenter - width / 2.0, axisMin, floorZ},
          vm::vec3d{crossCenter + width / 2.0, axisMax, floorZ + height}};

  // The shell only grows sideways and vertically: along the direction of travel the
  // hallway must stop exactly where `from` and `to` say, so that it butts up against the
  // rooms it connects instead of overlapping their walls.
  const auto expansion =
    alongX ? vm::vec3d{0, thickness, thickness} : vm::vec3d{thickness, 0, thickness};
  const auto outer = vm::bbox3d{interior.min - expansion, interior.max + expansion};

  auto sides = args.stringArray("walls");
  if (sides.empty())
  {
    // Only the two long sides by default: the ends stay open so the hallway connects to
    // whatever it runs between.
    sides = alongX ? std::vector<std::string>{"north", "south"}
                   : std::vector<std::string>{"east", "west"};
    if (args.boolean("cap_ends", false))
    {
      const auto ends = alongX ? std::vector<std::string>{"east", "west"}
                               : std::vector<std::string>{"north", "south"};
      sides.insert(sides.end(), ends.begin(), ends.end());
    }
  }

  return buildShell(
    context,
    args,
    outer,
    sides,
    args.boolean("floor", true),
    args.boolean("ceiling", true),
    thickness,
    "Build Hallway");
}

/**
 * Joins two spaces and makes sure the join is real.
 *
 * Building a corridor between two rooms is two jobs, not one: the corridor has to exist,
 * and the walls it runs into have to be opened where it meets them. Doing those
 * separately is what produces the two failures that look opposite but share a cause - a
 * corridor that stops short of a wall and connects nothing, and a corridor pushed through
 * a wall so the two overlap. Cutting the opening from the corridor's own volume makes
 * both impossible, because the hole and the corridor are the same shape by construction.
 */
QJsonValue buildConnect(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  const auto thickness = wallThickness(map, args);

  const auto from = args.requireVec3("from");
  const auto to = args.requireVec3("to");
  const auto width = args.number("width", 128.0);
  const auto height = args.number("height", 192.0);

  if (width <= 0.0 || height <= 0.0)
  {
    throw McpError{"width/height: expected positive interior dimensions"};
  }

  const auto delta = to - from;
  if (std::abs(delta.x()) < 1.0 && std::abs(delta.y()) < 1.0)
  {
    throw McpError{
      "from/to: a connection needs horizontal length - the two points are on top of each "
      "other"};
  }

  const auto alongX = std::abs(delta.x()) >= std::abs(delta.y());
  const auto axisMin = std::min(alongX ? from.x() : from.y(), alongX ? to.x() : to.y());
  const auto axisMax = std::max(alongX ? from.x() : from.y(), alongX ? to.x() : to.y());
  const auto crossCenter = alongX ? (from.y() + to.y()) / 2.0 : (from.x() + to.x()) / 2.0;
  const auto floorZ = std::min(from.z(), to.z());

  const auto interior =
    alongX
      ? vm::bbox3d{
          vm::vec3d{axisMin, crossCenter - width / 2.0, floorZ},
          vm::vec3d{axisMax, crossCenter + width / 2.0, floorZ + height}}
      : vm::bbox3d{
          vm::vec3d{crossCenter - width / 2.0, axisMin, floorZ},
          vm::vec3d{crossCenter + width / 2.0, axisMax, floorZ + height}};

  // Find the walls this connection has to pierce, before anything is cut. The corridor's
  // own shell belongs in the gap between them: the reveals through each wall are lined by
  // that wall's own material, and a shell running the whole way would sit inside the
  // rooms it is joining and double up their floors and walls.
  auto shellMin = axisMin;
  auto shellMax = axisMax;
  {
    // Find the walls this connection has to pierce by reading the geometry beside the
    // corridor rather than sampling down its middle - the middle may already be open.
    // The probe volume is the corridor inset in z, so it misses the rooms' floors and
    // ceilings, and widened across, so it catches the jambs either side of an opening.
    const auto inset = vm::vec3d{0, 0, 8};
    const auto widen = alongX ? vm::vec3d{0, thickness + 4.0, 0}
                              : vm::vec3d{thickness + 4.0, 0, 0};
    const auto probeVolume =
      vm::bbox3d{interior.min + inset - widen, interior.max - inset + widen};
    const auto runs = obstructionRuns(map, probeVolume, alongX ? 0u : 1u);

    if (runs.size() >= 2u)
    {
      // Overlap into each wall by half its thickness rather than stopping flush against
      // it. A wall's bounding box overstates it whenever the wall is angled - a mitered
      // corner does not fill its own box - so stopping at the box leaves a sliver of void
      // between corridor and wall, which is a leak. Burying the shell end inside the wall
      // cannot be seen and cannot leak, which is why wall runs already overlap at corners.
      shellMin = std::max(shellMin, runs.front().second - thickness / 2.0);
      shellMax = std::min(shellMax, runs.back().first + thickness / 2.0);
    }
    else if (!runs.empty())
    {
      // A single wall between the two spaces: the connection is the opening through it,
      // and there is no corridor to build.
      shellMin = shellMax;
    }
    if (shellMax - shellMin < 2.0 * thickness)
    {
      shellMin = shellMax;
    }
  }

  // Check the opening actually fits the wall it is about to be cut through. A corridor
  // placed off-centre in a room's arm overhangs the corner, and the cutter then chews a
  // hole through the *adjacent* wall as well - which is invisible from inside and opens
  // the level to the void. This is the single most expensive mistake this command can
  // make, so it is checked rather than hoped for.
  auto overhang = QJsonArray{};
  {
    const auto probeZ = floorZ + height / 2.0;
    const auto crossMin = alongX ? interior.min.y() : interior.min.x();
    const auto crossMax = alongX ? interior.max.y() : interior.max.x();

    for (const auto& run : {std::pair{shellMin, -1.0}, std::pair{shellMax, 1.0}})
    {
      // Sample just inside the wall, on the side the corridor is coming from.
      const auto at = run.first + run.second * (thickness / 4.0);
      auto open = 0;
      auto samples = 0;
      for (auto cross = crossMin + 4.0; cross < crossMax; cross += 16.0)
      {
        const auto point = alongX ? vm::vec3d{at, cross, probeZ}
                                  : vm::vec3d{cross, at, probeZ};
        ++samples;
        if (!nav::isSolidAt(map, point))
        {
          ++open;
        }
      }
      if (samples > 0 && open > 0)
      {
        overhang.append(QJsonObject{
          {"at", roundCoordinate(run.first)},
          {"open_samples", open},
          {"of", samples},
        });
      }
    }
  }

  auto carve = CarveResult{};
  if (args.boolean("carve", true))
  {
    // Reach past both ends by the wall thickness so the cut goes all the way through the
    // walls the corridor runs into rather than stopping inside them.
    const auto reach = args.number("reach", thickness * 2.0 + 1.0);
    const auto along = alongX ? vm::vec3d{reach, 0, 0} : vm::vec3d{0, reach, 0};
    const auto cutBounds = vm::bbox3d{interior.min - along, interior.max + along};

    const auto builder = makeBrushBuilder(map);
    const auto cutter = requireValue(
      builder.createCuboid(cutBounds, map.currentMaterialName()),
      "could not build the brush that cuts the opening");
    carve = carveOut(map, cutter, {});
  }

  auto sides = alongX ? std::vector<std::string>{"north", "south"}
                      : std::vector<std::string>{"east", "west"};
  if (args.boolean("cap_ends", false))
  {
    const auto ends = alongX ? std::vector<std::string>{"east", "west"}
                             : std::vector<std::string>{"north", "south"};
    sides.insert(sides.end(), ends.begin(), ends.end());
  }

  const auto expansion =
    alongX ? vm::vec3d{0, thickness, thickness} : vm::vec3d{thickness, 0, thickness};
  auto shellInterior = interior;
  if (alongX)
  {
    shellInterior = vm::bbox3d{
      vm::vec3d{shellMin, interior.min.y(), interior.min.z()},
      vm::vec3d{shellMax, interior.max.y(), interior.max.z()}};
  }
  else
  {
    shellInterior = vm::bbox3d{
      vm::vec3d{interior.min.x(), shellMin, interior.min.z()},
      vm::vec3d{interior.max.x(), shellMax, interior.max.z()}};
  }

  if (shellMax - shellMin < 1.0)
  {
    // Nothing to build: the opening through the wall is the whole connection.
    auto json = QJsonObject{
      {"brush_count", 0},
      {"carved_brushes", static_cast<int>(carve.brushesCarved)},
      {"opening", toJson(interior)},
      {"note",
       "the two spaces share a wall, so the connection is the opening through it - no "
       "corridor was needed"},
    };
    if (args.boolean("verify", true))
    {
      const auto& grid =
        context.navCache().grid(nav::NavParams{}, nav::defaultNavRegion(map), nullptr);
      const auto path = nav::findPath(
        grid, vm::vec3d{from.x(), from.y(), floorZ}, vm::vec3d{to.x(), to.y(), floorZ});
      json["connected"] = path.found;
      if (!path.found)
      {
        json["problem"] = toQString(nav::describe(path.failure));
      }
    }
    return json;
  }

  const auto outer =
    vm::bbox3d{shellInterior.min - expansion, shellInterior.max + expansion};

  auto json = buildShell(
                context,
                args,
                outer,
                sides,
                args.boolean("floor", true),
                args.boolean("ceiling", true),
                thickness,
                "the connection")
                .toObject();

  json["carved_brushes"] = static_cast<int>(carve.brushesCarved);
  json["opening"] = toJson(interior);
  if (!overhang.isEmpty())
  {
    json["overhang"] = overhang;
    json["warning"] =
      "the opening is wider than the wall face it goes through, so part of the cut lands "
      "past the corner and takes a bite out of the wall next to it - which is how a map "
      "ends up open to the void. Narrow the corridor, or move it so it sits within the "
      "face it is piercing";
  }

  // Say whether the connection actually works. A corridor that looks right and is not
  // walkable is the failure this command exists to prevent, so it is checked rather than
  // assumed.
  if (args.boolean("verify", true))
  {
    const auto params = nav::NavParams{};
    const auto& grid =
      context.navCache().grid(params, nav::defaultNavRegion(map), nullptr);
    const auto path = nav::findPath(
      grid,
      vm::vec3d{from.x(), from.y(), floorZ},
      vm::vec3d{to.x(), to.y(), floorZ});

    json["connected"] = path.found;
    if (!path.found)
    {
      json["problem"] = toQString(nav::describe(path.failure));
      if (path.closestApproach)
      {
        json["closest_approach"] = toJson(*path.closestApproach);
      }
    }
  }

  return json;
}

QJsonValue buildDoorway(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  const auto builder = makeBrushBuilder(map);

  auto cutter = vm::bbox3d{};
  if (const auto explicitBounds = args.optionalBounds("bounds"))
  {
    cutter = *explicitBounds;
  }
  else
  {
    const auto position = args.requireVec3("position");
    const auto width = args.number("width", 64.0);
    const auto height = args.number("height", 96.0);
    const auto depth = args.number("depth", 64.0);
    const auto axis = args.enumValue("axis", {"x", "y"}, "y");
    const auto anchor = args.enumValue("anchor", {"base", "center"}, "base");

    const auto zMin = anchor == "base" ? position.z() : position.z() - height / 2.0;

    // "axis" is the direction the doorway is cut through, so the opening spans the other
    // horizontal axis.
    cutter = axis == "y" ? vm::bbox3d{
                             vm::vec3d{position.x() - width / 2.0,
                                       position.y() - depth / 2.0,
                                       zMin},
                             vm::vec3d{position.x() + width / 2.0,
                                       position.y() + depth / 2.0,
                                       zMin + height}}
                         : vm::bbox3d{
                             vm::vec3d{position.x() - depth / 2.0,
                                       position.y() - width / 2.0,
                                       zMin},
                             vm::vec3d{position.x() + depth / 2.0,
                                       position.y() + width / 2.0,
                                       zMin + height}};
  }

  if (args.boolean("snap", true))
  {
    cutter = snapBounds(map, cutter);
  }
  requireNonDegenerate(cutter, "the doorway");

  const auto materials = parseMaterials(map, args);

  // An opening is a hole a player walks through, so nothing may stand in its cross section
  // - not just the wall. A dado, a kick plate or a pipe run straddles the wall face with
  // half of it projecting into the room, and cutting only the wall's own thickness leaves
  // that projecting half as a bar across the doorway at knee height. Reaching past the wall
  // on both sides takes the trim with it. It cannot eat anything else: the cut is still only
  // as wide and as tall as the opening, so the only geometry it can reach is geometry that
  // was already blocking the way through.
  const auto clearance = std::max(args.number("clear", 16.0), 0.0);
  const auto axis = cutter.size().x() < cutter.size().y() ? vm::vec3d{clearance, 0, 0}
                                                          : vm::vec3d{0, clearance, 0};
  const auto cutBounds = vm::bbox3d{cutter.min - axis, cutter.max + axis};

  const auto cutterBrush = requireValue(
    builder.createCuboid(cutBounds, materials.wall), "could not build the cutting brush");

  // Carve the geometry directly rather than going through the selection: a room that has
  // been grouped - which is every room these commands build - is selected as one object
  // rather than as its brushes, so a selection-based subtract would silently cut nothing.
  const auto carved = carveOut(map, cutterBrush, {});
  if (carved.brushesCarved == 0u)
  {
    throwMcpError(
      "nothing was carved - no brush overlaps {} .. {}, so the doorway would open into "
      "solid rock or into thin air; check the wall's position with query.nodes first",
      toString(cutBounds.min),
      toString(cutBounds.max));
  }

  return QJsonObject{
    {"cut", toJson(cutBounds)},
    {"opening", toJson(cutter)},
    {"clear", roundCoordinate(clearance)},
    {"carved_brushes", static_cast<int>(carved.brushesCarved)},
    {"fragments", static_cast<int>(carved.fragmentsProduced)},
  };
}

QJsonValue buildStairs(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  const auto builder = makeBrushBuilder(map);
  const auto materials = parseMaterials(map, args);

  auto bounds = args.requireBounds("bounds");
  if (args.boolean("snap", true))
  {
    bounds = snapBounds(map, bounds);
  }
  requireNonDegenerate(bounds, "bounds");

  const auto direction = args.enumValue("direction", {"+x", "-x", "+y", "-y"}, "+x");
  const auto style =
    args.enumValue("style", {"blocks", "slabs", "spiral", "ramp"}, "blocks");

  if (style == "spiral")
  {
    const auto center = args.vec3(
      "center", vm::vec3d{bounds.center().x(), bounds.center().y(), bounds.min.z()});
    const auto outer =
      args.number("outer_radius", std::min(bounds.size().x(), bounds.size().y()) / 2.0);
    const auto brushSets = shapes::spiralStairs(
      center,
      args.number("inner_radius", outer * 0.15),
      outer,
      args.number("height", bounds.size().z()),
      args.count("steps", 16u),
      args.number("turns", 1.0),
      args.boolean("clockwise", true),
      args.number("step_thickness", 8.0));
    return finishBuild(
      context,
      map,
      buildBrushes(builder, brushSets, materials.trim, "the spiral stair"),
      args,
      "Build Spiral Stairs");
  }

  if (style == "ramp")
  {
    const auto brushSets = shapes::ramp(
      args.vec3("from", vm::vec3d{bounds.min.x(), bounds.center().y(), bounds.min.z()}),
      args.vec3("to", vm::vec3d{bounds.max.x(), bounds.center().y(), bounds.max.z()}),
      args.number("width", std::min(bounds.size().x(), bounds.size().y())),
      args.number("thickness", 16.0));
    return finishBuild(
      context,
      map,
      buildBrushes(builder, brushSets, materials.trim, "the ramp"),
      args,
      "Build Ramp");
  }

  const auto stepCount = args.count("steps", 8u);
  if (stepCount < 1u)
  {
    throw McpError{"steps: expected at least one step"};
  }

  const auto alongX = direction == "+x" || direction == "-x";
  const auto ascending = direction == "+x" || direction == "+y";

  const auto runStart = alongX ? bounds.min.x() : bounds.min.y();
  const auto runEnd = alongX ? bounds.max.x() : bounds.max.y();
  const auto run = (runEnd - runStart) / static_cast<double>(stepCount);
  const auto rise = bounds.size().z() / static_cast<double>(stepCount);

  auto brushes = std::vector<mdl::Brush>{};

  for (size_t i = 0u; i < stepCount; ++i)
  {
    const auto index = static_cast<double>(i);

    // Steps climb in the direction of travel, so a descending flight is the same shape
    // counted from the other end.
    const auto stepIndex =
      ascending ? index : static_cast<double>(stepCount - 1u) - index;

    const auto a = runStart + index * run;
    const auto b = a + run;
    const auto top = bounds.min.z() + (stepIndex + 1.0) * rise;
    const auto bottom = style == "blocks" ? bounds.min.z() : top - rise;

    const auto stepBounds =
      alongX
        ? vm::
            bbox3d{vm::vec3d{a, bounds.min.y(), bottom}, vm::vec3d{b, bounds.max.y(), top}}
        : vm::bbox3d{
            vm::vec3d{bounds.min.x(), a, bottom}, vm::vec3d{bounds.max.x(), b, top}};

    brushes.push_back(makeBox(builder, stepBounds, materials, BoxKind::Step, "a step"));
  }

  return finishBuild(context, map, std::move(brushes), args, "Build Stairs");
}

} // namespace

void registerBuildCommands(McpCommandRegistry& registry)
{
  registry.add(
    {"build.room",
     "Build a hollow room out of clean axis-aligned brushes, with optional door and "
     "window openings cut into named walls",
     "bounds | footprint, floor_z?, height?, thickness?, interior?, walls?, floor?, ceiling?, openings?, "
     "materials?, group?, snap?, uv?, collide?, joint_tolerance?, collide_limit?, min_length?"},
    buildRoom);

  registry.add(
    {"build.hallway",
     "Build a corridor between two floor-centre points; the ends stay open so it "
     "connects to what it runs between",
     "from, to, width?, height?, thickness?, cap_ends?, walls?, floor?, ceiling?, openings?, "
     "materials?, group?, uv?, collide?, joint_tolerance?, collide_limit?, min_length?"},
    buildHallway);

  registry.add(
    {"build.doorway",
     "Cut an opening through existing walls with a CSG subtract - carves every brush the "
     "opening touches, including trim and pipes that project from the wall face and would "
     "otherwise be left barring the way through",
     "position | bounds, width?, height?, depth?, axis?, anchor?, clear?, materials?, "
     "snap?"},
    buildDoorway);

  registry.add(
    {"build.connect",
     "Join two spaces with a corridor and cut the opening it needs through whatever "
     "walls are in the way, then check that the result is actually walkable. Use this "
     "instead of placing a hallway and cutting doorways separately - it is what stops a "
     "corridor from overlapping a wall or stopping short of one",
     "from, to, width?, height?, thickness?, carve?, reach?, verify?, cap_ends?, openings?, floor?, "
     "ceiling?, materials?, group?, uv?, collide?, joint_tolerance?, collide_limit?, min_length?"},
    buildConnect);

  registry.add(
    {"build.stairs",
     "Build a flight of stairs inside a box, as solid blocks or floating slabs",
     "bounds | from, to?, steps?, direction?, style?, materials?, group?, snap?, "
     "width?, height?, thickness?, step_thickness?, center?, turns?, inner_radius?, "
     "outer_radius?, clockwise?, uv?, collide?, joint_tolerance?, collide_limit?, min_length?"},
    buildStairs);
}

} // namespace tb::mcp
