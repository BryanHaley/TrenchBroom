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

#include "mcp/McpBuildUtils.h"

#include "mcp/McpArgs.h"
#include "mcp/McpContext.h"
#include "mcp/McpError.h"
#include "mcp/McpJson.h"
#include "mdl/Brush.h"
#include "mdl/BrushFace.h"
#include "mdl/BrushNode.h"
#include "mdl/EntityNodeBase.h"
#include "mdl/GameConfig.h"
#include "mdl/GameInfo.h"
#include "mdl/Grid.h"
#include "mdl/Map.h"
#include "mdl/Map_Nodes.h"
#include "mdl/Map_Selection.h"
#include "mdl/Map_Brushes.h"
#include "mdl/UvAlignment.h"
#include "mdl/Node.h"
#include "mdl/Transaction.h"
#include "mdl/WorldNode.h"

#include <fmt/format.h>

#include <algorithm>
#include <map>
#include <cmath>
#include <utility>

namespace tb::mcp
{

std::vector<WallPiece> splitWall(
  const double hMin,
  const double hMax,
  const double zMin,
  const double zMax,
  const std::vector<Opening>& openings)
{
  auto cuts = std::vector<double>{hMin, hMax};
  for (const auto& opening : openings)
  {
    if (opening.h0 > hMin && opening.h0 < hMax)
    {
      cuts.push_back(opening.h0);
    }
    if (opening.h1 > hMin && opening.h1 < hMax)
    {
      cuts.push_back(opening.h1);
    }
  }
  std::sort(cuts.begin(), cuts.end());
  cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());

  auto result = std::vector<WallPiece>{};

  for (size_t i = 0u; i + 1u < cuts.size(); ++i)
  {
    const auto a = cuts[i];
    const auto b = cuts[i + 1u];
    if (b - a <= 0.0)
    {
      continue;
    }

    // The z ranges blocked by every opening that spans this whole slab.
    auto blocked = std::vector<std::pair<double, double>>{};
    for (const auto& opening : openings)
    {
      if (opening.h0 <= a && opening.h1 >= b)
      {
        blocked.emplace_back(std::max(opening.z0, zMin), std::min(opening.z1, zMax));
      }
    }
    std::sort(blocked.begin(), blocked.end());

    auto z = zMin;
    for (const auto& [blockedFrom, blockedTo] : blocked)
    {
      if (blockedTo <= z)
      {
        continue;
      }
      if (blockedFrom > z)
      {
        result.push_back({a, b, z, blockedFrom});
      }
      z = std::max(z, blockedTo);
    }
    if (z < zMax)
    {
      result.push_back({a, b, z, zMax});
    }
  }

  return result;
}

namespace
{
/** Enough for a detailed dome; far short of anything that would wedge the editor. */
constexpr auto MaxBrushesPerCall = 600u;
} // namespace

int resolveFlagNames(
  const mdl::FlagsConfig& config,
  const std::vector<std::string>& names,
  const std::string& parameterName)
{
  auto mask = 0;
  for (const auto& name : names)
  {
    const auto value = config.flagValue(name);
    if (value == 0)
    {
      throwMcpError(
        "{}: this game defines no flag called \"{}\" - call query.surface_flags to see "
        "the ones it does define",
        parameterName,
        name);
    }
    mask |= value;
  }
  return mask;
}

std::vector<mdl::Brush> buildBrushes(
  const mdl::BrushBuilder& builder,
  const shapes::BrushSet& brushSets,
  const std::string& material,
  const std::string& what)
{
  if (brushSets.empty())
  {
    throwMcpError("{} produced no geometry - check the sizes you passed", what);
  }
  if (brushSets.size() > MaxBrushesPerCall)
  {
    throwMcpError(
      "{} would need {} brushes, which is past the {} brush limit for one call - reduce "
      "the segment, ring or bay count",
      what,
      brushSets.size(),
      MaxBrushesPerCall);
  }

  auto result = std::vector<mdl::Brush>{};
  result.reserve(brushSets.size());
  for (size_t i = 0u; i < brushSets.size(); ++i)
  {
    result.push_back(requireValue(
      builder.createBrush(brushSets[i], material),
      fmt::format(
        "could not build piece {} of {} of {}", i + 1u, brushSets.size(), what)));
  }
  return result;
}

