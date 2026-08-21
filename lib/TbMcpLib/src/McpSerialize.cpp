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

#include "mcp/McpSerialize.h"

#include "mcp/McpContext.h"
#include "mcp/McpError.h"
#include "mcp/McpJson.h"
#include "mdl/BezierPatch.h"
#include "mdl/Brush.h"
#include "mdl/BrushFace.h"
#include "mdl/BrushNode.h"
#include "mdl/Entity.h"
#include "mdl/EntityDefinition.h"
#include "mdl/EntityNode.h"
#include "mdl/EntityProperties.h"
#include "mdl/GroupNode.h"
#include "mdl/Hit.h"
#include "mdl/HitAdapter.h"
#include "mdl/LayerNode.h"
#include "mdl/Map.h"
#include "mdl/MapFormat.h"
#include "mdl/Map_Selection.h"
#include "mdl/Node.h"
#include "mdl/PatchNode.h"
#include "mdl/PropertyDefinition.h"
#include "mdl/Selection.h"
#include "mdl/WorldNode.h"

#include "kd/overload.h"

#include <algorithm>
#include <set>
#include <sstream>

namespace tb::mcp
{
namespace
{

std::string toString(const mdl::PropertyValueTypes::IOParameterType type)
{
  auto stream = std::ostringstream{};
  stream << type;
  return stream.str();
}

QJsonValue optionalIdToJson(McpContext& context, const mdl::Node* node)
{
  return node ? QJsonValue{static_cast<double>(context.idFor(*node))} : QJsonValue{};
}

/** The nearest enclosing layer, which is what a user thinks of as "where" a node lives.
 */
mdl::LayerNode* containingLayer(mdl::Node& node)
{
  for (auto* current = &node; current != nullptr; current = current->parent())
  {
    if (auto* layerNode = dynamic_cast<mdl::LayerNode*>(current))
    {
      return layerNode;
    }
  }
  return nullptr;
}

std::vector<std::string> distinctMaterials(const mdl::BrushNode& brushNode)
{
  auto names = std::set<std::string>{};
  for (const auto& face : brushNode.brush().faces())
  {
    names.insert(face.materialName());
  }
  return {names.begin(), names.end()};
}

QJsonObject entityPropertiesToJson(const mdl::Entity& entity)
{
  auto result = QJsonObject{};
  for (const auto& property : entity.properties())
  {
    result.insert(toQString(property.key()), toQString(property.value()));
  }
  return result;
}

void addEntityDetail(QJsonObject& json, mdl::EntityNodeBase& node, const Detail detail)
{
  const auto& entity = node.entity();
  json["classname"] = toQString(entity.classname());
  json["point_entity"] = entity.pointEntity();

  if (entity.pointEntity())
  {
    json["origin"] = toJson(entity.origin());
  }

  if (detail == Detail::Summary)
  {
    json["property_count"] = static_cast<int>(entity.properties().size());
    return;
  }

  json["properties"] = entityPropertiesToJson(entity);

  if (!entity.protectedProperties().empty())
  {
    json["protected_properties"] = toJson(entity.protectedProperties());
  }

  if (const auto* definition = entity.definition())
  {
    json["definition"] = QJsonObject{
      {"name", toQString(definition->name)},
      {"type",
       mdl::getType(*definition) == mdl::EntityDefinitionType::Point ? "point" : "brush"},
      {"description", toQString(definition->description)},
    };
  }
  else
  {
    // Worth calling out: an entity without a definition is not covered by the FGD, which
    // usually means a typo in the classname.
    json["definition"] = QJsonValue{};
  }
}

void addBrushDetail(
  QJsonObject& json, const mdl::BrushNode& brushNode, const Detail detail)
{
  const auto& brush = brushNode.brush();
  json["materials"] = toJson(distinctMaterials(brushNode));
  json["face_count"] = static_cast<int>(brush.faceCount());
  json["vertex_count"] = static_cast<int>(brush.vertexCount());

  if (detail == Detail::Summary)
  {
    return;
  }

  auto faces = QJsonArray{};
  for (size_t i = 0u; i < brush.faceCount(); ++i)
  {
    faces.append(faceToJson(brush.face(i), i, detail));
  }
  json["faces"] = faces;
}

void addPatchDetail(QJsonObject& json, const mdl::PatchNode& patchNode)
{
  const auto& patch = patchNode.patch();
  json["material"] = toQString(patch.materialName());
  json["rows"] = static_cast<int>(patch.pointRowCount());
  json["columns"] = static_cast<int>(patch.pointColumnCount());
}

} // namespace

Detail detailFromString(const std::string& name)
{
  if (name == "summary")
  {
    return Detail::Summary;
  }
  if (name == "standard")
  {
    return Detail::Standard;
  }
  if (name == "full")
  {
    return Detail::Full;
  }
  throwMcpError("detail: expected one of [summary, standard, full], got \"{}\"", name);
}

std::string nodeTypeName(const mdl::Node& node)
{
  return node.accept(kdl::overload(
    [](const mdl::WorldNode&) { return std::string{"world"}; },
    [](const mdl::LayerNode&) { return std::string{"layer"}; },
    [](const mdl::GroupNode&) { return std::string{"group"}; },
    [](const mdl::EntityNode&) { return std::string{"entity"}; },
    [](const mdl::BrushNode&) { return std::string{"brush"}; },
    [](const mdl::PatchNode&) { return std::string{"patch"}; }));
}

QJsonObject toJson(McpContext& context, mdl::Node& node, const Detail detail)
{
  auto json = QJsonObject{
    {"id", static_cast<double>(context.idFor(node))},
    {"type", toQString(nodeTypeName(node))},
    {"name", toQString(node.name())},
    {"bounds", toJson(node.logicalBounds())},
    {"selected", node.selected()},
  };

  if (!node.visible())
  {
    json["hidden"] = true;
  }
  if (node.locked())
  {
    json["locked"] = true;
  }
  if (node.hasChildren())
  {
    json["child_count"] = static_cast<int>(node.childCount());
  }
  if (auto* parent = node.parent())
  {
    json["parent"] = optionalIdToJson(context, parent);
  }
  if (auto* layerNode = containingLayer(node))
  {
    json["layer"] = toQString(layerNode->name());
  }

  node.accept(kdl::overload(
    [&](mdl::WorldNode& worldNode) {
      json["map_format"] = toQString(mdl::formatName(worldNode.mapFormat()));
    },
    [&](mdl::LayerNode& layerNode) {
      json["default_layer"] = layerNode.isDefaultLayer();
      json["omit_from_export"] = layerNode.layer().omitFromExport();
    },
    [&](mdl::GroupNode& groupNode) {
      json["open"] = groupNode.opened();
      if (const auto& linkId = groupNode.linkId(); !linkId.empty())
      {
        json["link_id"] = toQString(linkId);
      }
    },
    [&](mdl::EntityNode& entityNode) { addEntityDetail(json, entityNode, detail); },
    [&](mdl::BrushNode& brushNode) { addBrushDetail(json, brushNode, detail); },
    [&](mdl::PatchNode& patchNode) { addPatchDetail(json, patchNode); }));

  return json;
}

QJsonArray toJson(
  McpContext& context, const std::vector<mdl::Node*>& nodes, const Detail detail)
{
  auto result = QJsonArray{};
  for (auto* node : nodes)
  {
    result.append(toJson(context, *node, detail));
  }
  return result;
}

QJsonObject faceToJson(
  const mdl::BrushFace& face, const size_t faceIndex, const Detail detail)
{
  const auto uvAttributes = face.uvAttributes();

  auto json = QJsonObject{
    {"index", static_cast<int>(faceIndex)},
    {"material", toQString(face.materialName())},
    {"normal", toJson(face.normal())},
    {"center", toJson(face.center())},
    {"area", roundCoordinate(face.area())},
    {"selected", face.selected()},
    {"uv",
     QJsonObject{
       {"offset", toJson(uvAttributes.offset)},
       {"scale", toJson(uvAttributes.scale)},
       {"rotation", roundCoordinate(static_cast<double>(uvAttributes.rotation))},
     }},
  };

  const auto& surface = face.surfaceAttributes();
  if (surface.contents || surface.flags || surface.value)
  {
    auto surfaceJson = QJsonObject{};
    if (surface.contents)
    {
      surfaceJson["contents"] = *surface.contents;
    }
    if (surface.flags)
    {
      surfaceJson["flags"] = *surface.flags;
    }
    if (surface.value)
    {
      surfaceJson["value"] = roundCoordinate(static_cast<double>(*surface.value));
    }
    json["surface"] = surfaceJson;
  }

  if (detail == Detail::Full)
  {
    json["plane"] = toJson(face.boundary());
    json["vertices"] = toJson(face.vertexPositions());
  }

  return json;
}

QJsonObject faceHandleToJson(
  McpContext& context,
  mdl::BrushNode& brushNode,
  const size_t faceIndex,
  const Detail detail)
{
  auto json = faceToJson(brushNode.brush().face(faceIndex), faceIndex, detail);
  json["brush_id"] = static_cast<double>(context.idFor(brushNode));
  return json;
}

QJsonObject hitToJson(McpContext& context, const mdl::Hit& hit)
{
  auto json = QJsonObject{
    {"distance", roundCoordinate(hit.distance())},
    {"point", toJson(hit.hitPoint())},
  };

  if (auto* node = mdl::hitToNode(hit))
  {
    json["node"] = toJson(context, *node, Detail::Summary);
  }

  if (const auto faceHandle = mdl::hitToFaceHandle(hit))
  {
    json["face"] = faceHandleToJson(
      context, *faceHandle->node(), faceHandle->faceIndex(), Detail::Standard);
    json["normal"] = toJson(faceHandle->face().normal());
  }

  return json;
}

QJsonObject layerToJson(McpContext& context, mdl::LayerNode& layerNode)
{
  auto json = toJson(context, layerNode, Detail::Summary);
  json["object_count"] = static_cast<int>(layerNode.descendantCount());
  return json;
}

QJsonObject entityDefinitionToJson(
  const mdl::EntityDefinition& definition, const bool full)
{
  const auto type = mdl::getType(definition);

  auto json = QJsonObject{
    {"classname", toQString(definition.name)},
    {"type", type == mdl::EntityDefinitionType::Point ? "point" : "brush"},
    {"group", toQString(std::string{mdl::getGroupName(definition)})},
    {"description", toQString(definition.description)},
    {"usage_count", static_cast<int>(definition.usageCount())},
  };

  if (const auto* pointDefinition = mdl::getPointEntityDefinition(&definition))
  {
    json["bounds"] = toJson(pointDefinition->bounds);
  }

  if (!full)
  {
    json["property_count"] = static_cast<int>(definition.propertyDefinitions.size());
    return json;
  }

  json["color"] = toQString(definition.color.toString());

  auto properties = QJsonArray{};
  for (const auto& property : definition.propertyDefinitions)
  {
    auto propertyJson = QJsonObject{
      {"key", toQString(property.key)},
      {"short_description", toQString(property.shortDescription)},
      {"long_description", toQString(property.longDescription)},
      {"read_only", property.readOnly},
    };

    if (const auto defaultValue = mdl::PropertyDefinition::defaultValue(property))
    {
      propertyJson["default"] = toQString(*defaultValue);
    }

    std::visit(
      kdl::overload(
        [&](const mdl::PropertyValueTypes::String&) { propertyJson["type"] = "string"; },
        [&](const mdl::PropertyValueTypes::Boolean&) {
          propertyJson["type"] = "boolean";
        },
        [&](const mdl::PropertyValueTypes::Integer&) {
          propertyJson["type"] = "integer";
        },
        [&](const mdl::PropertyValueTypes::Float&) { propertyJson["type"] = "float"; },
        [&](const mdl::PropertyValueTypes::Origin&) { propertyJson["type"] = "origin"; },
        [&](const mdl::PropertyValueTypes::LinkSource&) {
          propertyJson["type"] = "link_source";
        },
        [&](const mdl::PropertyValueTypes::LinkTarget&) {
          propertyJson["type"] = "link_target";
        },
        [&](const mdl::PropertyValueTypes::Choice& choice) {
          propertyJson["type"] = "choice";
          auto options = QJsonArray{};
          for (const auto& option : choice.options)
          {
            options.append(QJsonObject{
              {"value", toQString(option.value)},
              {"description", toQString(option.description)},
            });
          }
          propertyJson["choices"] = options;
        },
        [&](const mdl::PropertyValueTypes::Flags& flags) {
          propertyJson["type"] = "flags";
          propertyJson["default"] = flags.defaultValue;
          auto options = QJsonArray{};
          for (const auto& flag : flags.flags)
          {
            options.append(QJsonObject{
              {"value", flag.value},
              {"short_description", toQString(flag.shortDescription)},
              {"long_description", toQString(flag.longDescription)},
              {"default", flags.isDefault(flag.value)},
            });
          }
          propertyJson["flags"] = options;
        },
        [&](const mdl::PropertyValueTypes::Input& input) {
          propertyJson["type"] = "input";
          propertyJson["parameter_type"] = toQString(toString(input.parameterType));
        },
        [&](const mdl::PropertyValueTypes::Output& output) {
          propertyJson["type"] = "output";
          propertyJson["parameter_type"] = toQString(toString(output.parameterType));
        },
        [&](const mdl::PropertyValueTypes::Color<RgbF>&) {
          propertyJson["type"] = "color";
        },
        [&](const mdl::PropertyValueTypes::Color<RgbB>&) {
          propertyJson["type"] = "color";
        },
        [&](const mdl::PropertyValueTypes::Color<Rgb>&) {
          propertyJson["type"] = "color";
        },
        [&](const mdl::PropertyValueTypes::Unknown&) {
          propertyJson["type"] = "unknown";
        }),
      property.valueType);

    properties.append(propertyJson);
  }
  json["properties"] = properties;

  return json;
}

QJsonObject selectionToJson(McpContext& context, mdl::Map& map, const Detail detail)
{
  const auto& selection = map.selection();

  auto json = QJsonObject{
    {"node_count", static_cast<int>(selection.nodes.size())},
    {"brush_count", static_cast<int>(selection.brushes.size())},
    {"entity_count", static_cast<int>(selection.entities.size())},
    {"group_count", static_cast<int>(selection.groups.size())},
    {"patch_count", static_cast<int>(selection.patches.size())},
    {"face_count", static_cast<int>(selection.brushFaces.size())},
  };

  if (const auto& bounds = map.selectionBounds())
  {
    json["bounds"] = toJson(*bounds);
  }

  json["nodes"] = toJson(context, selection.nodes, detail);

  if (!selection.brushFaces.empty())
  {
    auto faces = QJsonArray{};
    for (const auto& handle : selection.brushFaces)
    {
      faces.append(faceHandleToJson(context, *handle.node(), handle.faceIndex(), detail));
    }
    json["faces"] = faces;
  }

  return json;
}

} // namespace tb::mcp
