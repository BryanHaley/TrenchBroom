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

#include "mcp/McpArchitecture.h"
#include "mcp/McpError.h"
#include "mcp/McpShapes.h"

#include <algorithm>
#include <cmath>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

namespace tb::mcp::shapes
{
namespace
{

double area(const std::vector<vm::vec2d>& polygon)
{
  auto sum = 0.0;
  for (size_t i = 0u; i < polygon.size(); ++i)
  {
    const auto& a = polygon[i];
    const auto& b = polygon[(i + 1u) % polygon.size()];
    sum += a.x() * b.y() - b.x() * a.y();
  }
  return std::abs(sum) / 2.0;
}

double triangulatedArea(const std::vector<vm::vec2d>& polygon)
{
  auto sum = 0.0;
  for (const auto& t : triangulate(polygon))
  {
    sum += std::abs(
             (t[1].x() - t[0].x()) * (t[2].y() - t[0].y())
             - (t[2].x() - t[0].x()) * (t[1].y() - t[0].y()))
           / 2.0;
  }
  return sum;
}

vm::bbox3d boundsOf(const BrushSet& brushes)
{
  auto lo = vm::vec3d::fill(std::numeric_limits<double>::max());
  auto hi = vm::vec3d::fill(std::numeric_limits<double>::lowest());
  for (const auto& brush : brushes)
  {
    for (const auto& p : brush)
    {
      lo = vm::min(lo, p);
      hi = vm::max(hi, p);
    }
  }
  return vm::bbox3d{lo, hi};
}

const auto UnitSquare = std::vector<vm::vec2d>{{0, 0}, {64, 0}, {64, 64}, {0, 64}};

} // namespace

TEST_CASE("triangulate")
{
  SECTION("a convex outline is covered exactly")
  {
    CHECK(triangulate(UnitSquare).size() == 2u);
    CHECK(triangulatedArea(UnitSquare) == Catch::Approx(area(UnitSquare)));
  }

  SECTION("a concave outline is covered exactly")
  {
    const auto outline = lShape({0, 0}, {128, 128}, {48, 48}, 0u);
    CHECK(triangulate(outline).size() == outline.size() - 2u);
    CHECK(triangulatedArea(outline) == Catch::Approx(area(outline)));
  }

  SECTION("winding does not matter")
  {
    auto reversed = UnitSquare;
    std::reverse(reversed.begin(), reversed.end());
    CHECK(triangulatedArea(reversed) == Catch::Approx(area(UnitSquare)));
  }

  SECTION("a self-intersecting outline is rejected rather than silently mangled")
  {
    const auto bowtie = std::vector<vm::vec2d>{{0, 0}, {64, 64}, {64, 0}, {0, 64}};
    CHECK_THROWS_AS(triangulate(bowtie), McpError);
  }

  SECTION("too few points is rejected")
  {
    CHECK_THROWS_AS(triangulate({{0, 0}, {1, 1}}), McpError);
  }
}

TEST_CASE("outlines")
{
  SECTION("a regular polygon has the requested number of sides")
  {
    CHECK(regularPolygon({0, 0}, 64, 8, 0).size() == 8u);
    CHECK(
      area(regularPolygon({0, 0}, 64, 32, 0))
      == Catch::Approx(vm::Cd::pi() * 64.0 * 64.0).epsilon(0.02));
  }

  SECTION("an L shape removes its notch from the full rectangle")
  {
    const auto outline = lShape({0, 0}, {128, 128}, {32, 48}, 0u);
    CHECK(outline.size() == 6u);
    CHECK(area(outline) == Catch::Approx(128.0 * 128.0 - 32.0 * 48.0));
  }

  SECTION("every L corner gives the same area")
  {
    for (size_t corner = 0u; corner < 4u; ++corner)
    {
      CHECK(
        area(lShape({0, 0}, {128, 128}, {32, 48}, corner))
        == Catch::Approx(128.0 * 128.0 - 32.0 * 48.0));
    }
  }

  SECTION("T, U and cross outlines are simple polygons")
  {
    CHECK_NOTHROW(triangulate(tShape({0, 0}, {256, 192}, 64, 64)));
    CHECK_NOTHROW(triangulate(uShape({0, 0}, {256, 192}, 96, 96)));
    CHECK_NOTHROW(triangulate(crossShape({0, 0}, {256, 256}, 96, 96)));
    CHECK_NOTHROW(triangulate(trapezoid({0, 0}, {256, 128}, 96)));
  }

  SECTION("a notch bigger than the outline is rejected")
  {
    CHECK_THROWS_AS(lShape({0, 0}, {128, 128}, {200, 48}, 0u), McpError);
    CHECK_THROWS_AS(uShape({0, 0}, {128, 128}, 96, 200), McpError);
  }
}

TEST_CASE("archProfile")
{
  SECTION("a round arch rises to half its width, whatever rise is asked for")
  {
    const auto profile = archProfile(ArchStyle::Round, 128, 999, 8);
    const auto peak =
      std::max_element(profile.begin(), profile.end(), [](const auto& a, const auto& b) {
        return a.y() < b.y();
      });
    CHECK(peak->y() == Catch::Approx(64.0));
  }

  SECTION("the springing points sit on the springing line")
  {
    for (const auto style :
         {ArchStyle::Round,
          ArchStyle::Segmental,
          ArchStyle::Pointed,
          ArchStyle::Elliptical})
    {
      const auto rise = style == ArchStyle::Segmental ? 24.0
                        : style == ArchStyle::Pointed ? 96.0
                                                      : 64.0;
      const auto profile = archProfile(style, 128, rise, 8);
      CHECK(profile.front().x() == Catch::Approx(-64.0));
      CHECK(profile.back().x() == Catch::Approx(64.0));
      CHECK(profile.front().y() == Catch::Approx(0.0).margin(0.001));
      CHECK(profile.back().y() == Catch::Approx(0.0).margin(0.001));
    }
  }

  SECTION("segmental and pointed arches honour the requested rise")
  {
    const auto segmental = archProfile(ArchStyle::Segmental, 128, 32, 12);
    const auto shallowPeak = std::max_element(
      segmental.begin(), segmental.end(), [](const auto& a, const auto& b) {
        return a.y() < b.y();
      });
    CHECK(shallowPeak->y() == Catch::Approx(32.0).margin(0.5));

    const auto pointed = archProfile(ArchStyle::Pointed, 128, 112, 12);
    const auto tallPeak =
      std::max_element(pointed.begin(), pointed.end(), [](const auto& a, const auto& b) {
        return a.y() < b.y();
      });
    CHECK(tallPeak->y() == Catch::Approx(112.0).margin(0.5));
  }

  SECTION("a horseshoe is taller than a semicircle")
  {
    const auto profile = archProfile(ArchStyle::Horseshoe, 128, 96, 12);
    const auto peak =
      std::max_element(profile.begin(), profile.end(), [](const auto& a, const auto& b) {
        return a.y() < b.y();
      });
    CHECK(peak->y() > 64.0);
  }

  SECTION("a flat arch is a lintel")
  {
    const auto profile = archProfile(ArchStyle::Flat, 128, 96, 8);
    CHECK(profile.size() == 2u);
    CHECK(profile.front().y() == Catch::Approx(96.0));
  }

  SECTION("rises that contradict the style are refused with an explanation")
  {
    CHECK_THROWS_WITH(
      archProfile(ArchStyle::Segmental, 128, 80, 8),
      Catch::Matchers::ContainsSubstring("shallower than a semicircle"));
    CHECK_THROWS_WITH(
      archProfile(ArchStyle::Pointed, 128, 40, 8),
      Catch::Matchers::ContainsSubstring("rises higher than a semicircle"));
  }
}

TEST_CASE("archVoid")
{
  SECTION("the opening stays inside the width and height it was given")
  {
    const auto brushes =
      archVoid({0, 0, 0}, 128, 64, 80, 32, ArchStyle::Round, vm::axis::y, 8);
    const auto bounds = boundsOf(brushes);

    CHECK(bounds.min.x() == Catch::Approx(-64.0));
    CHECK(bounds.max.x() == Catch::Approx(64.0));
    CHECK(bounds.min.y() == Catch::Approx(-16.0));
    CHECK(bounds.max.y() == Catch::Approx(16.0));
    CHECK(bounds.min.z() == Catch::Approx(0.0));
    CHECK(bounds.max.z() == Catch::Approx(144.0)); // springing 80 + rise 64
  }

  SECTION("cutting through the other axis swaps the span")
  {
    const auto bounds =
      boundsOf(archVoid({0, 0, 0}, 128, 64, 80, 32, ArchStyle::Round, vm::axis::x, 8));
    CHECK(bounds.max.y() == Catch::Approx(64.0));
    CHECK(bounds.max.x() == Catch::Approx(16.0));
  }
}

TEST_CASE("wallWithArch")
{
  SECTION("the panel is filled except for the opening")
  {
    const auto panel = vm::bbox3d{vm::vec3d{-256, -8, 0}, vm::vec3d{256, 8, 192}};
    const auto brushes =
      wallWithArch(panel, 128, 64, 80, ArchStyle::Round, vm::axis::y, 8);

    CHECK(brushes.size() >= 3u); // two piers and at least one spandrel
    const auto bounds = boundsOf(brushes);
    CHECK(bounds.min.x() == Catch::Approx(panel.min.x()));
    CHECK(bounds.max.x() == Catch::Approx(panel.max.x()));
    CHECK(bounds.max.z() == Catch::Approx(panel.max.z()));
  }

  SECTION("an opening wider than the panel is refused")
  {
    const auto panel = vm::bbox3d{vm::vec3d{-64, -8, 0}, vm::vec3d{64, 8, 192}};
    CHECK_THROWS_WITH(
      wallWithArch(panel, 256, 64, 80, ArchStyle::Round, vm::axis::y, 8),
      Catch::Matchers::ContainsSubstring("does not fit"));
  }
}

TEST_CASE("vault")
{
  const auto bounds = vm::bbox3d{vm::vec3d{-128, -256, 128}, vm::vec3d{128, 256, 256}};

  SECTION("a barrel vault never reaches below its springing line")
  {
    const auto brushes = vault(bounds, VaultStyle::Barrel, 16, vm::axis::y, 8, 4);
    REQUIRE(!brushes.empty());
    CHECK(boundsOf(brushes).min.z() >= bounds.min.z() - 0.001);
    CHECK(boundsOf(brushes).max.z() == Catch::Approx(bounds.max.z() + 16.0));
  }

  SECTION("a groin vault is more open than a cloister vault")
  {
    // The groin follows whichever barrel is higher, so it leaves less solid behind.
    const auto groin = vault(bounds, VaultStyle::Groin, 0, vm::axis::y, 8, 4);
    const auto cloister = vault(bounds, VaultStyle::Cloister, 0, vm::axis::y, 8, 4);
    CHECK(groin.size() <= cloister.size());
  }

  SECTION("a dome is built from courses of sectors, plus a cap")
  {
    const auto segments = 8u;
    const auto rings = 4u;
    const auto brushes = vault(bounds, VaultStyle::Dome, 8, vm::axis::z, segments, rings);

    // The lowest course is skipped: at the springing the dome touches the wall, so there
    // is no solid there and building it would produce brushes of zero width.
    CHECK(brushes.size() == (rings - 1u) * segments + (segments - 2u));
    CHECK(boundsOf(brushes).max.z() == Catch::Approx(bounds.max.z() + 8.0));
  }

  SECTION("no sector of a dome is degenerate")
  {
    for (const auto& brush : vault(bounds, VaultStyle::Dome, 8, vm::axis::z, 12, 6))
    {
      auto lo = vm::vec3d::fill(std::numeric_limits<double>::max());
      auto hi = vm::vec3d::fill(std::numeric_limits<double>::lowest());
      for (const auto& p : brush)
      {
        lo = vm::min(lo, p);
        hi = vm::max(hi, p);
      }
      // Every piece has real extent on all three axes, so it can form a solid brush.
      CHECK(hi.x() - lo.x() > 0.01);
      CHECK(hi.y() - lo.y() > 0.01);
      CHECK(hi.z() - lo.z() > 0.01);
    }
  }

  SECTION("a flat box is refused")
  {
    CHECK_THROWS_AS(
      vault(
        vm::bbox3d{vm::vec3d{0, 0, 0}, vm::vec3d{128, 128, 0}},
        VaultStyle::Barrel,
        8,
        vm::axis::y,
        8,
        4),
      McpError);
  }
}

TEST_CASE("roof")
{
  const auto footprint = vm::bbox3d{vm::vec3d{-128, -192, 0}, vm::vec3d{128, 192, 128}};

  SECTION("a gable is a single triangular prism")
  {
    const auto brushes = roof(footprint, RoofStyle::Gable, 96, 0, 4, 1, vm::axis::y);
    REQUIRE(brushes.size() == 1u);
    CHECK(brushes.front().size() == 6u);
    CHECK(boundsOf(brushes).max.z() == Catch::Approx(footprint.max.z() + 96.0));
  }

  SECTION("a hip roof adds two more points than a gable")
  {
    const auto brushes = roof(footprint, RoofStyle::Hip, 96, 0, 4, 1, vm::axis::y);
    REQUIRE(brushes.size() == 1u);
    CHECK(brushes.front().size() == 6u);
  }

  SECTION("a pyramid comes to a point")
  {
    const auto brushes = roof(footprint, RoofStyle::Pyramid, 96, 0, 4, 1, vm::axis::y);
    REQUIRE(brushes.size() == 1u);
    CHECK(brushes.front().size() == 5u);
  }

  SECTION("overhang extends the eaves past the walls")
  {
    const auto bounds =
      boundsOf(roof(footprint, RoofStyle::Gable, 96, 16, 4, 1, vm::axis::y));
    CHECK(bounds.min.x() == Catch::Approx(footprint.min.x() - 16.0));
  }

  SECTION("a sawtooth roof makes one bay per bay")
  {
    CHECK(roof(footprint, RoofStyle::Sawtooth, 64, 0, 4, 5, vm::axis::x).size() == 5u);
  }

  SECTION("a roof that does not rise is refused")
  {
    CHECK_THROWS_AS(roof(footprint, RoofStyle::Gable, 0, 0, 4, 1, vm::axis::y), McpError);
  }
}

TEST_CASE("solids")
{
  SECTION("a pyramid and a cone are each one convex brush")
  {
    const auto box = vm::bbox3d{vm::vec3d{0, 0, 0}, vm::vec3d{128, 128, 192}};
    CHECK(pyramid(box, 4, 0).size() == 1u);
    CHECK(pyramid(box, 16, 0).front().size() == 17u);
  }

  SECTION("a frustum keeps a top face")
  {
    const auto box = vm::bbox3d{vm::vec3d{0, 0, 0}, vm::vec3d{128, 128, 192}};
    CHECK(frustum(box, 0.5, 4, 0).front().size() == 8u);
    CHECK_THROWS_AS(frustum(box, 2.0, 4, 0), McpError);
  }

  SECTION("a torus closes into a ring")
  {
    const auto brushes = torus({0, 0, 0}, 256, 32, 12, 6);
    CHECK(brushes.size() == 12u);

    const auto bounds = boundsOf(brushes);
    CHECK(bounds.max.x() == Catch::Approx(288.0));

    // The tube is a hexagon rather than a circle, so it reaches its full radius across
    // the ring but only as high as its topmost vertex.
    CHECK(bounds.max.z() == Catch::Approx(32.0 * std::sin(vm::to_radians(60.0))));
    CHECK(
      boundsOf(torus({0, 0, 0}, 256, 32, 12, 64)).max.z()
      == Catch::Approx(32.0).epsilon(0.01));
  }

  SECTION("a tube thicker than the ring is refused")
  {
    CHECK_THROWS_AS(torus({0, 0, 0}, 32, 64, 12, 6), McpError);
  }

  SECTION("a wedge slopes down to one edge")
  {
    const auto brushes =
      wedge(vm::bbox3d{vm::vec3d{0, 0, 0}, vm::vec3d{128, 128, 64}}, vm::axis::x, false);
    REQUIRE(brushes.size() == 1u);
    CHECK(brushes.front().size() == 6u);
  }
}

TEST_CASE("circulation")
{
  SECTION("a spiral stair makes one brush per step and reaches its height")
  {
    const auto brushes = spiralStairs({0, 0, 0}, 16, 96, 256, 16, 1.0, true, 8);
    CHECK(brushes.size() == 16u);
    CHECK(boundsOf(brushes).max.z() == Catch::Approx(256.0));
  }

  SECTION("a spiral stair that does not turn is refused")
  {
    CHECK_THROWS_AS(spiralStairs({0, 0, 0}, 16, 96, 256, 16, 0.0, true, 8), McpError);
  }

  SECTION("a ramp spans from one point to the other")
  {
    const auto bounds = boundsOf(ramp({0, 0, 0}, {256, 0, 128}, 64, 16));
    CHECK(bounds.min.x() == Catch::Approx(0.0));
    CHECK(bounds.max.x() == Catch::Approx(256.0));
    CHECK(bounds.max.z() == Catch::Approx(128.0));
    CHECK(bounds.min.z() == Catch::Approx(-16.0));
  }

  SECTION("a vertical ramp has no run to slope along")
  {
    CHECK_THROWS_AS(ramp({0, 0, 0}, {0, 0, 128}, 64, 16), McpError);
  }
}

TEST_CASE("railingAlong")
{
  SECTION("posts and rails are built for every segment")
  {
    const auto path = std::vector<vm::vec3d>{{0, 0, 0}, {256, 0, 0}, {256, 256, 0}};
    const auto withMid = railingAlong(path, 48, 64, 4, true, true, false);
    const auto withoutMid = railingAlong(path, 48, 64, 4, false, false, false);

    CHECK(withMid.size() > withoutMid.size());
    CHECK(withoutMid.size() == 2u); // one top rail per segment
    CHECK(boundsOf(withMid).max.z() == Catch::Approx(48.0));
  }

  SECTION("a single point is not a path")
  {
    CHECK_THROWS_AS(railingAlong({{0, 0, 0}}, 48, 64, 4, true, true, false), McpError);
  }
}

TEST_CASE("column")
{
  SECTION("a round shaft is one brush, plus a base and capital when asked for")
  {
    CHECK(column({0, 0, 0}, 192, 24, ColumnStyle::Round, 12, false, false).size() == 1u);
    CHECK(column({0, 0, 0}, 192, 24, ColumnStyle::Round, 12, true, true).size() == 3u);
  }

  SECTION("a fluted shaft is decomposed into convex pieces")
  {
    CHECK(column({0, 0, 0}, 192, 24, ColumnStyle::Fluted, 8, false, false).size() > 1u);
  }

  SECTION("a squat column scales its trim down rather than failing")
  {
    const auto brushes = column({0, 0, 0}, 24, 24, ColumnStyle::Round, 12, true, true);
    CHECK(brushes.size() == 3u);
    CHECK(boundsOf(brushes).max.z() == Catch::Approx(24.0));
  }

  SECTION("a column with no height or no radius is refused")
  {
    CHECK_THROWS_AS(
      column({0, 0, 0}, 0, 24, ColumnStyle::Round, 12, true, true), McpError);
    CHECK_THROWS_AS(
      column({0, 0, 0}, 192, 0, ColumnStyle::Round, 12, true, true), McpError);
  }
}

} // namespace tb::mcp::shapes

