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

#include "vm/bbox.h"
#include "vm/util.h"
#include "vm/vec.h"

#include <array>
#include <vector>

/**
 * Generators for the shapes buildings are actually made of.
 *
 * Everything here is pure geometry: each function returns one point set per brush, and
 * the caller turns those into brushes with BrushBuilder::createBrush, which takes the
 * convex hull. Every point set a generator returns is therefore convex by construction -
 * curved and concave forms are decomposed into wedges, trapezoid prisms and triangles.
 *
 * Nothing in here touches a Map, so it can be tested on its own.
 */
namespace tb::mcp::shapes
{

/** The corner points of one brush; the hull of these points is the brush. */
using BrushPoints = std::vector<vm::vec3d>;
using BrushSet = std::vector<BrushPoints>;

// --------------------------------------------------------------------------------------
// Polygon helpers
// --------------------------------------------------------------------------------------

/** True if the outline winds counter-clockwise (positive signed area). */
bool isCounterClockwise(const std::vector<vm::vec2d>& polygon);

/**
 * Splits a simple polygon into triangles by ear clipping, so a floor of any shape can be
 * built from convex brushes. Input may wind either way. Throws McpError if the outline
 * crosses itself.
 */
std::vector<std::array<vm::vec2d, 3>> triangulate(const std::vector<vm::vec2d>& polygon);

/**
 * The eight corners of a box running from `from` to `to`, `width` across and `height`
 * tall. Rails, beams and walls are rarely axis aligned, so they are built from these.
 */
BrushPoints orientedBox(
  const vm::vec3d& from, const vm::vec3d& to, double width, double height);

// --------------------------------------------------------------------------------------
// Outlines - the plan shapes a room or mass is built on
// --------------------------------------------------------------------------------------

/** The eight corners of an axis-aligned box - the simplest brush there is. */
BrushPoints boxPoints(const vm::bbox3d& box);

/** Points around an ellipse. `sides` of 8 gives an octagon, 4 a diamond. */
std::vector<vm::vec2d> ellipseOutline(
  const vm::vec2d& center, const vm::vec2d& radii, size_t sides, double rotationDegrees);

/** A regular polygon: 3 a triangle, 6 a hexagon, 8 an octagon, 32 effectively a circle.
 */
std::vector<vm::vec2d> regularPolygon(
  const vm::vec2d& center, double radius, size_t sides, double rotationDegrees);

/** An open arc, as a fan of points from `startDegrees` to `endDegrees`. */
std::vector<vm::vec2d> arcOutline(
  const vm::vec2d& center,
  const vm::vec2d& radii,
  double startDegrees,
  double endDegrees,
  size_t segments);

/**
 * An L-shaped outline inside `min`..`max`, with the notch cut out of one corner.
 * `corner` selects which: 0 = -x-y, 1 = +x-y, 2 = +x+y, 3 = -x+y.
 */
std::vector<vm::vec2d> lShape(
  const vm::vec2d& min, const vm::vec2d& max, const vm::vec2d& notch, size_t corner);

/** A T-shaped outline: a bar along +y with a stem hanging down the middle. */
std::vector<vm::vec2d> tShape(
  const vm::vec2d& min, const vm::vec2d& max, double barDepth, double stemWidth);

/** A U-shaped outline: a rectangle with a notch cut into the +y side. */
std::vector<vm::vec2d> uShape(
  const vm::vec2d& min, const vm::vec2d& max, double notchWidth, double notchDepth);

/** A plus/cross outline with arms of the given widths. */
std::vector<vm::vec2d> crossShape(
  const vm::vec2d& min, const vm::vec2d& max, double armWidthX, double armWidthY);

/** A trapezoid: full width at -y, narrowed to `topWidth` at +y. */
std::vector<vm::vec2d> trapezoid(
  const vm::vec2d& min, const vm::vec2d& max, double topWidth);

// --------------------------------------------------------------------------------------
// Extrusions
// --------------------------------------------------------------------------------------

/** A vertical prism over any simple outline, triangulated into convex brushes. */
BrushSet prism(const std::vector<vm::vec2d>& outline, double z0, double z1);

/** A wall following a polyline, `thickness` wide and centred on the path. */
BrushSet wallAlong(
  const std::vector<vm::vec3d>& path, double height, double thickness, bool closed);

/** A flat deck following a polyline, `width` wide and centred on the path. */
BrushSet deckAlong(const std::vector<vm::vec3d>& path, double width, double thickness);

/**
 * One length of pipe, as an n-sided prism swept from `from` to `to`.
 *
 * Built as the convex hull of two rings of points, so it follows any direction including
 * vertical drops - which is what a services run needs, since pipes turn corners and go up
 * walls. Six or eight sides reads as round at Quake scale.
 */
BrushPoints pipeSegment(
  const vm::vec3d& from, const vm::vec3d& to, double radius, size_t sides);

/** Posts, a top rail and optionally a mid rail along a polyline. */
BrushSet railingAlong(
  const std::vector<vm::vec3d>& path,
  double height,
  double postSpacing,
  double thickness,
  bool midRail,
  bool posts,
  bool closed);

// --------------------------------------------------------------------------------------
// Arches
// --------------------------------------------------------------------------------------

enum class ArchStyle
{
  /** A true semicircle; rise equals half the width. */
  Round,
  /** A shallow arc struck from below the springing line. */
  Segmental,
  /** Two arcs meeting at a point - the Gothic arch. */
  Pointed,
  /** Wider than a semicircle, pinched in at the springing. */
  Horseshoe,
  /** A half ellipse, so rise and width are independent. */
  Elliptical,
  /** Flat topped, as a jack arch or a plain rectangular opening. */
  Flat,
};

/**
 * The underside of an arch, left to right, in local coordinates: x runs from -width/2 to
 * +width/2 and z is measured up from the springing line.
 */
std::vector<vm::vec2d> archProfile(
  ArchStyle style, double width, double rise, size_t segments);

/**
 * The empty volume of an arched opening, as convex slabs. Subtract these from a wall, or
 * build them to see where the opening will land.
 *
 * `center` is the middle of the opening at floor level, `springing` how far up the arc
 * starts, and `depth` how far the opening reaches through the wall along `axis`.
 */
BrushSet archVoid(
  const vm::vec3d& center,
  double width,
  double rise,
  double springing,
  double depth,
  ArchStyle style,
  vm::axis::type axis,
  size_t segments);

/** The voussoirs of an arch ring, as a band `ringDepth` thick following the curve. */
BrushSet archRing(
  const vm::vec3d& center,
  double width,
  double rise,
  double springing,
  double depth,
  double ringDepth,
  ArchStyle style,
  vm::axis::type axis,
  size_t segments);

/**
 * A wall panel with an arched opening already missing from it, built as piers and
 * spandrels. Cleaner than subtracting, because no brush is cut.
 */
BrushSet wallWithArch(
  const vm::bbox3d& panel,
  double width,
  double rise,
  double springing,
  ArchStyle style,
  vm::axis::type axis,
  size_t segments);

// --------------------------------------------------------------------------------------
// Vaults and domes
// --------------------------------------------------------------------------------------

enum class VaultStyle
{
  /** A half cylinder running along one axis. */
  Barrel,
  /** Two barrel vaults crossing, leaving four arched openings. */
  Groin,
  /** A vault rising from all four walls to a point, like an inverted trough. */
  Cloister,
  /** A full hemisphere. */
  Dome,
  /** Half a dome, closing the end of an apse. */
  HalfDome,
};

/**
 * The solid that sits above a vaulted ceiling: the space between the curved underside and
 * the flat top of `bounds`. Build it as the ceiling of a room and the room reads as
 * vaulted.
 */
BrushSet vault(
  const vm::bbox3d& bounds,
  VaultStyle style,
  double thickness,
  vm::axis::type axis,
  size_t segments,
  size_t rings);

// --------------------------------------------------------------------------------------
// Roofs
// --------------------------------------------------------------------------------------

enum class RoofStyle
{
  /** Two slopes meeting at a ridge - a triangular prism. */
  Gable,
  /** Four slopes meeting at a ridge, with hipped ends. */
  Hip,
  /** A single slope. */
  Shed,
  /** Four slopes meeting at a point over a rectangular base. */
  Pyramid,
  /** A cone, or a pyramid with many sides. */
  Cone,
  /** A tall narrow cone or pyramid. */
  Spire,
  /** A steep lower slope and a shallow upper one. */
  Mansard,
  /** Repeating asymmetric bays, as over a factory floor. */
  Sawtooth,
};

/**
 * A roof as a solid mass sitting on top of `footprint`, rising `peakHeight` above it.
 * `overhang` extends the eaves past the walls.
 *
 * Roofs are solid because that is what an exterior roof wants to be; for a peaked or
 * curved ceiling over a room you stand in, use `vault`, which builds the solid above the
 * curve instead.
 */
BrushSet roof(
  const vm::bbox3d& footprint,
  RoofStyle style,
  double peakHeight,
  double overhang,
  size_t sides,
  size_t bays,
  vm::axis::type ridgeAxis);

// --------------------------------------------------------------------------------------
// Columns
// --------------------------------------------------------------------------------------

enum class ColumnStyle
{
  Round,
  Square,
  /** Round with a ring of grooves cut around it. */
  Fluted,
  /** Narrowing towards the top. */
  Tapered,
};

/** One column standing on `base`, optionally with a plinth and a capital. */
BrushSet column(
  const vm::vec3d& base,
  double height,
  double radius,
  ColumnStyle style,
  size_t sides,
  bool withBase,
  bool withCapital);

// --------------------------------------------------------------------------------------
// Solid masses
// --------------------------------------------------------------------------------------

/** A pyramid filling `bounds`: an n-sided base narrowing to a point at the top. */
BrushSet pyramid(const vm::bbox3d& bounds, size_t sides, double rotationDegrees);

/** A pyramid or cone with its point cut off; `topScale` of 0.5 halves the top. */
BrushSet frustum(
  const vm::bbox3d& bounds, double topScale, size_t sides, double rotationDegrees);

/** A ring, as a closed loop of trapezoid prisms. */
BrushSet torus(
  const vm::vec3d& center,
  double majorRadius,
  double minorRadius,
  size_t majorSegments,
  size_t minorSegments);

/** A wedge: a box with one face sloped down to an edge. */
BrushSet wedge(const vm::bbox3d& bounds, vm::axis::type axis, bool flip);

// --------------------------------------------------------------------------------------
// Circulation
// --------------------------------------------------------------------------------------

/** A helical stair winding around `center`. `turns` of 1 is a full revolution. */
BrushSet spiralStairs(
  const vm::vec3d& center,
  double innerRadius,
  double outerRadius,
  double height,
  size_t steps,
  double turns,
  bool clockwise,
  double stepThickness);

/** A sloped slab from one point to another. */
BrushSet ramp(const vm::vec3d& from, const vm::vec3d& to, double width, double thickness);

} // namespace tb::mcp::shapes