mdl::BrushBuilder makeBrushBuilder(const mdl::Map& map)
{
  return mdl::BrushBuilder{
    map.worldNode().mapFormat(),
    map.worldBounds(),
    map.gameInfo().gameConfig.faceAttribsConfig.defaultUvAttributes,
    map.gameInfo().gameConfig.faceAttribsConfig.defaultSurfaceAttributes};
}

vm::bbox3d snapBounds(const mdl::Map& map, const vm::bbox3d& bounds)
{
  const auto& grid = map.grid();
  return vm::bbox3d{grid.snap(bounds.min), grid.snap(bounds.max)};
}

void requireNonDegenerate(const vm::bbox3d& bounds, const std::string& parameterName)
{
  const auto size = bounds.size();
  if (size.x() <= 0.0 || size.y() <= 0.0 || size.z() <= 0.0)
  {
    throwMcpError(
      "{}: the box {} to {} has zero extent on at least one axis, so no brush can be "
      "built from it",
      parameterName,
      toString(bounds.min),
      toString(bounds.max));
  }
}

std::vector<mdl::BrushNode*> addBrushes(
  mdl::Map& map, std::vector<mdl::Brush> brushes, const bool select)
{
  auto brushNodes = std::vector<mdl::BrushNode*>{};
  auto nodes = std::vector<mdl::Node*>{};
  brushNodes.reserve(brushes.size());
  nodes.reserve(brushes.size());

  for (auto& brush : brushes)
  {
    auto* brushNode = new mdl::BrushNode{std::move(brush)};
    brushNodes.push_back(brushNode);
    nodes.push_back(brushNode);
  }

  if (mdl::addNodes(map, {{&mdl::parentForNodes(map), nodes}}).empty())
  {
    return {};
  }

  if (select)
  {
    mdl::deselectAll(map);
    mdl::selectNodes(map, nodes);
  }

  return brushNodes;
}

std::vector<mdl::Node*> toNodeVector(const std::vector<mdl::BrushNode*>& brushNodes)
{
  return {brushNodes.begin(), brushNodes.end()};
}

CarveResult carveOut(
  mdl::Map& map,
  const mdl::Brush& cutter,
  const std::vector<const mdl::Node*>& exclude)
{
  const auto cutterBounds = cutter.bounds();

  auto targets = std::vector<mdl::BrushNode*>{};
  const auto collect = [&](auto&& self, mdl::Node& node) -> void {
    if (auto* brushNode = dynamic_cast<mdl::BrushNode*>(&node))
    {
      if (
        brushNode->brush().bounds().intersects(cutterBounds)
        && std::ranges::find(exclude, &node) == exclude.end())
      {
        targets.push_back(brushNode);
      }
      return;
    }
    for (auto* child : node.children())
    {
      self(self, *child);
    }
  };
  collect(collect, map.worldNode());

  auto result = CarveResult{};
  auto toAdd = std::map<mdl::Node*, std::vector<mdl::Node*>>{};
  auto toRemove = std::vector<mdl::Node*>{};
  const auto subtrahends = std::vector<const mdl::Brush*>{&cutter};

  for (auto* target : targets)
  {
    // The faces the cut creates inherit the material of the brush being cut, so a doorway
    // reveal shows the wall it was cut through. Handing them the editor's current material
    // instead leaves every reveal in whatever happened to be selected at the time - often
    // nothing at all, which is how a map ends up full of untextured door jambs.
    //
    // Which of the brush's materials that is has to be decided by area rather than by face
    // order. A brush that has been cut before carries the previous reveal's material on
    // some small end face, and face order is arbitrary, so taking the first face can hand
    // the new reveal a material that covers almost none of the brush - a dado band whose
    // cut ends come out in the wall's material rather than its own. The material covering
    // the most surface is what the brush reads as.
    const auto& faces = target->brush().faces();
    auto areaByMaterial = std::map<std::string, double>{};
    for (const auto& face : faces)
    {
      areaByMaterial[face.materialName()] += face.area();
    }
    const auto widest = std::ranges::max_element(
      areaByMaterial, {}, [](const auto& entry) { return entry.second; });
    const auto revealMaterial = widest == areaByMaterial.end()
                                  ? map.currentMaterialName()
                                  : widest->first;

    auto fragments = target->brush().subtract(
      map.worldNode().mapFormat(), map.worldBounds(), revealMaterial, subtrahends);

    auto kept = std::vector<mdl::Node*>{};
    auto carved = false;
    for (auto& fragment : fragments)
    {
      if (fragment.is_success())
      {
        kept.push_back(new mdl::BrushNode{std::move(fragment).value()});
      }
      carved = true;
    }

    if (!carved && kept.empty())
    {
      // The cutter's bounding box touched this brush but the shapes do not actually
      // overlap, so there is nothing to do.
      continue;
    }
    // A brush swallowed whole leaves no fragments, which is a legitimate result: the
    // opening removed all of it.
    ++result.brushesCarved;
    result.fragmentsProduced += kept.size();
    ++result.brushesRemoved;

    if (!kept.empty())
    {
      auto& forParent = toAdd[target->parent()];
      forParent.insert(forParent.end(), kept.begin(), kept.end());
    }
    toRemove.push_back(target);
  }

  if (toRemove.empty())
  {
    return result;
  }

  auto transaction = mdl::Transaction{map, "Carve Opening"};
  if (!toAdd.empty())
  {
    mdl::addNodes(map, toAdd);
  }
  mdl::removeNodes(map, toRemove);
  if (!transaction.commit())
  {
    throw McpError{"the opening could not be carved"};
  }
  return result;
}

