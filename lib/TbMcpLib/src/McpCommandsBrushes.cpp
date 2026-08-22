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
#include "mcp/McpSerialize.h"
#include "mcp/McpShapes.h"
#include "mdl/Brush.h"
#include "mdl/BrushBuilder.h"
#include "mdl/BrushFace.h"
#include "mdl/BrushNode.h"
#include "mdl/CircleShape.h"
#include "mdl/GameConfig.h"
#include "mdl/GameInfo.h"
#include "mdl/Map.h"
#include "mdl/Map_Brushes.h"
#include "mdl/Map_Geometry.h"
#include "mdl/Map_Selection.h"
#include "mdl/Selection.h"
#include "mdl/Transaction.h"
#include "mdl/UpdateBrushFaceAttributes.h"
#include "mdl/UvAlignment.h"

#include <string>
#include <vector>

namespace tb::mcp
{
namespace
{

mdl::CircleShape circleShapeFromArgs(const McpArgs& args)
{
  const auto alignment =
    args.enumValue("circle_alignment", {"edge", "vertex", "scalable"}, "edge");

  if (alignment == "scalable")
  {
    return mdl::ScalableCircle{args.count("precision", 2u)};
  }

  const auto sides = args.count("sides", 8u);
  if (sides < 3u)
  {
    throw McpError{"sides: a circular shape needs at least 3 sides"};
  }

  return alignment == "vertex" ? mdl::CircleShape{mdl::VertexAlignedCircle{sides}}
                               : mdl::CircleShape{mdl::EdgeAlignedCircle{sides}};
}

QJsonValue brushCreate(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  const auto shape = args.enumValue(
    "shape",
    {"cuboid",
     "cylinder",
     "hollow_cylinder",
     "cone",
     "sphere",
     "icosphere",
     "arch",
     "pyramid",
     "frustum",
     "prism",
     "wedge",
     "torus",
     "from_points"},
    "cuboid");

  const auto material = args.string("material", map.currentMaterialName());
  const auto builder = makeBrushBuilder(map);
  const auto axis = args.axis("axis", vm::axis::z);

  auto brushes = std::vector<mdl::Brush>{};

  // The solid primitives are generated as point sets and hulled, which is how a pyramid
  // or a wedge ends up as a single brush rather than a stack of slabs.
  const auto fromShapeLibrary = [&](shapes::BrushSet&& set, const std::string& what) {
    for (auto& brush : buildBrushes(builder, set, material, what))
    {
      brushes.push_back(std::move(brush));
    }
    unused(what);
  };

  if (
    shape == "pyramid" || shape == "frustum" || shape == "prism" || shape == "wedge"
    || shape == "torus")
  {
    auto bounds = args.requireBounds("bounds");
    if (args.boolean("snap", false))
    {
      bounds = snapBounds(map, bounds);
    }
    requireNonDegenerate(bounds, "bounds");

    const auto sides = args.count("sides", shape == "pyramid" ? 4u : 8u);
    const auto rotation = args.number("rotation", 0.0);

    if (shape == "pyramid")
    {
      fromShapeLibrary(shapes::pyramid(bounds, sides, rotation), "the pyramid");
    }
    else if (shape == "frustum")
    {
      fromShapeLibrary(
        shapes::frustum(bounds, args.number("top_scale", 0.5), sides, rotation),
        "the frustum");
    }
    else if (shape == "prism")
    {
      fromShapeLibrary(shapes::frustum(bounds, 1.0, sides, rotation), "the prism");
    }
    else if (shape == "wedge")
    {
      fromShapeLibrary(
        shapes::wedge(
          bounds, args.axis("axis", vm::axis::x), args.boolean("flip", false)),
        "the wedge");
    }
    else
    {
      const auto radius = std::min(bounds.size().x(), bounds.size().y()) / 2.0;
      fromShapeLibrary(
        shapes::torus(
          bounds.center(),
          args.number("radius", radius),
          args.number("tube_radius", bounds.size().z() / 2.0),
          args.count("segments", 16u),
          args.count("tube_sides", 8u)),
        "the ring");
    }
  }
  else if (shape == "from_points")
  {
    const auto points = args.vec3Array("points");
    if (points.size() < 4u)
    {
      throw McpError{"points: a brush needs at least 4 non-coplanar points"};
    }
    brushes.push_back(requireValue(
      builder.createBrush(points, material),
      "could not build a brush from those points"));
  }
  else
  {
    auto bounds = args.requireBounds("bounds");
    if (args.boolean("snap", false))
    {
      bounds = snapBounds(map, bounds);
    }
    requireNonDegenerate(bounds, "bounds");

    if (shape == "cuboid")
    {
      brushes.push_back(
        requireValue(builder.createCuboid(bounds, material), "could not build the box"));
    }
    else if (shape == "cylinder")
    {
      brushes.push_back(requireValue(
        builder.createCylinder(bounds, circleShapeFromArgs(args), axis, material),
        "could not build the cylinder"));
    }
    else if (shape == "hollow_cylinder")
    {
      auto created = requireValue(
        builder.createHollowCylinder(
          bounds,
          args.requireNumber("thickness"),
          circleShapeFromArgs(args),
          axis,
          material),
        "could not build the hollow cylinder");
      brushes.insert(
        brushes.end(),
        std::make_move_iterator(created.begin()),
        std::make_move_iterator(created.end()));
    }
    else if (shape == "cone")
    {
      brushes.push_back(requireValue(
        builder.createCone(bounds, circleShapeFromArgs(args), axis, material),
        "could not build the cone"));
    }
    else if (shape == "sphere")
    {
      brushes.push_back(requireValue(
        builder.createUvSphere(
          bounds, circleShapeFromArgs(args), args.count("rings", 4u), axis, material),
        "could not build the sphere"));
    }
    else if (shape == "icosphere")
    {
      brushes.push_back(requireValue(
        builder.createIcoSphere(bounds, args.count("iterations", 1u), material),
        "could not build the icosphere"));
    }
    else
    {
      auto created = requireValue(
        builder.createArch(
          bounds,
          args.requireNumber("thickness"),
          circleShapeFromArgs(args),
          axis,
          material),
        "could not build the arch");
      brushes.insert(
        brushes.end(),
        std::make_move_iterator(created.begin()),
        std::make_move_iterator(created.end()));
    }
  }

  auto transaction = mdl::Transaction{map, "Create " + shape};
  const auto collisions = applyCollisionPolicy(context, map, brushes, args, "the brush");
  const auto added = addBrushes(map, std::move(brushes), args.boolean("select", true));
  if (added.empty())
  {
    transaction.cancel();
    throw McpError{"the brushes could not be added to the map"};
  }
  transaction.commit();

  auto json = QJsonObject{
    {"created", static_cast<int>(added.size())},
    {"brushes", toJson(context, toNodeVector(added), Detail::Summary)},
  };
  for (auto it = collisions.begin(); it != collisions.end(); ++it)
  {
    json[it.key()] = it.value();
  }
  return json;
}

QJsonValue csg(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();
  const auto op = args.requireEnum("op", {"subtract", "union", "intersect", "hollow"});

  const auto ok = op == "subtract"    ? mdl::csgSubtract(map)
                  : op == "union"     ? mdl::csgConvexMerge(map)
                  : op == "intersect" ? mdl::csgIntersect(map)
                                      : mdl::csgHollow(map);

  if (!ok)
  {
    if (op == "subtract")
    {
      throw McpError{
        "CSG subtract needs the cutting brushes selected; they are removed and "
        "everything they touch is carved"};
    }
    if (op == "hollow")
    {
      throw McpError{
        "CSG hollow needs solid brushes selected; the wall thickness is the current grid "
        "size, so set map.grid first"};
    }
    throwMcpError("CSG {} could not be applied to the current selection", op);
  }

  return QJsonObject{{"selection", selectionToJson(context, map, Detail::Summary)}};
}

std::optional<mdl::ValueOp> valueOpFromArgs(
  const McpArgs& args, const std::string& key, const std::string& mode)
{
  const auto value = args.optionalNumber(key);
  if (!value)
  {
    return std::nullopt;
  }

  const auto f = static_cast<float>(*value);
  if (mode == "add")
  {
    return mdl::ValueOp{mdl::AddValue{f}};
  }
  if (mode == "multiply")
  {
    return mdl::ValueOp{mdl::MultiplyValue{f}};
  }
  return mdl::ValueOp{mdl::SetValue{f}};
}

QJsonValue faceAttributes(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  if (!map.selection().hasAnyBrushFaces())
  {
    throw McpError{
      "no faces are selected - select brushes or faces first (see the `select` command)"};
  }

  const auto mode = args.enumValue("mode", {"set", "add", "multiply"}, "set");

  auto update = mdl::UpdateBrushFaceAttributes{};
  update.materialName = args.optionalString("material");
  update.rotation = valueOpFromArgs(args, "rotation", mode);
  update.surfaceValue = valueOpFromArgs(args, "surface_value", mode);

  if (const auto offset = args.optionalVec2("offset"))
  {
    update.xOffset = mode == "add"        ? mdl::ValueOp{mdl::AddValue{offset->x()}}
                     : mode == "multiply" ? mdl::ValueOp{mdl::MultiplyValue{offset->x()}}
                                          : mdl::ValueOp{mdl::SetValue{offset->x()}};
    update.yOffset = mode == "add"        ? mdl::ValueOp{mdl::AddValue{offset->y()}}
                     : mode == "multiply" ? mdl::ValueOp{mdl::MultiplyValue{offset->y()}}
                                          : mdl::ValueOp{mdl::SetValue{offset->y()}};
  }

  if (const auto scale = args.optionalVec2("scale"))
  {
    update.xScale = mode == "add"        ? mdl::ValueOp{mdl::AddValue{scale->x()}}
                    : mode == "multiply" ? mdl::ValueOp{mdl::MultiplyValue{scale->x()}}
                                         : mdl::ValueOp{mdl::SetValue{scale->x()}};
    update.yScale = mode == "add"        ? mdl::ValueOp{mdl::AddValue{scale->y()}}
                    : mode == "multiply" ? mdl::ValueOp{mdl::MultiplyValue{scale->y()}}
                                         : mdl::ValueOp{mdl::SetValue{scale->y()}};
  }

  const auto& faceAttribs = map.gameInfo().gameConfig.faceAttribsConfig;
  const auto asBits = args.boolean("flags_as_bits", false);

  // Flags can be given as raw numbers or, more readably, as the names this game's config
  // defines for them.
  auto surfaceFlagValue = args.optionalInt("surface_flags");
  if (const auto names = args.stringArray("surface_flag_names"); !names.empty())
  {
    surfaceFlagValue =
      surfaceFlagValue.value_or(0)
      | resolveFlagNames(faceAttribs.surfaceFlags, names, "surface_flag_names");
  }
  auto contentFlagValue = args.optionalInt("surface_contents");
  if (const auto names = args.stringArray("content_flag_names"); !names.empty())
  {
    contentFlagValue =
      contentFlagValue.value_or(0)
      | resolveFlagNames(faceAttribs.contentFlags, names, "content_flag_names");
  }

  if (surfaceFlagValue)
  {
    update.surfaceFlags = asBits ? mdl::FlagOp{mdl::SetFlagBits{*surfaceFlagValue}}
                                 : mdl::FlagOp{mdl::SetFlags{*surfaceFlagValue}};
  }
  if (contentFlagValue)
  {
    update.surfaceContents = asBits ? mdl::FlagOp{mdl::SetFlagBits{*contentFlagValue}}
                                    : mdl::FlagOp{mdl::SetFlags{*contentFlagValue}};
  }

  if (const auto axisOp = args.optionalString("axis"))
  {
    if (*axisOp == "reset")
    {
      update.axis = mdl::AxisOp{mdl::ResetAxis{}};
    }
    else if (*axisOp == "paraxial")
    {
      update.axis = mdl::AxisOp{mdl::ToParaxial{}};
    }
    else if (*axisOp == "parallel")
    {
      update.axis = mdl::AxisOp{mdl::ToParallel{}};
    }
    else
    {
      throwMcpError(
        "axis: expected one of [reset, paraxial, parallel], got \"{}\"", *axisOp);
    }
  }

  if (!mdl::setBrushFaceAttributes(map, update))
  {
    throw McpError{"the face attributes could not be changed"};
  }

  return QJsonObject{
    {"faces", static_cast<int>(map.selection().allBrushFaces().size())},
    {"selection", selectionToJson(context, map, Detail::Standard)},
  };
}

QJsonValue faceUv(McpContext& context, const McpArgs& args)
{
  auto& map = context.requireMap();

  if (!map.selection().hasAnyBrushFaces())
  {
    throw McpError{"no faces are selected - select brushes or faces first"};
  }

  const auto action = args.requireEnum("action", {"auto_fit", "fit", "align", "justify"});

  const auto policyName = args.enumValue("policy", {"best", "next", "prev"}, "best");
  const auto policy = policyName == "next"   ? mdl::UvPolicy::next
                      : policyName == "prev" ? mdl::UvPolicy::prev
                                             : mdl::UvPolicy::best;

  if (action == "auto_fit")
  {
    mdl::autoFitUv(map);
  }
  else if (action == "align")
  {
    mdl::alignUv(map, policy);
  }
  else if (action == "justify")
  {
    const auto direction = args.requireEnum("direction", {"left", "right", "up", "down"});
    const auto justify = direction == "left"    ? mdl::UvJustifyDirection::Left
                         : direction == "right" ? mdl::UvJustifyDirection::Right
                         : direction == "up"    ? mdl::UvJustifyDirection::Up
                                                : mdl::UvJustifyDirection::Down;
    mdl::justifyUv(map, justify, policy);
  }
  else
  {
    const auto direction =
      args.enumValue("direction", {"horizontal", "vertical"}, "horizontal");
    const auto fitDirection = direction == "vertical" ? mdl::UvFitDirection::Vertical
                                                      : mdl::UvFitDirection::Horizontal;
    const auto modeName =
      args.enumValue("fit_mode", {"fit_to_face", "trim_sheet"}, "fit_to_face");
    const auto fitMode =
      modeName == "trim_sheet" ? mdl::UvFitMode::trimSheet : mdl::UvFitMode::fitToFace;
    mdl::fitUv(map, fitDirection, policy, fitMode);
  }

  return QJsonObject{{"selection", selectionToJson(context, map, Detail::Standard)}};
}

} // namespace

void registerBrushCommands(McpCommandRegistry& registry)
{
  registry.add(
    {"brush.create",
     "Create brush geometry: a box, cylinder, cone, sphere, arch, or a convex hull of "
     "points",
     "shape?, bounds | points, material?, axis?, sides?, segments?, rings?, radius?, "
     "tube_radius?, tube_sides?, top_scale?, rotation?, flip?, iterations?, "
     "thickness?, snap?, select?, collide?, joint_tolerance?, collide_limit?, min_length?"},
    brushCreate);

  registry.add(
    {"csg",
     "Constructive solid geometry on the selected brushes: subtract, union, intersect or "
     "hollow",
     "op"},
    csg);

  registry.add(
    {"face.attributes",
     "Change material, UV offset/scale/rotation and surface flags on the selected "
     "faces",
     "material?, offset?, scale?, rotation?, surface_flags?, surface_flag_names?, "
     "surface_contents?, content_flag_names?, surface_value?, flags_as_bits?, axis?, "
     "mode?"},
    faceAttributes);

  registry.add(
    {"face.uv",
     "Fit, align or justify the UV alignment of the selected faces",
     "action, direction?, policy?, fit_mode?"},
    faceUv);
}

} // namespace tb::mcp
