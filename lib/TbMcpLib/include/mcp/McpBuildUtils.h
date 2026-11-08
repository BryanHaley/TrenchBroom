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

#pragma once

#include <QJsonObject>

#include "mcp/McpShapes.h"
#include "mdl/BrushBuilder.h"

#include "vm/bbox.h"

#include <string>
#include <vector>

namespace tb::mdl
{
struct FlagsConfig;
class Brush;
class BrushNode;
class Map;
class Node;
} // namespace tb::mdl

namespace tb::mcp
{
class McpArgs;
class McpContext;


/** A door or window, in wall-local coordinates: h runs along the wall, z is up. */
struct Opening
{
  double h0 = 0.0;
  double h1 = 0.0;
  double z0 = 0.0;
  double z1 = 0.0;
};

/** One solid piece of a wall, as {h0, h1, z0, z1}. */
using WallPiece = std::array<double, 4>;

/**
 * Splits a wall rectangle into the solid pieces left over once the openings are removed.
 * Working this out analytically rather than with CSG keeps a wall down to a handful of
 * clean axis-aligned brushes, and avoids carving whatever else happens to touch it.
 */
std::vector<WallPiece> splitWall(
  double hMin,
  double hMax,
  double zMin,
  double zMax,
  const std::vector<Opening>& openings);

/**
 * Resolves a list of flag names from the game config into a bit mask, so callers can say
 * "sky" and "light" rather than looking up the numbers a particular game happens to use.
 */
int resolveFlagNames(
  const mdl::FlagsConfig& config,
  const std::vector<std::string>& names,
  const std::string& parameterName);

/**
 * Turns generated point sets into brushes. Each point set becomes one brush via its
 * convex hull, and the count is capped so a mis-typed segment count cannot flood the map.
 */
std::vector<mdl::Brush> buildBrushes(
  const mdl::BrushBuilder& builder,
  const shapes::BrushSet& brushSets,
  const std::string& material,
  const std::string& what);

/** A BrushBuilder configured with the map's format, bounds and default face attributes.
 */
mdl::BrushBuilder makeBrushBuilder(const mdl::Map& map);

vm::bbox3d snapBounds(const mdl::Map& map, const vm::bbox3d& bounds);

/** Rejects boxes with zero extent, which would otherwise produce an invalid brush. */
void requireNonDegenerate(const vm::bbox3d& bounds, const std::string& parameterName);

/**
 * Adds brushes to the current layer or open group. Must be called inside a transaction;
 * returns an empty vector if the map refused them.
 */
std::vector<mdl::BrushNode*> addBrushes(
  mdl::Map& map, std::vector<mdl::Brush> brushes, bool select);

std::vector<mdl::Node*> toNodeVector(const std::vector<mdl::BrushNode*>& brushNodes);

/** What a carve did, so the caller can report it and spot a cut that hit nothing. */
struct CarveResult
{
  size_t brushesCarved = 0;
  size_t fragmentsProduced = 0;
  size_t brushesRemoved = 0;
};

/**
 * Cuts the shape of `cutter` out of every brush in the map that it overlaps, whatever
 * layer or group that brush belongs to.
 *
 * TrenchBroom's own CSG subtract works through the selection, and a closed group is
 * selected as one object rather than as its brushes - so a doorway cut against a room
 * that has been grouped silently carves nothing. Openings have to be cuttable after the
 * fact for rooms to be joinable at all, so this works on the geometry directly.
 *
 * Nodes in `exclude` are left alone, which is how the cutting brush itself, and the
 * corridor being connected, avoid carving themselves.
 */
CarveResult carveOut(
  mdl::Map& map, const mdl::Brush& cutter, const std::vector<const mdl::Node*>& exclude);

/**
 * Applies a UV policy to the brushes a builder has just created and left selected.
 *
 * Generated geometry gets the game's default UV attributes, which align the material to
 * the world. That is right for walls and floors, where it makes neighbouring brushes line
 * up for free, and wrong for anything whose size has nothing to do with the material's -
 * a 48 unit railing panel carrying a 128 pixel texture shows an arbitrary slice of it.
 * "fit" scales the material onto each face instead, which is what trim, panels and
 * railings want.
 */
void applyUvPolicy(mdl::Map& map, const std::string& policy);

/**
 * How a piece of new geometry meets something already in the map.
 *
 * Not every intersection is a mistake, and treating them alike is why a plain
 * "does it overlap" test is useless: brushes are *supposed* to meet. What distinguishes a
 * joint from a blunder is where along the new brush the overlap sits. A post embedded in
 * the floor it stands on, or a beam bearing into the wall that carries it, overlaps at its
 * end. A column that runs through the middle of a catwalk overlaps in its interior - it
 * passes through something, which is the thing that reads as nonsense.
 */
enum class CollisionKind
{
  /** Shares a face but no volume. This is how brushes are meant to meet. */
  Touching,
  /** Overlaps at one end of the new brush: bearing, embedding, a corner joint. */
  Joint,
  /** Overlaps in the middle of the new brush: it passes through something. */
  Penetration,
};

struct Collision
{
  /** Index of the offending brush in the candidate list. */
  size_t candidate = 0;
  mdl::BrushNode* existing = nullptr;
  CollisionKind kind = CollisionKind::Touching;
  vm::bbox3d overlap;
};

struct CollisionReport
{
  std::vector<Collision> collisions;
  size_t penetrations = 0;
  size_t joints = 0;

  /** The candidate indices that pass through existing geometry. */
  std::vector<size_t> penetratingCandidates() const;
};

/**
 * Classifies every candidate brush against the geometry already in the map.
 *
 * `jointTolerance` is how close to an end of the new brush an overlap may reach and still
 * count as a joint rather than a penetration; a wall thickness is the natural value.
 */
/**
 * The extents, along `axis`, of the physical brushes overlapping `volume`, merged into
 * runs from low to high.
 *
 * This is how a corridor finds the walls it has to pierce. Sampling points along the
 * centre line cannot do it, because a connection that has already been cut leaves nothing
 * solid on that line to find - so re-running the command would build a corridor the whole
 * way and bury it inside the rooms. Reading the brushes still sees the jambs and the
 * lintel beside the opening, so it gives the same answer whether the opening is there yet
 * or not.
 */
std::vector<std::pair<double, double>> obstructionRuns(
  mdl::Map& map, const vm::bbox3d& volume, size_t axis);

CollisionReport findCollisions(
  mdl::Map& map,
  const std::vector<mdl::Brush>& candidates,
  double jointTolerance = 16.0,
  const std::vector<const mdl::Node*>& exclude = {});

/**
 * Applies the caller's `collide` policy to freshly built geometry, before it is added.
 *
 * - `off` builds regardless.
 * - `warn` builds and reports what it ran into (the default: silent when clean, so it
 *   costs nothing until there is something to say).
 * - `skip` drops the pieces that pass through something. This is what you want for
 *   repeated independent elements - columns, posts, props - and what you do not want for
 *   a room shell, where dropping a wall leaves a hole.
 * - `refuse` fails the command and changes nothing.
 *
 * Returns the JSON to merge into the response, and edits `brushes` in place for `skip`.
 */
QJsonObject applyCollisionPolicy(
  McpContext& context,
  mdl::Map& map,
  std::vector<mdl::Brush>& brushes,
  const McpArgs& args,
  const std::string& what);

} // namespace tb::mcp