void applyUvPolicy(mdl::Map& map, const std::string& policy)
{
  if (policy == "keep" || !map.selection().hasAnyBrushFaces())
  {
    return;
  }
  if (policy == "fit")
  {
    mdl::autoFitUv(map);
  }
  else if (policy == "align")
  {
    mdl::alignUv(map, mdl::UvPolicy::best);
  }
}

namespace
{

/** Brushes that occupy space you could bump into. Triggers and decoration do not. */
bool isPhysicalGeometry(const mdl::Node& node)
{
  for (const auto* parent = node.parent(); parent != nullptr; parent = parent->parent())
  {
    if (const auto* entity = dynamic_cast<const mdl::EntityNodeBase*>(parent))
    {
      const auto classname = entity->entity().classname();
      return !classname.starts_with("trigger_") && classname != "func_illusionary"
             && classname != "func_detail_illusionary";
    }
  }
  return true;
}

void collectPhysicalBrushes(mdl::Node& node, std::vector<mdl::BrushNode*>& result)
{
  if (auto* brushNode = dynamic_cast<mdl::BrushNode*>(&node))
  {
    if (isPhysicalGeometry(node))
    {
      result.push_back(brushNode);
    }
    return;
  }
  for (auto* child : node.children())
  {
    collectPhysicalBrushes(*child, result);
  }
}

/** True for a plain axis-aligned box, which is the only shape worth trimming. */
bool isAxisAlignedBox(const mdl::Brush& brush)
{
  if (brush.faces().size() != 6u)
  {
    return false;
  }
  return std::ranges::all_of(brush.faces(), [](const auto& face) {
    const auto& normal = face.boundary().normal;
    const auto axes = std::abs(normal.x()) + std::abs(normal.y()) + std::abs(normal.z());
    return std::abs(axes - 1.0) < 1e-6;
  });
}

/** The axis a brush is longest along - the direction a post or a beam "runs". */
size_t dominantAxis(const vm::bbox3d& bounds)
{
  const auto size = bounds.size();
  if (size.x() >= size.y() && size.x() >= size.z())
  {
    return 0u;
  }
  return size.y() >= size.z() ? 1u : 2u;
}

std::string describeKind(const CollisionKind kind)
{
  switch (kind)
  {
  case CollisionKind::Touching:
    return "touching";
  case CollisionKind::Joint:
    return "joint";
  case CollisionKind::Penetration:
    return "penetration";
  }
  return "touching";
}

} // namespace

std::vector<size_t> CollisionReport::penetratingCandidates() const
{
  auto result = std::vector<size_t>{};
  for (const auto& collision : collisions)
  {
    if (
      collision.kind == CollisionKind::Penetration
      && std::ranges::find(result, collision.candidate) == result.end())
    {
      result.push_back(collision.candidate);
    }
  }
  return result;
}