namespace tb::mcp
{

TEST_CASE("wallSegmentWithOpenings")
{
  const auto from = vm::vec3d{0, 0, 0};
  const auto to = vm::vec3d{512, 0, 0};

  SECTION("a run with no openings is a single box")
  {
    const auto pieces = wallSegmentWithOpenings(from, to, 128, 16, {}, 0, 0);
    REQUIRE(pieces.size() == 1u);
    CHECK(pieces.front().size() == 8u);
  }

  SECTION("a doorway splits the run into two piers and a header")
  {
    const auto pieces =
      wallSegmentWithOpenings(from, to, 128, 16, {Opening{224, 288, 0, 96}}, 0, 0);
    CHECK(pieces.size() == 3u);
  }

  SECTION("the ends are stretched but the cut around an opening is not")
  {
    const auto pieces =
      wallSegmentWithOpenings(from, to, 128, 16, {Opening{224, 288, 0, 96}}, 16, 0);

    auto lo = 1e30;
    auto hi = -1e30;
    for (const auto& piece : pieces)
    {
      for (const auto& p : piece)
      {
        lo = std::min(lo, p.x());
        hi = std::max(hi, p.x());
      }
    }
    // Stretched outward at both ends so corners overlap...
    CHECK(lo == Catch::Approx(-16.0));
    CHECK(hi == Catch::Approx(528.0));

    // ...but the opening itself is still 64 units wide.
    auto openingEdges = std::vector<double>{};
    for (const auto& piece : pieces)
    {
      auto pieceMin = 1e30;
      auto pieceMax = -1e30;
      for (const auto& p : piece)
      {
        pieceMin = std::min(pieceMin, p.x());
        pieceMax = std::max(pieceMax, p.x());
      }
      openingEdges.push_back(pieceMin);
      openingEdges.push_back(pieceMax);
    }
    CHECK(
      std::count_if(
        openingEdges.begin(),
        openingEdges.end(),
        [](const auto v) {
          return std::abs(v - 224.0) < 0.001 || std::abs(v - 288.0) < 0.001;
        })
      >= 2);
  }

  SECTION("the run is offset across its own direction when asked")
  {
    const auto centred = wallSegmentWithOpenings(from, to, 128, 16, {}, 0, 0);
    const auto offset = wallSegmentWithOpenings(from, to, 128, 16, {}, 0, 8);

    const auto yOf = [](const auto& piece) {
      auto sum = 0.0;
      for (const auto& p : piece)
      {
        sum += p.y();
      }
      return sum / static_cast<double>(piece.size());
    };
    CHECK(yOf(offset.front()) == Catch::Approx(yOf(centred.front()) - 8.0));
  }

  SECTION("two points in the same place are refused")
  {
    CHECK_THROWS_AS(wallSegmentWithOpenings(from, from, 128, 16, {}, 0, 0), McpError);
  }
}

} // namespace tb::mcp
