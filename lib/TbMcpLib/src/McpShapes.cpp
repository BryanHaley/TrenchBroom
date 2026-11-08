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

#include "mcp/McpShapes.h"

#include "mcp/McpError.h"

#include "vm/scalar.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace tb::mcp::shapes
{
BrushPoints boxPoints(const vm::bbox3d& box)
{
  auto points = BrushPoints{};
  for (const auto x : {box.min.x(), box.max.x()})
  {
    for (const auto y : {box.min.y(), box.max.y()})
    {
      for (const auto z : {box.min.z(), box.max.z()})
      {
        points.push_back(vm::vec3d{x, y, z});
      }
    }
  }
  return points;
}

namespace
{

double signedArea(const std::vector<vm::vec2d>& polygon)
{
  auto area = 0.0;
  for (size_t i = 0u; i < polygon.size(); ++i)
  {
    const auto& a = polygon[i];
    const auto& b = polygon[(i + 1u) % polygon.size()];
    area += a.x() * b.y() - b.x() * a.y();
  }
  return area / 2.0;
}

double cross(const vm::vec2d& o, const vm::vec2d& a, const vm::vec2d& b)
{
  return (a.x() - o.x()) * (b.y() - o.y()) - (a.y() - o.y()) * (b.x() - o.x());
}

bool insideTriangle(
  const vm::vec2d& p, const vm::vec2d& a, const vm::vec2d& b, const vm::vec2d& c)
{
  const auto d1 = cross(a, b, p);
  const auto d2 = cross(b, c, p);
  const auto d3 = cross(c, a, p);
  return (d1 >= 0.0 && d2 >= 0.0 && d3 >= 0.0) || (d1 <= 0.0 && d2 <= 0.0 && d3 <= 0.0);
}

/** True if segments ab and cd cross at a point interior to both. */
bool segmentsCross(
  const vm::vec2d& a, const vm::vec2d& b, const vm::vec2d& c, const vm::vec2d& d)
{
  const auto d1 = cross(c, d, a);
  const auto d2 = cross(c, d, b);
  const auto d3 = cross(a, b, c);
  const auto d4 = cross(a, b, d);
  return ((d1 > 0.0) != (d2 > 0.0)) && ((d3 > 0.0) != (d4 > 0.0)) && d1 != 0.0
         && d2 != 0.0 && d3 != 0.0 && d4 != 0.0;
}

/**
 * Ear clipping happily produces nonsense for an outline whose edges cross, so the outline
 * is checked first. Silent nonsense here becomes brushes in the wrong place, which is
 * much harder to diagnose than a refusal.
 */
void requireSimplePolygon(const std::vector<vm::vec2d>& polygon)
{
  const auto n = polygon.size();
  for (size_t i = 0u; i < n; ++i)
  {
    if (vm::is_equal(polygon[i], polygon[(i + 1u) % n], 0.0001))
    {
      throwMcpError("outline: point {} is repeated; every corner must be distinct", i);
    }
  }

  for (size_t i = 0u; i < n; ++i)
  {
    for (size_t j = i + 1u; j < n; ++j)
    {
      // Skip edges that share a corner; they touch by definition.
      if ((i + 1u) % n == j || (j + 1u) % n == i)
      {
        continue;
      }
      if (segmentsCross(
            polygon[i], polygon[(i + 1u) % n], polygon[j], polygon[(j + 1u) % n]))
      {
        throwMcpError(
          "outline: edge {} crosses edge {}, so this is not a simple polygon", i, j);
      }
    }
  }
}

size_t requireSegments(const size_t segments, const size_t minimum, const char* what)
{
  if (segments < minimum)
  {
    throwMcpError("{}: expected at least {} segments, got {}", what, minimum, segments);
  }
  if (segments > 128u)
  {
    throwMcpError(
      "{}: {} segments would produce an unusable number of brushes; 128 is the limit",
      what,
      segments);
  }
  return segments;
}

/** Maps a horizontal axis to the two in-plane axes: (along, across). */
std::pair<size_t, size_t> planeAxes(const vm::axis::type axis)
{
  // `axis` names the direction the opening is cut through, so the opening spans the other
  // horizontal axis.
  return axis == vm::axis::x ? std::pair<size_t, size_t>{1u, 0u}
                             : std::pair<size_t, size_t>{0u, 1u};
}

vm::vec3d makeVec(
  const size_t alongAxis, const double along, const double across, const double z)
{
  return alongAxis == 0u ? vm::vec3d{along, across, z} : vm::vec3d{across, along, z};
}

} // namespace

// --------------------------------------------------------------------------------------
// Polygon helpers
// --------------------------------------------------------------------------------------

bool isCounterClockwise(const std::vector<vm::vec2d>& polygon)
{
  return signedArea(polygon) > 0.0;
}

std::vector<std::array<vm::vec2d, 3>> triangulate(const std::vector<vm::vec2d>& polygon)
{
  if (polygon.size() < 3u)
  {
    throwMcpError("outline: needs at least 3 points, got {}", polygon.size());
  }

  requireSimplePolygon(polygon);

  auto working = polygon;
  if (!isCounterClockwise(working))
  {
    std::reverse(working.begin(), working.end());
  }

  auto result = std::vector<std::array<vm::vec2d, 3>>{};
  auto guard = working.size() * working.size() + 8u;

  while (working.size() > 3u && guard-- > 0u)
  {
    auto clipped = false;
    for (size_t i = 0u; i < working.size(); ++i)
    {
      const auto& prev = working[(i + working.size() - 1u) % working.size()];
      const auto& cur = working[i];
      const auto& next = working[(i + 1u) % working.size()];

      if (cross(prev, cur, next) <= 0.0)
      {
        continue; // a reflex corner is never an ear
      }

      const auto containsOther = [&] {
        for (size_t j = 0u; j < working.size(); ++j)
        {
          const auto isCorner = j == i || j == (i + working.size() - 1u) % working.size()
                                || j == (i + 1u) % working.size();
          if (!isCorner && insideTriangle(working[j], prev, cur, next))
          {
            return true;
          }
        }
        return false;
      }();

      if (!containsOther)
      {
        result.push_back({prev, cur, next});
        working.erase(working.begin() + static_cast<ptrdiff_t>(i));
        clipped = true;
        break;
      }
    }

    if (!clipped)
    {
      throwMcpError(
        "outline: this is not a simple polygon - check for edges that cross each other "
        "or "
        "for repeated points ({} points could not be resolved)",
        working.size());
    }
  }

  result.push_back({working[0], working[1], working[2]});
  return result;
}

BrushPoints orientedBox(
  const vm::vec3d& from, const vm::vec3d& to, const double width, const double height)
{
  const auto along = to - from;
  const auto horizontal = vm::vec3d{along.x(), along.y(), 0};
  if (vm::is_zero(horizontal, vm::Cd::almost_zero()))
  {
    throw McpError{
      "a rail, beam or wall segment needs two points that differ horizontally"};
  }

  const auto side =
    vm::normalize(vm::cross(vm::normalize(horizontal), vm::vec3d{0, 0, 1}))
    * (width / 2.0);
  const auto up = vm::vec3d{0, 0, height};

  auto points = BrushPoints{};
  for (const auto& base : {from, to})
  {
    for (const auto& offset : {side, -side})
    {
      points.push_back(base + offset);
      points.push_back(base + offset + up);
    }
  }
  return points;
}

// --------------------------------------------------------------------------------------
// Outlines
// --------------------------------------------------------------------------------------

std::vector<vm::vec2d> ellipseOutline(
  const vm::vec2d& center,
  const vm::vec2d& radii,
  const size_t sides,
  const double rotationDegrees)
{
  requireSegments(sides, 3u, "sides");

  const auto rotation = vm::to_radians(rotationDegrees);
  auto result = std::vector<vm::vec2d>{};
  for (size_t i = 0u; i < sides; ++i)
  {
    const auto angle =
      rotation + 2.0 * vm::Cd::pi() * static_cast<double>(i) / static_cast<double>(sides);
    result.push_back(
      center + vm::vec2d{radii.x() * std::cos(angle), radii.y() * std::sin(angle)});
  }
  return result;
}

std::vector<vm::vec2d> regularPolygon(
  const vm::vec2d& center,
  const double radius,
  const size_t sides,
  const double rotationDegrees)
{
  return ellipseOutline(center, vm::vec2d{radius, radius}, sides, rotationDegrees);
}

std::vector<vm::vec2d> arcOutline(
  const vm::vec2d& center,
  const vm::vec2d& radii,
  const double startDegrees,
  const double endDegrees,
  const size_t segments)
{
  requireSegments(segments, 1u, "segments");

  auto result = std::vector<vm::vec2d>{};
  for (size_t i = 0u; i <= segments; ++i)
  {
    const auto t = static_cast<double>(i) / static_cast<double>(segments);
    const auto angle = vm::to_radians(startDegrees + t * (endDegrees - startDegrees));
    result.push_back(
      center + vm::vec2d{radii.x() * std::cos(angle), radii.y() * std::sin(angle)});
  }
  return result;
}

std::vector<vm::vec2d> lShape(
  const vm::vec2d& min, const vm::vec2d& max, const vm::vec2d& notch, const size_t corner)
{
  if (
    notch.x() <= 0.0 || notch.y() <= 0.0 || notch.x() >= max.x() - min.x()
    || notch.y() >= max.y() - min.y())
  {
    throw McpError{"notch: must be positive and smaller than the outline it is cut from"};
  }

  // Built for the -x-y corner, then mirrored into the requested one.
  auto points = std::vector<vm::vec2d>{
    {min.x() + notch.x(), min.y()},
    {max.x(), min.y()},
    {max.x(), max.y()},
    {min.x(), max.y()},
    {min.x(), min.y() + notch.y()},
    {min.x() + notch.x(), min.y() + notch.y()},
  };

  const auto flipX = corner == 1u || corner == 2u;
  const auto flipY = corner == 2u || corner == 3u;
  for (auto& p : points)
  {
    if (flipX)
    {
      p = vm::vec2d{min.x() + max.x() - p.x(), p.y()};
    }
    if (flipY)
    {
      p = vm::vec2d{p.x(), min.y() + max.y() - p.y()};
    }
  }
  if (flipX != flipY)
  {
    std::reverse(points.begin(), points.end());
  }
  return points;
}

std::vector<vm::vec2d> tShape(
  const vm::vec2d& min,
  const vm::vec2d& max,
  const double barDepth,
  const double stemWidth)
{
  const auto width = max.x() - min.x();
  const auto depth = max.y() - min.y();
  if (barDepth <= 0.0 || barDepth >= depth)
  {
    throw McpError{"bar_depth: must be positive and less than the outline's depth"};
  }
  if (stemWidth <= 0.0 || stemWidth >= width)
  {
    throw McpError{"stem_width: must be positive and less than the outline's width"};
  }

  const auto centerX = (min.x() + max.x()) / 2.0;
  const auto barBottom = max.y() - barDepth;
  return {
    {centerX - stemWidth / 2.0, min.y()},
    {centerX + stemWidth / 2.0, min.y()},
    {centerX + stemWidth / 2.0, barBottom},
    {max.x(), barBottom},
    {max.x(), max.y()},
    {min.x(), max.y()},
    {min.x(), barBottom},
    {centerX - stemWidth / 2.0, barBottom},
  };
}

std::vector<vm::vec2d> uShape(
  const vm::vec2d& min,
  const vm::vec2d& max,
  const double notchWidth,
  const double notchDepth)
{
  if (notchWidth <= 0.0 || notchWidth >= max.x() - min.x())
  {
    throw McpError{"notch_width: must be positive and less than the outline's width"};
  }
  if (notchDepth <= 0.0 || notchDepth >= max.y() - min.y())
  {
    throw McpError{"notch_depth: must be positive and less than the outline's depth"};
  }

  const auto centerX = (min.x() + max.x()) / 2.0;
  const auto notchBottom = max.y() - notchDepth;
  return {
    {min.x(), min.y()},
    {max.x(), min.y()},
    {max.x(), max.y()},
    {centerX + notchWidth / 2.0, max.y()},
    {centerX + notchWidth / 2.0, notchBottom},
    {centerX - notchWidth / 2.0, notchBottom},
    {centerX - notchWidth / 2.0, max.y()},
    {min.x(), max.y()},
  };
}

std::vector<vm::vec2d> crossShape(
  const vm::vec2d& min,
  const vm::vec2d& max,
  const double armWidthX,
  const double armWidthY)
{
  if (armWidthX <= 0.0 || armWidthX >= max.x() - min.x())
  {
    throw McpError{"arm_width_x: must be positive and less than the outline's width"};
  }
  if (armWidthY <= 0.0 || armWidthY >= max.y() - min.y())
  {
    throw McpError{"arm_width_y: must be positive and less than the outline's depth"};
  }

  const auto cx = (min.x() + max.x()) / 2.0;
  const auto cy = (min.y() + max.y()) / 2.0;
  const auto hx = armWidthX / 2.0;
  const auto hy = armWidthY / 2.0;
  return {
    {cx - hx, min.y()},
    {cx + hx, min.y()},
    {cx + hx, cy - hy},
    {max.x(), cy - hy},
    {max.x(), cy + hy},
    {cx + hx, cy + hy},
    {cx + hx, max.y()},
    {cx - hx, max.y()},
    {cx - hx, cy + hy},
    {min.x(), cy + hy},
    {min.x(), cy - hy},
    {cx - hx, cy - hy},
  };
}

std::vector<vm::vec2d> trapezoid(
  const vm::vec2d& min, const vm::vec2d& max, const double topWidth)
{
  if (topWidth <= 0.0)
  {
    throw McpError{"top_width: must be positive"};
  }
  const auto centerX = (min.x() + max.x()) / 2.0;
  return {
    {min.x(), min.y()},
    {max.x(), min.y()},
    {centerX + topWidth / 2.0, max.y()},
    {centerX - topWidth / 2.0, max.y()},
  };
}

// --------------------------------------------------------------------------------------
// Extrusions
// --------------------------------------------------------------------------------------

BrushSet prism(const std::vector<vm::vec2d>& outline, const double z0, const double z1)
{
  if (std::abs(z1 - z0) < 0.001)
  {
    throw McpError{"a prism needs a non-zero height"};
  }

  const auto low = std::min(z0, z1);
  const auto high = std::max(z0, z1);

  auto result = BrushSet{};
  for (const auto& triangle : triangulate(outline))
  {
    auto points = BrushPoints{};
    for (const auto& p : triangle)
    {
      points.push_back(vm::vec3d{p.x(), p.y(), low});
      points.push_back(vm::vec3d{p.x(), p.y(), high});
    }
    result.push_back(std::move(points));
  }
  return result;
}

BrushSet wallAlong(
  const std::vector<vm::vec3d>& path,
  const double height,
  const double thickness,
  const bool closed)
{
  if (path.size() < 2u)
  {
    throw McpError{"path: a wall needs at least two points"};
  }

  auto result = BrushSet{};
  const auto count = closed ? path.size() : path.size() - 1u;
  for (size_t i = 0u; i < count; ++i)
  {
    const auto& from = path[i];
    const auto& to = path[(i + 1u) % path.size()];

    // Segments are stretched by half the thickness at each end so that the corners of a
    // run always overlap rather than leaving a gap the map would leak through.
    const auto direction =
      vm::normalize(vm::vec3d{to.x() - from.x(), to.y() - from.y(), 0});
    const auto extend = direction * (thickness / 2.0);
    result.push_back(orientedBox(from - extend, to + extend, thickness, height));
  }
  return result;
}

BrushSet deckAlong(
  const std::vector<vm::vec3d>& path, const double width, const double thickness)
{
  if (path.size() < 2u)
  {
    throw McpError{"path: a deck needs at least two points"};
  }

  auto result = BrushSet{};
  for (size_t i = 0u; i + 1u < path.size(); ++i)
  {
    const auto direction = vm::normalize(
      vm::vec3d{path[i + 1u].x() - path[i].x(), path[i + 1u].y() - path[i].y(), 0});
    const auto extend = direction * (width / 2.0);
    const auto from = path[i] - (i == 0u ? vm::vec3d{0, 0, 0} : extend);
    const auto to = path[i + 1u] + (i + 2u == path.size() ? vm::vec3d{0, 0, 0} : extend);
    result.push_back(orientedBox(
      from - vm::vec3d{0, 0, thickness},
      to - vm::vec3d{0, 0, thickness},
      width,
      thickness));
  }
  return result;
}

BrushPoints pipeSegment(
  const vm::vec3d& from, const vm::vec3d& to, const double radius, const size_t sides)
{
  const auto along = to - from;
  if (vm::length(along) < 1e-6 || sides < 3u)
  {
    throw McpError{"a pipe segment needs two distinct points and at least three sides"};
  }
  const auto direction = vm::normalize(along);

  // Any vector not parallel to the run will do to start the cross-section frame; pick the
  // one that is furthest from parallel so a vertical drop is as well behaved as a
  // horizontal run.
  const auto reference =
    std::abs(direction.z()) > 0.9 ? vm::vec3d{1, 0, 0} : vm::vec3d{0, 0, 1};
  const auto u = vm::normalize(vm::cross(direction, reference));
  const auto v = vm::cross(direction, u);

  auto points = BrushPoints{};
  for (auto i = size_t{0}; i < sides; ++i)
  {
    const auto angle =
      2.0 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(sides);
    const auto offset = u * (std::cos(angle) * radius) + v * (std::sin(angle) * radius);
    points.push_back(from + offset);
    points.push_back(to + offset);
  }
  return points;
}

BrushSet railingAlong(
  const std::vector<vm::vec3d>& path,
  const double height,
  const double postSpacing,
  const double thickness,
  const bool midRail,
  const bool posts,
  const bool closed)
{
  if (path.size() < 2u)
  {
    throw McpError{"path: a railing needs at least two points"};
  }
  if (postSpacing <= 0.0)
  {
    throw McpError{"post_spacing: must be positive"};
  }

  auto result = BrushSet{};
  const auto segments = closed ? path.size() : path.size() - 1u;

  for (size_t i = 0u; i < segments; ++i)
  {
    const auto& from = path[i];
    const auto& to = path[(i + 1u) % path.size()];

    const auto top = vm::vec3d{0, 0, height - thickness};
    result.push_back(orientedBox(from + top, to + top, thickness, thickness));
    if (midRail)
    {
      const auto mid = vm::vec3d{0, 0, (height - thickness) / 2.0};
      result.push_back(orientedBox(from + mid, to + mid, thickness, thickness));
    }

    if (posts)
    {
      const auto span = vm::length(vm::vec3d{to.x() - from.x(), to.y() - from.y(), 0});
      const auto count =
        std::max<size_t>(1u, static_cast<size_t>(std::round(span / postSpacing)));
      const auto last = (closed || i + 1u < segments) ? count : count + 1u;
      for (size_t p = 0u; p < last; ++p)
      {
        const auto t = static_cast<double>(p) / static_cast<double>(count);
        const auto at = from + (to - from) * t;
        const auto direction =
          vm::normalize(vm::vec3d{to.x() - from.x(), to.y() - from.y(), 0});
        const auto post = thickness * 1.5;
        result.push_back(orientedBox(
          at - direction * (post / 2.0), at + direction * (post / 2.0), post, height));
      }
    }
  }
  return result;
}

// --------------------------------------------------------------------------------------
// Arches
// --------------------------------------------------------------------------------------

std::vector<vm::vec2d> archProfile(
  const ArchStyle style, const double width, const double rise, const size_t segments)
{
  if (width <= 0.0)
  {
    throw McpError{"width: an arch needs a positive width"};
  }

  const auto half = width / 2.0;

  if (style == ArchStyle::Flat)
  {
    return {{-half, rise}, {half, rise}};
  }

  requireSegments(segments, 2u, "segments");
  auto result = std::vector<vm::vec2d>{};

  const auto sample = [&](
                        const double centerZ,
                        const double rx,
                        const double rz,
                        const double fromDegrees,
                        const double toDegrees) {
    for (size_t i = 0u; i <= segments; ++i)
    {
      const auto t = static_cast<double>(i) / static_cast<double>(segments);
      const auto angle = vm::to_radians(fromDegrees + t * (toDegrees - fromDegrees));
      result.push_back(vm::vec2d{rx * std::cos(angle), centerZ + rz * std::sin(angle)});
    }
  };

  switch (style)
  {
  case ArchStyle::Round:
    // A true semicircle ignores the requested rise; that is what makes it round.
    sample(0.0, half, half, 180.0, 0.0);
    break;

  case ArchStyle::Elliptical:
    if (rise <= 0.0)
    {
      throw McpError{"rise: an elliptical arch needs a positive rise"};
    }
    sample(0.0, half, rise, 180.0, 0.0);
    break;

  case ArchStyle::Segmental: {
    if (rise <= 0.0 || rise >= half)
    {
      throwMcpError(
        "rise: a segmental arch is shallower than a semicircle, so rise must be between "
        "0 "
        "and {} for a {} unit opening",
        half,
        width);
    }
    // The arc is struck from a centre below the springing line.
    const auto radius = (rise * rise + half * half) / (2.0 * rise);
    const auto centerZ = rise - radius;
    const auto sweep = vm::to_degrees(std::asin(half / radius));
    sample(centerZ, radius, radius, 90.0 + sweep, 90.0 - sweep);
    break;
  }

  case ArchStyle::Pointed: {
    if (rise <= half)
    {
      throwMcpError(
        "rise: a pointed arch rises higher than a semicircle, so rise must be more than "
        "{} "
        "for a {} unit opening",
        half,
        width);
    }
    // Two arcs, each struck from a centre on the springing line on the far side of the
    // opening, meeting at the apex.
    const auto offset = (rise * rise - half * half) / width;
    const auto radius = offset + half;
    const auto apexAngle = vm::to_degrees(std::atan2(rise, -offset));

    for (size_t i = 0u; i <= segments; ++i)
    {
      const auto t = static_cast<double>(i) / static_cast<double>(segments);
      const auto angle = vm::to_radians(180.0 + t * (apexAngle - 180.0));
      result.push_back(
        vm::vec2d{offset + radius * std::cos(angle), radius * std::sin(angle)});
    }
    for (size_t i = 1u; i <= segments; ++i)
    {
      const auto t = static_cast<double>(segments - i) / static_cast<double>(segments);
      const auto angle = vm::to_radians(180.0 + t * (apexAngle - 180.0));
      result.push_back(
        vm::vec2d{-(offset + radius * std::cos(angle)), radius * std::sin(angle)});
    }
    break;
  }

  case ArchStyle::Horseshoe: {
    // Wider than a semicircle: the centre sits above the springing so the arc pinches in
    // again below its widest point.
    const auto radius = std::max(rise > 0.0 ? rise * 0.64 : half * 1.2, half * 1.05);
    const auto centerZ = std::sqrt(radius * radius - half * half);
    const auto phi = vm::to_degrees(std::atan2(centerZ, half));
    sample(centerZ, radius, radius, 180.0 + phi, -phi);
    break;
  }

  case ArchStyle::Flat:
    break;
  }

  return result;
}

BrushSet archVoid(
  const vm::vec3d& center,
  const double width,
  const double rise,
  const double springing,
  const double depth,
  const ArchStyle style,
  const vm::axis::type axis,
  const size_t segments)
{
  const auto [along, across] = planeAxes(axis);
  const auto profile = archProfile(style, width, rise, segments);
  const auto centerAlong = along == 0u ? center.x() : center.y();
  const auto centerAcross = along == 0u ? center.y() : center.x();

  auto result = BrushSet{};
  for (size_t i = 0u; i + 1u < profile.size(); ++i)
  {
    const auto a = profile[i];
    const auto b = profile[i + 1u];
    if (std::abs(b.x() - a.x()) < 0.001)
    {
      continue;
    }

    auto points = BrushPoints{};
    for (const auto& [x, z] : {std::pair{a.x(), a.y()}, std::pair{b.x(), b.y()}})
    {
      for (const auto side : {-depth / 2.0, depth / 2.0})
      {
        points.push_back(
          makeVec(along, centerAlong + x, centerAcross + side, center.z()));
        points.push_back(makeVec(
          along, centerAlong + x, centerAcross + side, center.z() + springing + z));
      }
    }
    result.push_back(std::move(points));
  }
  return result;
}

BrushSet archRing(
  const vm::vec3d& center,
  const double width,
  const double rise,
  const double springing,
  const double depth,
  const double ringDepth,
  const ArchStyle style,
  const vm::axis::type axis,
  const size_t segments)
{
  if (ringDepth <= 0.0)
  {
    throw McpError{"ring_depth: the band of an arch ring needs a positive depth"};
  }

  const auto [along, across] = planeAxes(axis);
  const auto profile = archProfile(style, width, rise, segments);
  const auto centerAlong = along == 0u ? center.x() : center.y();
  const auto centerAcross = along == 0u ? center.y() : center.x();

  // Outward normals are averaged at each vertex so neighbouring voussoirs share their
  // outer corners and the ring reads as one continuous band.
  auto normals = std::vector<vm::vec2d>(profile.size(), vm::vec2d{0, 0});
  for (size_t i = 0u; i + 1u < profile.size(); ++i)
  {
    const auto edge = profile[i + 1u] - profile[i];
    const auto normal = vm::normalize(vm::vec2d{-edge.y(), edge.x()});
    normals[i] = normals[i] + normal;
    normals[i + 1u] = normals[i + 1u] + normal;
  }
  for (auto& normal : normals)
  {
    normal = vm::is_zero(normal, vm::Cd::almost_zero()) ? vm::vec2d{0, 1}
                                                        : vm::normalize(normal);
  }

  auto result = BrushSet{};
  for (size_t i = 0u; i + 1u < profile.size(); ++i)
  {
    const auto inner = std::array{profile[i], profile[i + 1u]};
    const auto outer = std::array{
      profile[i] + normals[i] * ringDepth, profile[i + 1u] + normals[i + 1u] * ringDepth};

    auto points = BrushPoints{};
    for (const auto& p : {inner[0], inner[1], outer[0], outer[1]})
    {
      for (const auto side : {-depth / 2.0, depth / 2.0})
      {
        points.push_back(makeVec(
          along,
          centerAlong + p.x(),
          centerAcross + side,
          center.z() + springing + p.y()));
      }
    }
    result.push_back(std::move(points));
  }
  return result;
}

BrushSet wallWithArch(
  const vm::bbox3d& panel,
  const double width,
  const double rise,
  const double springing,
  const ArchStyle style,
  const vm::axis::type axis,
  const size_t segments)
{
  const auto [along, across] = planeAxes(axis);
  const auto minAlong = along == 0u ? panel.min.x() : panel.min.y();
  const auto maxAlong = along == 0u ? panel.max.x() : panel.max.y();
  const auto minAcross = along == 0u ? panel.min.y() : panel.min.x();
  const auto maxAcross = along == 0u ? panel.max.y() : panel.max.x();
  const auto centerAlong = (minAlong + maxAlong) / 2.0;

  if (width >= maxAlong - minAlong)
  {
    throwMcpError(
      "width: a {} unit opening does not fit in a {} unit wall panel",
      width,
      maxAlong - minAlong);
  }

  const auto profile = archProfile(style, width, rise, segments);
  const auto box = [&](
                     const double a0, const double a1, const double z0, const double z1) {
    auto points = BrushPoints{};
    for (const auto a : {a0, a1})
    {
      for (const auto b : {minAcross, maxAcross})
      {
        points.push_back(makeVec(along, a, b, z0));
        points.push_back(makeVec(along, a, b, z1));
      }
    }
    return points;
  };

  auto result = BrushSet{};
  result.push_back(
    box(minAlong, centerAlong - width / 2.0, panel.min.z(), panel.max.z()));
  result.push_back(
    box(centerAlong + width / 2.0, maxAlong, panel.min.z(), panel.max.z()));

  // The spandrel: everything between the curve and the top of the panel.
  for (size_t i = 0u; i + 1u < profile.size(); ++i)
  {
    const auto a = profile[i];
    const auto b = profile[i + 1u];
    if (std::abs(b.x() - a.x()) < 0.001)
    {
      continue;
    }

    const auto topA = panel.min.z() + springing + a.y();
    const auto topB = panel.min.z() + springing + b.y();
    if (topA >= panel.max.z() && topB >= panel.max.z())
    {
      continue;
    }

    auto points = BrushPoints{};
    for (const auto& [x, z] : {std::pair{a.x(), topA}, std::pair{b.x(), topB}})
    {
      for (const auto side : {minAcross, maxAcross})
      {
        points.push_back(
          makeVec(along, centerAlong + x, side, std::min(z, panel.max.z())));
        points.push_back(makeVec(along, centerAlong + x, side, panel.max.z()));
      }
    }
    result.push_back(std::move(points));
  }
  return result;
}

// --------------------------------------------------------------------------------------
// Vaults and domes
// --------------------------------------------------------------------------------------

namespace
{

/** Height of an elliptical vault curve at `offset` from the crown. */
double vaultHeight(const double offset, const double halfSpan, const double rise)
{
  if (halfSpan <= 0.0)
  {
    return 0.0;
  }
  const auto k = std::abs(offset) / halfSpan;
  return k >= 1.0 ? 0.0 : rise * std::sqrt(1.0 - k * k);
}


BrushSet barrelVault(
  const vm::bbox3d& bounds,
  const double thickness,
  const vm::axis::type axis,
  const size_t segments)
{
  // `axis` is the direction the barrel runs, so the curve spans the other horizontal
  // axis.
  const auto acrossX = axis != vm::axis::x;
  const auto acrossMin = acrossX ? bounds.min.x() : bounds.min.y();
  const auto acrossMax = acrossX ? bounds.max.x() : bounds.max.y();
  const auto halfSpan = (acrossMax - acrossMin) / 2.0;
  const auto center = (acrossMin + acrossMax) / 2.0;
  const auto rise = bounds.size().z();
  const auto top = bounds.max.z() + thickness;

  auto result = BrushSet{};
  for (size_t i = 0u; i < segments; ++i)
  {
    const auto a =
      acrossMin
      + (acrossMax - acrossMin) * static_cast<double>(i) / static_cast<double>(segments);
    const auto b = acrossMin
                   + (acrossMax - acrossMin) * static_cast<double>(i + 1u)
                       / static_cast<double>(segments);

    // The slab starts at the highest point the curve reaches inside this strip, so it can
    // never poke down through the ceiling.
    const auto bottom =
      bounds.min.z()
      + std::max(
        vaultHeight(a - center, halfSpan, rise), vaultHeight(b - center, halfSpan, rise));
    if (bottom >= top - 0.001)
    {
      continue;
    }

    const auto slab =
      acrossX
        ? vm::
            bbox3d{vm::vec3d{a, bounds.min.y(), bottom}, vm::vec3d{b, bounds.max.y(), top}}
        : vm::bbox3d{
            vm::vec3d{bounds.min.x(), a, bottom}, vm::vec3d{bounds.max.x(), b, top}};
    result.push_back(boxPoints(slab));
  }
  return result;
}

BrushSet gridVault(
  const vm::bbox3d& bounds,
  const double thickness,
  const size_t segments,
  const bool groin)
{
  // A groin vault is two barrels crossing, so its void is the union of the two and the
  // ceiling follows whichever is higher; a cloister vault is their intersection, and
  // follows whichever is lower.
  const auto size = bounds.size();
  const auto rise = size.z();
  const auto top = bounds.max.z() + thickness;

  auto result = BrushSet{};
  for (size_t i = 0u; i < segments; ++i)
  {
    for (size_t j = 0u; j < segments; ++j)
    {
      const auto x0 = bounds.min.x()
                      + size.x() * static_cast<double>(i) / static_cast<double>(segments);
      const auto x1 =
        bounds.min.x()
        + size.x() * static_cast<double>(i + 1u) / static_cast<double>(segments);
      const auto y0 = bounds.min.y()
                      + size.y() * static_cast<double>(j) / static_cast<double>(segments);
      const auto y1 =
        bounds.min.y()
        + size.y() * static_cast<double>(j + 1u) / static_cast<double>(segments);

      auto bottom = 0.0;
      for (const auto x : {x0, x1})
      {
        for (const auto y : {y0, y1})
        {
          const auto hx = vaultHeight(y - bounds.center().y(), size.y() / 2.0, rise);
          const auto hy = vaultHeight(x - bounds.center().x(), size.x() / 2.0, rise);
          bottom = std::max(bottom, groin ? std::max(hx, hy) : std::min(hx, hy));
        }
      }

      const auto z = bounds.min.z() + bottom;
      if (z >= top - 0.001)
      {
        continue;
      }
      result.push_back(
        boxPoints(vm::bbox3d{vm::vec3d{x0, y0, z}, vm::vec3d{x1, y1, top}}));
    }
  }
  return result;
}

BrushSet domeVault(
  const vm::bbox3d& bounds,
  const double thickness,
  const size_t segments,
  const size_t rings,
  const bool half)
{
  const auto center = bounds.center();
  const auto radii = vm::vec2d{bounds.size().x() / 2.0, bounds.size().y() / 2.0};
  const auto height = bounds.size().z();
  const auto sweep = half ? 180.0 : 360.0;

  auto result = BrushSet{};
  for (size_t ring = 0u; ring < rings; ++ring)
  {
    const auto z0 =
      bounds.min.z() + height * static_cast<double>(ring) / static_cast<double>(rings);
    const auto z1 =
      bounds.min.z()
      + height * static_cast<double>(ring + 1u) / static_cast<double>(rings);

    // The void is widest at the bottom of the band, so that is where the solid starts.
    const auto k = (z0 - bounds.min.z()) / height;
    const auto factor = k >= 1.0 ? 0.0 : std::sqrt(std::max(0.0, 1.0 - k * k));

    // At the springing the dome touches the wall, so that course has no solid in it at
    // all; building it anyway would produce brushes of zero width.
    if (factor >= 1.0 - 1e-6)
    {
      continue;
    }

    for (size_t i = 0u; i < segments; ++i)
    {
      const auto a0 =
        vm::to_radians(sweep * static_cast<double>(i) / static_cast<double>(segments));
      const auto a1 = vm::to_radians(
        sweep * static_cast<double>(i + 1u) / static_cast<double>(segments));

      auto points = BrushPoints{};
      for (const auto angle : {a0, a1})
      {
        for (const auto scale : {factor, 1.0})
        {
          const auto p = vm::vec2d{
            center.x() + radii.x() * scale * std::cos(angle),
            center.y() + radii.y() * scale * std::sin(angle)};
          points.push_back(vm::vec3d{p.x(), p.y(), z0});
          points.push_back(vm::vec3d{p.x(), p.y(), z1});
        }
      }
      result.push_back(std::move(points));
    }
  }

  if (thickness > 0.0)
  {
    const auto cap =
      ellipseOutline(vm::vec2d{center.x(), center.y()}, radii, segments, 0.0);
    for (auto& brush : prism(cap, bounds.max.z(), bounds.max.z() + thickness))
    {
      result.push_back(std::move(brush));
    }
  }
  return result;
}

} // namespace

BrushSet vault(
  const vm::bbox3d& bounds,
  const VaultStyle style,
  const double thickness,
  const vm::axis::type axis,
  const size_t segments,
  const size_t rings)
{
  requireSegments(segments, 2u, "segments");
  if (bounds.is_empty() || bounds.size().z() <= 0.0)
  {
    throw McpError{"bounds: a vault needs a box with height"};
  }

  switch (style)
  {
  case VaultStyle::Barrel:
    return barrelVault(bounds, thickness, axis, segments);
  case VaultStyle::Groin:
    return gridVault(bounds, thickness, segments, true);
  case VaultStyle::Cloister:
    return gridVault(bounds, thickness, segments, false);
  case VaultStyle::Dome:
    return domeVault(
      bounds, thickness, segments, requireSegments(rings, 2u, "rings"), false);
  case VaultStyle::HalfDome:
    return domeVault(
      bounds, thickness, segments, requireSegments(rings, 2u, "rings"), true);
  }
  return {};
}

// --------------------------------------------------------------------------------------
// Solid masses
// --------------------------------------------------------------------------------------

BrushSet pyramid(
  const vm::bbox3d& bounds, const size_t sides, const double rotationDegrees)
{
  return frustum(bounds, 0.0, sides, rotationDegrees);
}

BrushSet frustum(
  const vm::bbox3d& bounds,
  const double topScale,
  const size_t sides,
  const double rotationDegrees)
{
  if (topScale < 0.0 || topScale > 1.0)
  {
    throw McpError{"top_scale: expected a fraction between 0 (a point) and 1 (no taper)"};
  }

  const auto center = bounds.center();
  const auto radii = vm::vec2d{bounds.size().x() / 2.0, bounds.size().y() / 2.0};
  const auto plan = vm::vec2d{center.x(), center.y()};

  // Four sides gives a square pyramid, many sides a cone; both are convex, so either way
  // this is a single brush.
  const auto base = sides == 4u
                      ? std::vector<vm::vec2d>{{bounds.min.x(), bounds.min.y()},
                                               {bounds.max.x(), bounds.min.y()},
                                               {bounds.max.x(), bounds.max.y()},
                                               {bounds.min.x(), bounds.max.y()}}
                      : ellipseOutline(plan, radii, requireSegments(sides, 3u, "sides"), rotationDegrees);

  auto points = BrushPoints{};
  for (const auto& p : base)
  {
    points.push_back(vm::vec3d{p.x(), p.y(), bounds.min.z()});
  }
  if (topScale <= 0.001)
  {
    points.push_back(vm::vec3d{center.x(), center.y(), bounds.max.z()});
  }
  else
  {
    for (const auto& p : base)
    {
      points.push_back(vm::vec3d{
        center.x() + (p.x() - center.x()) * topScale,
        center.y() + (p.y() - center.y()) * topScale,
        bounds.max.z()});
    }
  }
  return {std::move(points)};
}

BrushSet torus(
  const vm::vec3d& center,
  const double majorRadius,
  const double minorRadius,
  const size_t majorSegments,
  const size_t minorSegments)
{
  requireSegments(majorSegments, 3u, "segments");
  requireSegments(minorSegments, 3u, "tube_sides");
  if (minorRadius <= 0.0 || majorRadius <= minorRadius)
  {
    throw McpError{"radius: a ring needs a tube thinner than the ring itself"};
  }

  const auto ring = [&](const double angle) {
    const auto radial = vm::vec3d{std::cos(angle), std::sin(angle), 0};
    const auto hub = center + radial * majorRadius;
    auto section = std::vector<vm::vec3d>{};
    for (size_t j = 0u; j < minorSegments; ++j)
    {
      const auto phi =
        2.0 * vm::Cd::pi() * static_cast<double>(j) / static_cast<double>(minorSegments);
      section.push_back(
        hub + radial * (minorRadius * std::cos(phi))
        + vm::vec3d{0, 0, minorRadius * std::sin(phi)});
    }
    return section;
  };

  auto result = BrushSet{};
  for (size_t i = 0u; i < majorSegments; ++i)
  {
    const auto a0 =
      2.0 * vm::Cd::pi() * static_cast<double>(i) / static_cast<double>(majorSegments);
    const auto a1 = 2.0 * vm::Cd::pi() * static_cast<double>(i + 1u)
                    / static_cast<double>(majorSegments);

    auto points = ring(a0);
    for (auto& p : ring(a1))
    {
      points.push_back(p);
    }
    result.push_back(std::move(points));
  }
  return result;
}

BrushSet wedge(const vm::bbox3d& bounds, const vm::axis::type axis, const bool flip)
{
  const auto useX = axis == vm::axis::x;
  const auto high = flip ? (useX ? bounds.min.x() : bounds.min.y())
                         : (useX ? bounds.max.x() : bounds.max.y());

  auto points = BrushPoints{};
  for (const auto x : {bounds.min.x(), bounds.max.x()})
  {
    for (const auto y : {bounds.min.y(), bounds.max.y()})
    {
      points.push_back(vm::vec3d{x, y, bounds.min.z()});
      if (std::abs((useX ? x : y) - high) < 0.001)
      {
        points.push_back(vm::vec3d{x, y, bounds.max.z()});
      }
    }
  }
  return {std::move(points)};
}

// --------------------------------------------------------------------------------------
// Roofs
// --------------------------------------------------------------------------------------

BrushSet roof(
  const vm::bbox3d& footprint,
  const RoofStyle style,
  const double peakHeight,
  const double overhang,
  const size_t sides,
  const size_t bays,
  const vm::axis::type ridgeAxis)
{
  if (peakHeight <= 0.0)
  {
    throw McpError{"peak_height: a roof needs to rise above the walls it sits on"};
  }

  const auto base = vm::bbox3d{
    footprint.min - vm::vec3d{overhang, overhang, 0},
    footprint.max + vm::vec3d{overhang, overhang, 0}};
  const auto eaves = base.max.z();
  const auto apex = eaves + peakHeight;
  const auto center = base.center();
  const auto ridgeAlongX = ridgeAxis == vm::axis::x;

  const auto corners = [&](const double z) {
    return std::vector<vm::vec3d>{
      {base.min.x(), base.min.y(), z},
      {base.max.x(), base.min.y(), z},
      {base.max.x(), base.max.y(), z},
      {base.min.x(), base.max.y(), z}};
  };

  switch (style)
  {
  case RoofStyle::Gable: {
    // Two slopes meeting at a ridge: the convex hull of the eaves and the ridge line.
    auto points = corners(eaves);
    if (ridgeAlongX)
    {
      points.push_back(vm::vec3d{base.min.x(), center.y(), apex});
      points.push_back(vm::vec3d{base.max.x(), center.y(), apex});
    }
    else
    {
      points.push_back(vm::vec3d{center.x(), base.min.y(), apex});
      points.push_back(vm::vec3d{center.x(), base.max.y(), apex});
    }
    return {std::move(points)};
  }

  case RoofStyle::Hip: {
    // As a gable, but the ridge stops short of the ends so they slope too.
    auto points = corners(eaves);
    const auto inset = (ridgeAlongX ? base.size().x() : base.size().y()) / 4.0;
    if (ridgeAlongX)
    {
      points.push_back(vm::vec3d{base.min.x() + inset, center.y(), apex});
      points.push_back(vm::vec3d{base.max.x() - inset, center.y(), apex});
    }
    else
    {
      points.push_back(vm::vec3d{center.x(), base.min.y() + inset, apex});
      points.push_back(vm::vec3d{center.x(), base.max.y() - inset, apex});
    }
    return {std::move(points)};
  }

  case RoofStyle::Shed:
    return wedge(
      vm::bbox3d{base.min, vm::vec3d{base.max.x(), base.max.y(), apex}},
      ridgeAlongX ? vm::axis::y : vm::axis::x,
      false);

  case RoofStyle::Pyramid:
    return pyramid(
      vm::bbox3d{
        vm::vec3d{base.min.x(), base.min.y(), eaves},
        vm::vec3d{base.max.x(), base.max.y(), apex}},
      4u,
      0.0);

  case RoofStyle::Cone:
    return pyramid(
      vm::bbox3d{
        vm::vec3d{base.min.x(), base.min.y(), eaves},
        vm::vec3d{base.max.x(), base.max.y(), apex}},
      requireSegments(sides, 3u, "sides"),
      0.0);

  case RoofStyle::Spire: {
    // A short drum with a tall taper on it, which is what reads as a steeple.
    const auto drumTop = eaves + peakHeight * 0.15;
    auto result = frustum(
      vm::bbox3d{
        vm::vec3d{base.min.x(), base.min.y(), eaves},
        vm::vec3d{base.max.x(), base.max.y(), drumTop}},
      1.0,
      requireSegments(sides, 3u, "sides"),
      0.0);
    const auto inset = vm::vec3d{base.size().x() * 0.1, base.size().y() * 0.1, 0};
    for (auto& brush : pyramid(
           vm::bbox3d{
             vm::vec3d{base.min.x() + inset.x(), base.min.y() + inset.y(), drumTop},
             vm::vec3d{base.max.x() - inset.x(), base.max.y() - inset.y(), apex}},
           sides,
           0.0))
    {
      result.push_back(std::move(brush));
    }
    return result;
  }

  case RoofStyle::Mansard: {
    const auto breakZ = eaves + peakHeight * 0.6;
    auto result = frustum(
      vm::bbox3d{
        vm::vec3d{base.min.x(), base.min.y(), eaves},
        vm::vec3d{base.max.x(), base.max.y(), breakZ}},
      0.65,
      4u,
      0.0);
    const auto shrink = vm::vec3d{base.size().x() * 0.175, base.size().y() * 0.175, 0};
    for (auto& brush : frustum(
           vm::bbox3d{
             vm::vec3d{base.min.x() + shrink.x(), base.min.y() + shrink.y(), breakZ},
             vm::vec3d{base.max.x() - shrink.x(), base.max.y() - shrink.y(), apex}},
           0.2,
           4u,
           0.0))
    {
      result.push_back(std::move(brush));
    }
    return result;
  }

  case RoofStyle::Sawtooth: {
    // Repeating asymmetric bays, the profile of a factory roof with north lights.
    const auto count = requireSegments(bays, 1u, "bays");
    const auto span = ridgeAlongX ? base.size().y() : base.size().x();
    auto result = BrushSet{};
    for (size_t i = 0u; i < count; ++i)
    {
      const auto a = static_cast<double>(i) * span / static_cast<double>(count);
      const auto b = static_cast<double>(i + 1u) * span / static_cast<double>(count);
      const auto bay = ridgeAlongX
                         ? vm::bbox3d{vm::vec3d{base.min.x(), base.min.y() + a, eaves},
                                      vm::vec3d{base.max.x(), base.min.y() + b, apex}}
                         : vm::bbox3d{vm::vec3d{base.min.x() + a, base.min.y(), eaves},
                                      vm::vec3d{base.min.x() + b, base.max.y(), apex}};
      for (auto& brush : wedge(bay, ridgeAlongX ? vm::axis::y : vm::axis::x, false))
      {
        result.push_back(std::move(brush));
      }
    }
    return result;
  }
  }
  return {};
}

// --------------------------------------------------------------------------------------
// Columns
// --------------------------------------------------------------------------------------

BrushSet column(
  const vm::vec3d& base,
  const double height,
  const double radius,
  const ColumnStyle style,
  const size_t sides,
  const bool withBase,
  const bool withCapital)
{
  if (height <= 0.0 || radius <= 0.0)
  {
    throw McpError{"a column needs a positive height and radius"};
  }

  const auto trimHeight =
    withBase || withCapital ? std::min(radius * 0.6, height / 6.0) : 0.0;
  const auto shaftBottom = base.z() + (withBase ? trimHeight : 0.0);
  const auto shaftTop = base.z() + height - (withCapital ? trimHeight : 0.0);
  if (shaftTop <= shaftBottom)
  {
    throw McpError{"height: too short to fit a base and capital as well as a shaft"};
  }

  const auto plan = vm::vec2d{base.x(), base.y()};
  auto result = BrushSet{};

  switch (style)
  {
  case ColumnStyle::Square: {
    result.push_back(boxPoints(vm::bbox3d{
      vm::vec3d{base.x() - radius, base.y() - radius, shaftBottom},
      vm::vec3d{base.x() + radius, base.y() + radius, shaftTop}}));
    break;
  }

  case ColumnStyle::Tapered: {
    for (auto& brush : frustum(
           vm::bbox3d{
             vm::vec3d{base.x() - radius, base.y() - radius, shaftBottom},
             vm::vec3d{base.x() + radius, base.y() + radius, shaftTop}},
           0.78,
           requireSegments(sides, 3u, "sides"),
           0.0))
    {
      result.push_back(std::move(brush));
    }
    break;
  }

  case ColumnStyle::Fluted: {
    // Alternating radii read as flutes without cutting grooves into a solid.
    const auto count = requireSegments(sides, 3u, "sides");
    auto outline = std::vector<vm::vec2d>{};
    for (size_t i = 0u; i < count * 2u; ++i)
    {
      const auto angle =
        vm::Cd::pi() * static_cast<double>(i) / static_cast<double>(count);
      const auto r = i % 2u == 0u ? radius : radius * 0.86;
      outline.push_back(plan + vm::vec2d{r * std::cos(angle), r * std::sin(angle)});
    }
    for (auto& brush : prism(outline, shaftBottom, shaftTop))
    {
      result.push_back(std::move(brush));
    }
    break;
  }

  case ColumnStyle::Round: {
    auto points = BrushPoints{};
    for (const auto& p : ellipseOutline(
           plan, vm::vec2d{radius, radius}, requireSegments(sides, 3u, "sides"), 0.0))
    {
      points.push_back(vm::vec3d{p.x(), p.y(), shaftBottom});
      points.push_back(vm::vec3d{p.x(), p.y(), shaftTop});
    }
    result.push_back(std::move(points));
    break;
  }
  }

  const auto trim = radius * 1.28;
  if (withBase)
  {
    result.push_back(boxPoints(vm::bbox3d{
      vm::vec3d{base.x() - trim, base.y() - trim, base.z()},
      vm::vec3d{base.x() + trim, base.y() + trim, shaftBottom}}));
  }
  if (withCapital)
  {
    result.push_back(boxPoints(vm::bbox3d{
      vm::vec3d{base.x() - trim, base.y() - trim, shaftTop},
      vm::vec3d{base.x() + trim, base.y() + trim, base.z() + height}}));
  }
  return result;
}

// --------------------------------------------------------------------------------------
// Circulation
// --------------------------------------------------------------------------------------

BrushSet spiralStairs(
  const vm::vec3d& center,
  const double innerRadius,
  const double outerRadius,
  const double height,
  const size_t steps,
  const double turns,
  const bool clockwise,
  const double stepThickness)
{
  if (outerRadius <= innerRadius || innerRadius < 0.0)
  {
    throw McpError{"radius: the outer radius must be larger than the inner one"};
  }
  requireSegments(steps, 1u, "steps");
  if (std::abs(turns) < 0.01)
  {
    throw McpError{"turns: a spiral stair needs to turn"};
  }

  const auto rise = height / static_cast<double>(steps);
  const auto sweep = 360.0 * turns * (clockwise ? -1.0 : 1.0);

  auto result = BrushSet{};
  for (size_t i = 0u; i < steps; ++i)
  {
    const auto a0 =
      vm::to_radians(sweep * static_cast<double>(i) / static_cast<double>(steps));
    const auto a1 =
      vm::to_radians(sweep * static_cast<double>(i + 1u) / static_cast<double>(steps));
    const auto top = center.z() + rise * static_cast<double>(i + 1u);
    const auto bottom = stepThickness > 0.0 ? top - stepThickness : center.z();

    auto points = BrushPoints{};
    for (const auto angle : {a0, a1})
    {
      for (const auto r : {innerRadius, outerRadius})
      {
        const auto p = vm::vec3d{
          center.x() + r * std::cos(angle), center.y() + r * std::sin(angle), 0};
        points.push_back(vm::vec3d{p.x(), p.y(), bottom});
        points.push_back(vm::vec3d{p.x(), p.y(), top});
      }
    }
    result.push_back(std::move(points));
  }
  return result;
}

BrushSet ramp(
  const vm::vec3d& from, const vm::vec3d& to, const double width, const double thickness)
{
  if (width <= 0.0 || thickness <= 0.0)
  {
    throw McpError{"a ramp needs a positive width and thickness"};
  }

  const auto horizontal = vm::vec3d{to.x() - from.x(), to.y() - from.y(), 0};
  if (vm::is_zero(horizontal, vm::Cd::almost_zero()))
  {
    throw McpError{"from/to: a ramp needs horizontal run as well as rise"};
  }

  const auto side =
    vm::normalize(vm::cross(vm::normalize(horizontal), vm::vec3d{0, 0, 1}))
    * (width / 2.0);

  auto points = BrushPoints{};
  for (const auto& end : {from, to})
  {
    for (const auto& offset : {side, -side})
    {
      points.push_back(end + offset);
      points.push_back(end + offset - vm::vec3d{0, 0, thickness});
    }
  }
  return {std::move(points)};
}

} // namespace tb::mcp::shapes