std::vector<std::pair<double, double>> obstructionRuns(
  mdl::Map& map, const vm::bbox3d& volume, const size_t axis)
{
  auto brushes = std::vector<mdl::BrushNode*>{};
  collectPhysicalBrushes(map.worldNode(), brushes);

  auto runs = std::vector<std::pair<double, double>>{};
  for (const auto* node : brushes)
  {
    const auto& bounds = node->brush().bounds();
    if (bounds.intersects(volume))
    {
      runs.emplace_back(bounds.min[axis], bounds.max[axis]);
    }
  }

  std::ranges::sort(runs, [](const auto& lhs, const auto& rhs) {
    return lhs.first < rhs.first;
  });

  auto merged = std::vector<std::pair<double, double>>{};
  for (const auto& run : runs)
  {
    if (!merged.empty() && run.first <= merged.back().second + 1e-6)
    {
      merged.back().second = std::max(merged.back().second, run.second);
    }
    else
    {
      merged.push_back(run);
    }
  }
  return merged;
}

CollisionReport findCollisions(
  mdl::Map& map,
  const std::vector<mdl::Brush>& candidates,
  const double jointTolerance,
  const std::vector<const mdl::Node*>& exclude)
{
  auto existing = std::vector<mdl::BrushNode*>{};
  collectPhysicalBrushes(map.worldNode(), existing);
  if (!exclude.empty())
  {
    // A prefab is already in the map by the time it can be checked, so it has to be
    // excluded from its own collision test or every piece would collide with its
    // neighbours in the same assembly.
    std::erase_if(existing, [&](const auto* node) {
      return std::ranges::find(exclude, static_cast<const mdl::Node*>(node))
             != exclude.end();
    });
  }

  auto report = CollisionReport{};
  for (auto i = size_t{0}; i < candidates.size(); ++i)
  {
    const auto& candidate = candidates[i];
    const auto candidateBounds = candidate.bounds();
    const auto axis = dominantAxis(candidateBounds);
    const auto low = candidateBounds.min[axis];
    const auto high = candidateBounds.max[axis];

    for (auto* node : existing)
    {
      const auto& other = node->brush();
      if (!candidateBounds.intersects(other.bounds()) || !candidate.intersects(other))
      {
        continue;
      }

      const auto overlap = vm::intersect(candidateBounds, other.bounds());
      const auto size = overlap.size();

      auto kind = CollisionKind::Touching;
      if (size.x() > 0.5 && size.y() > 0.5 && size.z() > 0.5)
      {
        // The overlap has real volume. Whether that is a joint or a penetration depends
        // on whether it reaches an end of the new brush along the axis it runs.
        kind = overlap.min[axis] <= low + jointTolerance
                   || overlap.max[axis] >= high - jointTolerance
                 ? CollisionKind::Joint
                 : CollisionKind::Penetration;
      }

      if (kind == CollisionKind::Touching)
      {
        continue;
      }
      if (kind == CollisionKind::Penetration)
      {
        ++report.penetrations;
      }
      else
      {
        ++report.joints;
      }
      report.collisions.push_back(Collision{i, node, kind, overlap});
    }
  }
  return report;
}

