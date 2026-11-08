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
#include "mcp/McpBuildUtils.h"
#include "mcp/McpCommands.h"
#include "mcp/McpContext.h"
#include "mcp/McpError.h"
#include "mcp/McpJson.h"
#include "mcp/McpNavigation.h"
#include "mcp/McpQuery.h"
#include "mcp/McpSerialize.h"
#include "mcp/McpShapes.h"
#include "mdl/Brush.h"
#include "mdl/BrushNode.h"
#include "mdl/EntityNode.h"
#include "mdl/EntityNodeBase.h"
#include "mdl/GroupNode.h"
#include "mdl/BrushBuilder.h"
#include "mdl/LayerNode.h"
#include "mdl/Map.h"
#include "mdl/Map_Groups.h"
#include "mdl/Node.h"
#include "mdl/Transaction.h"
#include "mdl/WorldNode.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>
#include <vector>

namespace tb::mcp
{
namespace
{

constexpr auto GoldenRatio = 1.618033988749895;
/** A Quake/Half-Life player: 32 across the shoulders, 72 tall, eyes near the top. */
constexpr auto PlayerHeight = 72.0;
constexpr auto PlayerEyeHeight = 56.0;

std::vector<mdl::BrushNode*> brushesUnder(mdl::Node& node)
{
  auto result = std::vector<mdl::BrushNode*>{};
  const auto walk = [&](auto&& self, mdl::Node& current) -> void {
    if (auto* brushNode = dynamic_cast<mdl::BrushNode*>(&current))
    {
      result.push_back(brushNode);
      return;
    }
    for (auto* child : current.children())
    {
      self(self, *child);
    }
  };
  walk(walk, node);
  return result;
}

/**
 * The group a brush belongs to, or null when it is loose in a layer.
 *
 * This is what separates a real overlap from a structural joint. Pieces of one assembly
 * are *meant* to share volume - wall segments overlap at corners so the run cannot leak,
 * a beam lands on the column that carries it - and reporting those buries the overlaps
 * that matter. Two brushes from different groups sharing volume is the suspicious case:
 * that is a corridor pushed through a room's wall, or a catwalk poking out of a building.
 */
const mdl::Node* enclosingGroup(const mdl::Node& node)
{
  for (const auto* parent = node.parent(); parent != nullptr; parent = parent->parent())
  {
    if (dynamic_cast<const mdl::GroupNode*>(parent) != nullptr)
    {
      return parent;
    }
  }
  return nullptr;
}

std::string containerName(const mdl::Node& node)
{
  if (const auto* group = dynamic_cast<const mdl::GroupNode*>(&node))
  {
    return group->name();
  }
  if (const auto* layer = dynamic_cast<const mdl::LayerNode*>(&node))
  {
    return layer->name();
  }
  return node.name();
}

/**
 * How a space reads to someone standing in it. Measured scale is just numbers; this is
 * the judgement a designer makes about them - whether a ceiling presses down, sits where
 * you expect, or opens up over your head.
 */
std::string ceilingCharacter(const double height)
{
  if (height < PlayerHeight)
  {
    return "impassable: lower than the player is tall";
  }
  if (height < 96.0)
  {
    return "crawlspace: passable but the player's head is at the ceiling";
  }
  if (height < 144.0)
  {
    return "low: pressing, useful for tension and for making the next room feel larger";
  }
  if (height < 256.0)
  {
    return "normal: reads as an ordinary room";
  }
  if (height < 512.0)
  {
    return "lofty: industrial or civic, gives a space importance";
  }
  return "monumental: awe at the top of this range, exposure and vulnerability past it";
}

QJsonValue designCritique(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  auto filter = NodeFilter{};
  filter.types = {args.string("group_by", "group")};
  if (const auto name = args.optionalString("name"))
  {
    filter.name = *name;
  }
  if (const auto layer = args.optionalString("layer"))
  {
    filter.layer = *layer;
  }
  const auto containers = findNodes(map, filter);

  const auto cubeTolerance = args.number("cube_tolerance", 0.25);
  auto entries = QJsonArray{};

  for (auto* container : containers)
  {
    const auto bounds = container->logicalBounds();
    if (bounds.is_empty())
    {
      continue;
    }
    const auto size = bounds.size();
    if (size.x() < 1.0 || size.y() < 1.0 || size.z() < 1.0)
    {
      continue;
    }

    // Outside dimensions include the shell, so the room inside is smaller. Reporting the
    // interior is what matters, and the shell is the only thing between the two.
    const auto shell = args.number("thickness", 16.0);
    const auto interior = vm::vec3d{
      std::max(1.0, size.x() - 2.0 * shell),
      std::max(1.0, size.y() - 2.0 * shell),
      std::max(1.0, size.z() - 2.0 * shell)};

    const auto longSide = std::max(interior.x(), interior.y());
    const auto shortSide = std::min(interior.x(), interior.y());
    const auto planRatio = longSide / shortSide;

    auto notes = QJsonArray{};

    // The plan and the section are two different judgements. A room can be a good shape
    // on the floor and still be a box in the round.
    const auto nearCube = std::abs(planRatio - 1.0) <= cubeTolerance
                          && std::abs(interior.z() / shortSide - 1.0) <= cubeTolerance;
    if (nearCube)
    {
      notes.append(
        "near-cubic: equal in all three directions, which reads as a box rather than as "
        "a room. Break it with a different plan shape, a change of ceiling height, or a "
        "floor level that steps");
    }
    else if (std::abs(planRatio - 1.0) <= cubeTolerance)
    {
      notes.append(
        "square in plan: give it a direction - lengthen one axis, cut a corner, or set "
        "the openings off the centre line - so the space suggests where to go next");
    }

    if (std::abs(planRatio - GoldenRatio) < 0.08)
    {
      notes.append("plan is close to the golden section (1:1.618)");
    }

    notes.append(toQString(fmt::format(
      "ceiling {:.0f} units - {}", interior.z(), ceilingCharacter(interior.z()))));

    if (interior.z() >= PlayerHeight && longSide / interior.z() > 8.0)
    {
      notes.append(
        "very flat: more than eight times as long as it is tall, which reads as a "
        "corridor however wide it is");
    }

    entries.append(QJsonObject{
      {"name", toQString(containerName(*container))},
      {"id", static_cast<double>(context.idFor(*container))},
      {"bounds", toJson(bounds)},
      {"interior", toJson(interior)},
      {"plan_ratio", roundCoordinate(planRatio)},
      {"height_to_width", roundCoordinate(interior.z() / shortSide)},
      {"floor_area", roundCoordinate(interior.x() * interior.y())},
      {"near_cubic", nearCube},
      {"notes", notes},
    });
  }

  return QJsonObject{
    {"spaces", entries},
    {"reference",
     "Human scale: the player is 72 units tall with eyes at 56 and steps 18 units up. A "
     "doorway reads as a doorway near 64-96 wide and 112-128 tall; a corridor stops "
     "feeling like a corridor past about 192 wide. Proportion is judged against the "
     "shorter side, so widening a room changes how tall it feels"},
  };
}

QJsonValue designBays(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  const auto builder = makeBrushBuilder(map);
  const auto material = args.string("material", map.currentMaterialName());

  auto bounds = args.requireBounds("bounds");
  if (args.boolean("snap", true))
  {
    bounds = snapBounds(map, bounds);
  }
  requireNonDegenerate(bounds, "bounds");

  const auto module = args.number("module", 256.0);
  if (module < 32.0)
  {
    throw McpError{"module: bays smaller than 32 units are not worth building"};
  }

  const auto columnSize = args.number("column_size", 32.0);
  const auto beamDepth = args.number("beam_depth", 32.0);
  const auto withColumns = args.boolean("columns", true);
  const auto withBeams = args.boolean("beams", true);
  const auto axis = args.enumValue("ridge_axis", {"x", "y", "both"}, "both");
  const auto inset = args.number("inset", module / 2.0);

  const auto size = bounds.size();
  const auto countAlong = [&](const double length) {
    return std::max(1, static_cast<int>(std::round((length - 2.0 * inset) / module)) + 1);
  };
  const auto nx = countAlong(size.x());
  const auto ny = countAlong(size.y());

  const auto positionAlong = [&](const double min, const double length, const int count, const int i) {
    if (count <= 1)
    {
      return min + length / 2.0;
    }
    const auto span = length - 2.0 * inset;
    return min + inset + span * static_cast<double>(i) / static_cast<double>(count - 1);
  };

  auto brushSets = shapes::BrushSet{};
  const auto top = bounds.max.z() - (withBeams ? beamDepth : 0.0);

  if (withColumns)
  {
    for (auto iy = 0; iy < ny; ++iy)
    {
      for (auto ix = 0; ix < nx; ++ix)
      {
        const auto x = positionAlong(bounds.min.x(), size.x(), nx, ix);
        const auto y = positionAlong(bounds.min.y(), size.y(), ny, iy);
        const auto half = columnSize / 2.0;
        brushSets.push_back(shapes::boxPoints(vm::bbox3d{
          vm::vec3d{x - half, y - half, bounds.min.z()},
          vm::vec3d{x + half, y + half, top}}));
      }
    }
  }

  if (withBeams)
  {
    if (axis == "x" || axis == "both")
    {
      for (auto iy = 0; iy < ny; ++iy)
      {
        const auto y = positionAlong(bounds.min.y(), size.y(), ny, iy);
        brushSets.push_back(shapes::orientedBox(
          vm::vec3d{bounds.min.x(), y, top},
          vm::vec3d{bounds.max.x(), y, top},
          columnSize,
          beamDepth));
      }
    }
    if (axis == "y" || axis == "both")
    {
      for (auto ix = 0; ix < nx; ++ix)
      {
        const auto x = positionAlong(bounds.min.x(), size.x(), nx, ix);
        brushSets.push_back(shapes::orientedBox(
          vm::vec3d{x, bounds.min.y(), top},
          vm::vec3d{x, bounds.max.y(), top},
          columnSize,
          beamDepth));
      }
    }
  }

  auto brushes = buildBrushes(builder, brushSets, material, "the structural bays");
  // Columns march across a space on a grid without knowing what is already standing
  // there. Checking here is what stops a bay landing in the middle of a catwalk.
  const auto collisions =
    applyCollisionPolicy(context, map, brushes, args, "the structural bays");
  const auto count = static_cast<int>(brushes.size());

  auto transaction = mdl::Transaction{map, "Build Bays"};
  const auto nodes = addBrushes(map, std::move(brushes), true);
  if (nodes.empty())
  {
    transaction.cancel();
    throw McpError{"the bay structure could not be added to the map"};
  }

  auto json = QJsonObject{
    {"brush_count", count},
    {"bays_x", nx - 1},
    {"bays_y", ny - 1},
    {"module", roundCoordinate(module)},
    {"spacing_x", roundCoordinate(nx > 1 ? (size.x() - 2.0 * inset) / (nx - 1) : 0.0)},
    {"spacing_y", roundCoordinate(ny > 1 ? (size.y() - 2.0 * inset) / (ny - 1) : 0.0)},
  };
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
  transaction.commit();
  return json;
}

QJsonValue querySightlines(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  const auto from = args.requireVec3("from");
  const auto eye = from + vm::vec3d{0, 0, args.number("eye_height", PlayerEyeHeight)};
  const auto rays = static_cast<int>(args.count("rays", 32u));
  const auto maxDistance = args.number("max_distance", 4096.0);

  auto longest = 0.0;
  auto longestDirection = vm::vec3d{1, 0, 0};
  auto total = 0.0;
  auto samples = QJsonArray{};

  for (auto i = 0; i < rays; ++i)
  {
    const auto angle =
      2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(rays);
    const auto direction = vm::vec3d{std::cos(angle), std::sin(angle), 0};

    // March until the view is blocked. Stepping is enough here: this measures how far the
    // eye can see, not exactly which face stops it.
    auto distance = 0.0;
    const auto step = args.number("step", 16.0);
    while (distance < maxDistance)
    {
      const auto point = eye + direction * (distance + step);
      if (nav::isSolidAt(map, point))
      {
        break;
      }
      distance += step;
    }

    total += distance;
    if (distance > longest)
    {
      longest = distance;
      longestDirection = direction;
    }
    samples.append(QJsonObject{
      {"heading", roundCoordinate(angle * 180.0 / std::numbers::pi)},
      {"distance", roundCoordinate(distance)},
    });
  }

  const auto mean = rays > 0 ? total / static_cast<double>(rays) : 0.0;
  auto json = QJsonObject{
    {"from", toJson(eye)},
    {"longest_view", roundCoordinate(longest)},
    {"longest_heading",
     roundCoordinate(std::atan2(longestDirection.y(), longestDirection.x()) * 180.0 / std::numbers::pi)},
    {"mean_view", roundCoordinate(mean)},
    {"samples", samples},
  };

  if (args.boolean("targets", false))
  {
    json["note"] = "pass \"to\" to test one specific vista instead of sweeping";
  }
  if (const auto to = args.optionalVec3("to"))
  {
    const auto target = *to + vm::vec3d{0, 0, args.number("eye_height", PlayerEyeHeight)};
    const auto delta = target - eye;
    const auto span = vm::length(delta);
    const auto direction = span > 1e-6 ? delta / span : vm::vec3d{1, 0, 0};

    auto blockedAt = std::optional<double>{};
    for (auto distance = 16.0; distance < span; distance += 8.0)
    {
      if (nav::isSolidAt(map, eye + direction * distance))
      {
        blockedAt = distance;
        break;
      }
    }
    json["target_visible"] = !blockedAt.has_value();
    json["target_distance"] = roundCoordinate(span);
    if (blockedAt)
    {
      json["blocked_at"] = toJson(eye + direction * *blockedAt);
    }
  }

  json["reference"] =
    "A long view is what makes a route legible: put something worth walking to at the "
    "end of it. An axis that lines several doorways up (enfilade) turns a chain of rooms "
    "into one vista, and a focal point at the far end tells the player which way to go "
    "without a marker";
  return json;
}

QJsonValue queryClearance(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  auto volume = vm::bbox3d{};
  if (const auto bounds = args.optionalBounds("bounds"))
  {
    volume = *bounds;
  }
  else
  {
    const auto position = args.requireVec3("position");
    const auto size = args.vec3("size", vm::vec3d{32, 32, 72});
    const auto anchor = args.enumValue("anchor", {"base", "center"}, "base");
    const auto half = size / 2.0;
    const auto center =
      anchor == "base" ? position + vm::vec3d{0, 0, half.z()} : position;
    volume = vm::bbox3d{center - half, center + half};
  }
  requireNonDegenerate(volume, "the volume");

  // Build the test shape as a brush so the check is the same one the builders run, rather
  // than a bounding-box approximation that would disagree with them on angled geometry.
  const auto builder = makeBrushBuilder(map);
  const auto probe = requireValue(
    builder.createCuboid(volume, map.currentMaterialName()),
    "could not build a brush for that volume");

  auto candidates = std::vector<mdl::Brush>{};
  candidates.push_back(probe);
  const auto report =
    findCollisions(map, candidates, args.number("joint_tolerance", 16.0));

  auto hits = QJsonArray{};
  const auto limit = args.count("limit", 12u);
  for (const auto& collision : report.collisions)
  {
    if (static_cast<size_t>(hits.size()) >= limit)
    {
      break;
    }
    hits.append(QJsonObject{
      {"id", static_cast<double>(context.idFor(*collision.existing))},
      {"kind",
       toQString(
         collision.kind == CollisionKind::Penetration ? "penetration" : "joint")},
      {"overlap", toJson(collision.overlap)},
      {"layer", toQString(collision.existing->containingLayer() != nullptr
                            ? collision.existing->containingLayer()->name()
                            : std::string{})},
    });
  }

  // The spatial facts that decide whether something can go here at all.
  const auto center = volume.center();
  const auto floor = nav::floorBelow(map, vm::vec3d{center.x(), center.y(), volume.min.z() + 1.0});

  auto json = QJsonObject{
    {"volume", toJson(volume)},
    {"clear", report.collisions.empty()},
    {"penetrations", static_cast<int>(report.penetrations)},
    {"joints", static_cast<int>(report.joints)},
    {"hits", hits},
    {"inside_solid", nav::isSolidAt(map, center)},
  };
  if (floor)
  {
    json["floor_below"] = roundCoordinate(*floor);
    json["height_above_floor"] = roundCoordinate(volume.min.z() - *floor);
  }
  else
  {
    json["floor_below"] = QJsonValue{};
    json["note"] = "nothing below this volume to stand on or sit on";
  }
  return json;
}

QJsonValue queryLeaks(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  auto params = nav::NavParams{};
  params.cellSize = args.number("cell_size", 24.0);
  const auto region = args.optionalBounds("region").value_or(nav::defaultNavRegion(map));

  const auto traceFrom = args.optionalVec3("from");
  const auto result = nav::findLeaks(map, params, region, traceFrom);

  auto points = QJsonArray{};
  for (const auto& point : result.leakPoints)
  {
    points.append(toJson(point));
  }

  auto json = QJsonObject{
    {"sealed", result.sealed},
    {"leaking_cells", static_cast<int>(result.leakingSpans)},
    {"cell_size", params.cellSize},
    {"leak_points", points},
  };
  if (!result.escapePath.empty())
  {
    json["escape_path"] = toJson(result.escapePath);
    json["hole_near"] = toJson(result.escapePath.back());
  }
  if (!result.sealed)
  {
    json["advice"] =
      "the outside reached these standing positions, so the shell is open somewhere near "
      "each of them - look for a wall that stops short of the floor or ceiling, a carve "
      "that went through the outside face, or a room whose footprint does not close";
  }
  return json;
}

QJsonValue queryValidate(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  auto problems = QJsonArray{};
  const auto limit = args.count("limit", 40u);
  const auto addProblem = [&](const std::string& kind, const std::string& detail, QJsonObject extra) {
    if (static_cast<size_t>(problems.size()) >= limit)
    {
      return;
    }
    extra["kind"] = toQString(kind);
    extra["detail"] = toQString(detail);
    problems.append(extra);
  };

  auto counts = QJsonObject{};

  // 1. Solid brushes sharing volume. Overlaps are not fatal to a compile but they waste
  // faces, produce z-fighting, and are usually the sign of geometry placed by arithmetic
  // that did not quite line up.
  if (args.boolean("overlaps", true))
  {
    const auto acrossGroupsOnly = args.boolean("across_groups", true);
    const auto brushes = brushesUnder(map.worldNode());
    auto overlapping = 0;
    auto withinAssemblies = 0;
    auto duplicates = 0;
    auto containments = 0;
    // Collected separately so they can be reported ahead of the ordinary overlaps.
    auto redundant = QJsonArray{};
    for (auto i = size_t{0}; i < brushes.size(); ++i)
    {
      for (auto j = i + 1u; j < brushes.size(); ++j)
      {
        const auto& a = brushes[i]->brush();
        const auto& b = brushes[j]->brush();
        if (!a.bounds().intersects(b.bounds()) || !a.intersects(b))
        {
          continue;
        }
        // Brushes that merely touch share a face, not a volume; require a real overlap.
        const auto shared = vm::intersect(a.bounds(), b.bounds());
        const auto size = shared.size();
        if (size.x() < 1.0 || size.y() < 1.0 || size.z() < 1.0)
        {
          continue;
        }

        const auto* groupA = enclosingGroup(*brushes[i]);
        const auto* groupB = enclosingGroup(*brushes[j]);
        if (groupA != nullptr && groupA == groupB)
        {
          ++withinAssemblies;
          if (acrossGroupsOnly)
          {
            continue;
          }
        }
        ++overlapping;

        // Sort the wheat from the chaff. Most overlaps in a finished map are deliberate:
        // a dado band is built to straddle the wall face with half of it buried, a pipe
        // bracket is meant to bite into its pipe. Reporting those alongside real mistakes
        // buries the mistakes - six hundred "problems" that are almost all correct is the
        // same as no report at all, especially once the limit truncates it.
        //
        // What is never deliberate is one brush duplicating another, or one sitting
        // wholly inside another. Those are pure waste and they z-fight on every coplanar
        // face, which is what a stripe of flickering black across a floor actually is.
        // They go first, and they are named differently, so the genuine faults are at the
        // top of the list instead of on page four.
        const auto boundsA = a.bounds();
        const auto boundsB = b.bounds();
        const auto duplicate =
          vm::is_equal(boundsA.min, boundsB.min, 1.0)
          && vm::is_equal(boundsA.max, boundsB.max, 1.0);
        const auto contained = !duplicate
                               && (boundsA.contains(boundsB) || boundsB.contains(boundsA));

        auto record = QJsonObject{
          {"ids",
           QJsonArray{
             static_cast<double>(context.idFor(*brushes[i])),
             static_cast<double>(context.idFor(*brushes[j]))}},
          {"overlap", toJson(shared)},
        };

        if (duplicate)
        {
          ++duplicates;
          redundant.append(QJsonObject{
            {"kind", QStringLiteral("duplicate_brush")},
            {"detail",
             QStringLiteral(
               "two brushes occupy the same box - one is pure waste and the pair will "
               "z-fight across every face. Delete one")},
            {"ids", record["ids"]},
            {"overlap", record["overlap"]},
          });
        }
        else if (contained)
        {
          ++containments;
          redundant.append(QJsonObject{
            {"kind", QStringLiteral("contained_brush")},
            {"detail",
             QStringLiteral(
               "one brush sits wholly inside another, so it adds nothing but z-fighting "
               "where their faces coincide. Delete the inner one")},
            {"ids", record["ids"]},
            {"overlap", record["overlap"]},
          });
        }
        else
        {
          addProblem(
            "overlapping_brushes",
            "two solid brushes share volume - one of them may be redundant, and the pair "
            "will z-fight where their faces coincide. Trim or dressing built to straddle "
            "a wall face is expected to show up here",
            record);
        }
      }
    }
    counts["overlapping_pairs"] = overlapping;
    counts["duplicate_brushes"] = duplicates;
    counts["contained_brushes"] = containments;
    counts["joints_within_assemblies"] = withinAssemblies;
    if (acrossGroupsOnly && withinAssemblies > 0)
    {
      counts["note"] =
        "pairs that share volume inside one group are counted separately and not "
        "reported: pieces of an assembly are meant to meet. Pass across_groups false to "
        "see them";
    }
    if (duplicates > 0 || containments > 0)
    {
      counts["overlap_advice"] =
        "duplicate and contained brushes are listed first and are always worth deleting; "
        "the plain overlaps after them are mostly trim meeting the wall it is mounted on";

      // Overlaps are the first check, so everything in `problems` so far is an ordinary
      // overlap. Put the redundant brushes in front of them and let the limit bite on the
      // tail, where it costs nothing.
      auto ordered = redundant;
      for (const auto& entry : problems)
      {
        if (static_cast<size_t>(ordered.size()) >= limit)
        {
          break;
        }
        ordered.append(entry);
      }
      while (static_cast<size_t>(ordered.size()) > limit)
      {
        ordered.removeLast();
      }
      problems = ordered;
    }
  }

  // 2. Everything the player cannot get to. This is the check that catches a room built
  // and never joined, which no amount of looking at one room at a time will find.
  if (const auto start = args.optionalVec3("from"))
  {
    const auto params = nav::NavParams{};
    const auto& grid = context.navCache().grid(params, nav::defaultNavRegion(map), nullptr);
    const auto reach = nav::reachableFrom(grid, *start);

    counts["standable_spans"] = static_cast<int>(grid.clearSpanCount);
    counts["reached_spans"] = static_cast<int>(reach.reachedSpans);

    if (!reach.startWalkable)
    {
      addProblem(
        "start_not_walkable",
        nav::describe(nav::PathFailure::StartNotWalkable),
        QJsonObject{{"point", toJson(*start)}});
    }
    else
    {
      auto filter = NodeFilter{};
      filter.types = {"group"};
      for (auto* group : findNodes(map, filter))
      {
        const auto bounds = group->logicalBounds();
        if (bounds.is_empty())
        {
          continue;
        }
        auto ix0 = 0, iy0 = 0, ix1 = 0, iy1 = 0;
        grid.cellAt(bounds.min, ix0, iy0);
        grid.cellAt(bounds.max, ix1, iy1);
        ix0 = std::max(0, ix0);
        iy0 = std::max(0, iy0);
        ix1 = std::min(grid.nx - 1, ix1);
        iy1 = std::min(grid.ny - 1, iy1);

        auto standable = 0;
        auto reached = 0;
        for (auto iy = iy0; iy <= iy1; ++iy)
        {
          for (auto ix = ix0; ix <= ix1; ++ix)
          {
            const auto column = grid.columnIndex(ix, iy);
            for (auto span = size_t{0}; span < grid.columns[column].size(); ++span)
            {
              const auto& candidate = grid.columns[column][span];
              const auto floorZ = static_cast<double>(candidate.floorZ);
              if (!candidate.clear || floorZ < bounds.min.z() || floorZ > bounds.max.z())
              {
                continue;
              }
              ++standable;
              reached += reach.visited[grid.nodeIndex(column, span)] ? 1 : 0;
            }
          }
        }
        if (standable > 0 && reached == 0)
        {
          addProblem(
            "unreachable_area",
            "this area has standing room but nothing joins it to the rest of the map - "
            "the opening it needs was never cut, or the corridor to it stops short",
            QJsonObject{
              {"name", toQString(containerName(*group))},
              {"id", static_cast<double>(context.idFor(*group))},
              {"bounds", toJson(bounds)},
              {"standable_cells", standable},
            });
        }
      }
    }
  }
  else
  {
    counts["reachability"] = "skipped - pass \"from\" (usually the info_player_start) to "
                             "check what the player can get to";
  }

  if (args.boolean("leaks", true))
  {
    auto leakParams = nav::NavParams{};
    leakParams.cellSize = args.number("leak_cell_size", 32.0);
    const auto leaks =
      nav::findLeaks(map, leakParams, nav::defaultNavRegion(map));
    counts["sealed"] = leaks.sealed;
    if (!leaks.sealed)
    {
      counts["leaking_cells"] = static_cast<int>(leaks.leakingSpans);
      for (const auto& point : leaks.leakPoints)
      {
        addProblem(
          "leak",
          "the void outside the map reaches this spot - the shell is open nearby, which "
          "means the compiler cannot tell inside from outside",
          QJsonObject{{"point", toJson(point)}});
      }
    }
  }

  return QJsonObject{
    {"problem_count", problems.size()},
    {"problems", problems},
    {"counts", counts},
    {"truncated", static_cast<size_t>(problems.size()) >= limit},
  };
}

} // namespace

void registerDesignCommands(McpCommandRegistry& registry)
{
  registry.add(
    {"query.clearance",
     "Ask what is already in a volume before building there: what it would hit, whether "
     "each hit is a joint or a straight-through penetration, and what is under it. Use "
     "it to place a prop, a column or a prefab without discovering afterwards that it "
     "runs through a catwalk",
     "bounds | position, size?, anchor?, joint_tolerance?, limit?"},
    queryClearance);

  registry.add(
    {"query.validate",
     "Sweep the map for the structural mistakes that are invisible one room at a time: "
     "brushes sharing volume, and areas the player cannot reach. Pass \"from\" to check "
     "reachability from the player start",
     "from?, overlaps?, across_groups?, leaks?, leak_cell_size?, limit?"},
    queryValidate);

  registry.add(
    {"query.leaks",
     "Check the map is watertight by flooding the empty space from outside and seeing "
     "whether it gets in. Pass \"from\" (a point inside the level) to trace the route "
     "the void takes to get out - where that path crosses what should be a wall is the "
     "hole, which is the only part of a leak report you can act on",
     "from?, cell_size?, region?"},
    queryLeaks);

  registry.add(
    {"design.critique",
     "Measure every room against human scale and proportion, and say how each one will "
     "read to a player standing in it - which are boxes, which are corridors in "
     "disguise, and how the ceiling height lands",
     "group_by?, name?, layer?, thickness?, cube_tolerance?"},
    designCritique);

  registry.add(
    {"design.bays",
     "Lay a structural frame of columns and beams across a space on a regular module. "
     "This is what gives a large industrial or civic interior its rhythm, and it makes "
     "everything else in the room line up because there is now a grid to line up to",
     "bounds, module?, column_size?, beam_depth?, columns?, beams?, ridge_axis?, inset?, "
     "material?, group?, snap?, collide?, joint_tolerance?, collide_limit?, min_length?"},
    designBays);

  registry.add(
    {"query.sightlines",
     "How far the player can see from a point, sweeping the horizon, plus whether one "
     "specific target is in view. Use it to find where a vista wants a focal point, and "
     "to check that a landmark is actually visible from where it needs to be",
     "from, to?, rays?, max_distance?, step?, eye_height?, targets?"},
    querySightlines);
}

} // namespace tb::mcp