QJsonObject applyCollisionPolicy(
  McpContext& context,
  mdl::Map& map,
  std::vector<mdl::Brush>& brushes,
  const McpArgs& args,
  const std::string& what)
{
  const auto policy =
    args.enumValue("collide", {"off", "warn", "skip", "trim", "refuse"}, "warn");
  if (policy == "off" || brushes.empty())
  {
    return {};
  }

  const auto report =
    findCollisions(map, brushes, args.number("joint_tolerance", 16.0));
  if (report.penetrations == 0u)
  {
    return {};
  }

  auto details = QJsonArray{};
  const auto limit = args.count("collide_limit", 8u);
  for (const auto& collision : report.collisions)
  {
    if (collision.kind != CollisionKind::Penetration
        || static_cast<size_t>(details.size()) >= limit)
    {
      continue;
    }
    details.append(QJsonObject{
      {"piece", static_cast<int>(collision.candidate)},
      {"hits_id", static_cast<double>(context.idFor(*collision.existing))},
      {"kind", toQString(describeKind(collision.kind))},
      {"overlap", toJson(collision.overlap)},
    });
  }

  const auto offending = report.penetratingCandidates();

  if (policy == "refuse")
  {
    throwMcpError(
      "{}: {} of {} pieces would pass through geometry that is already there, so nothing "
      "was built. Pass collide \"trim\" to shorten them so they stop at what they hit "
      "(usually what structure wants - a column that meets a catwalk should hold it up, "
      "not spear it), \"skip\" to leave those pieces out, or \"off\" if the overlap is "
      "deliberate. First offender overlaps {} .. {}",
      what,
      offending.size(),
      brushes.size(),
      toString(report.collisions.front().overlap.min),
      toString(report.collisions.front().overlap.max));
  }

  auto json = QJsonObject{
    {"collisions", details},
    {"penetrations", static_cast<int>(report.penetrations)},
  };

  if (policy == "trim")
  {
    // Shorten each offending piece so it stops at what it ran into instead of passing
    // through it. For a column meeting a catwalk this is the answer the geometry wanted
    // all along: the column stops under the deck and carries it.
    const auto builder = makeBrushBuilder(map);
    const auto minLength = args.number("min_length", 16.0);
    auto trimmed = 0;
    auto dropped = 0;

    auto kept = std::vector<mdl::Brush>{};
    kept.reserve(brushes.size());
    for (auto i = size_t{0}; i < brushes.size(); ++i)
    {
      if (std::ranges::find(offending, i) == offending.end())
      {
        kept.push_back(std::move(brushes[i]));
        continue;
      }
      if (!isAxisAlignedBox(brushes[i]))
      {
        // Not a box, so there is no honest way to shorten it; leave it out rather than
        // producing a shape nobody asked for.
        ++dropped;
        continue;
      }

      const auto bounds = brushes[i].bounds();
      const auto axis = dominantAxis(bounds);
      auto low = bounds.min[axis];
      auto high = bounds.max[axis];

      // Cut back to the nearest obstruction, keeping whichever side is longer - that is
      // the side that is bearing on something.
      auto lowCut = low;
      auto highCut = high;
      for (const auto& collision : report.collisions)
      {
        if (collision.candidate != i || collision.kind != CollisionKind::Penetration)
        {
          continue;
        }
        highCut = std::min(highCut, collision.overlap.min[axis]);
        lowCut = std::max(lowCut, collision.overlap.max[axis]);
      }

      // A vertical member keeps its lower part, whatever the lengths: a column carries
      // load down to the ground, so the piece worth keeping is the one standing on
      // something. A horizontal member has no such preference, so the longer part wins.
      if (axis == 2u || highCut - low >= high - lowCut)
      {
        high = highCut;
      }
      else
      {
        low = lowCut;
      }

      if (high - low < minLength)
      {
        ++dropped;
        continue;
      }

      auto shortened = bounds;
      shortened.min[axis] = low;
      shortened.max[axis] = high;
      auto rebuilt = builder.createCuboid(shortened, map.currentMaterialName());
      if (!rebuilt.is_success())
      {
        ++dropped;
        continue;
      }
      ++trimmed;
      kept.push_back(std::move(rebuilt).value());
    }

    json["trimmed"] = trimmed;
    json["dropped"] = dropped;
    brushes = std::move(kept);
    if (brushes.empty())
    {
      throwMcpError(
        "{}: every piece ran into geometry that is already there and none could be "
        "shortened, so there was nothing left to build",
        what);
    }
  }
  else if (policy == "skip")
  {
    auto kept = std::vector<mdl::Brush>{};
    kept.reserve(brushes.size());
    for (auto i = size_t{0}; i < brushes.size(); ++i)
    {
      if (std::ranges::find(offending, i) == offending.end())
      {
        kept.push_back(std::move(brushes[i]));
      }
    }
    json["skipped"] = static_cast<int>(brushes.size() - kept.size());
    brushes = std::move(kept);
    if (brushes.empty())
    {
      throwMcpError(
        "{}: every piece would pass through geometry that is already there, so there was "
        "nothing left to build",
        what);
    }
  }
  else
  {
    json["warning"] = toQString(fmt::format(
      "{} of {} pieces pass through geometry that is already there - they were still "
      "built. Pass collide \"skip\" to leave them out, or \"refuse\" to make this an "
      "error",
      offending.size(),
      brushes.size()));
  }

  return json;
}

} // namespace tb::mcp
