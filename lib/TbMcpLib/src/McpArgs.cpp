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

#include "mcp/McpArgs.h"

#include "mcp/McpError.h"
#include "mcp/McpJson.h"

#include "kd/string_utils.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace tb::mcp
{

McpArgs::McpArgs(QJsonObject object, std::string path)
  : m_object{std::move(object)}
  , m_path{std::move(path)}
{
}

const QJsonObject& McpArgs::object() const
{
  return m_object;
}

bool McpArgs::has(const std::string& key) const
{
  const auto v = value(key);
  return !v.isUndefined() && !v.isNull();
}

std::vector<std::string> McpArgs::keys() const
{
  auto result = std::vector<std::string>{};
  for (const auto& key : m_object.keys())
  {
    result.push_back(toStdString(key));
  }
  return result;
}

double McpArgs::requireNumber(const std::string& key) const
{
  if (const auto result = optionalNumber(key))
  {
    return *result;
  }
  fail(key, "a number");
}

double McpArgs::number(const std::string& key, const double defaultValue) const
{
  return optionalNumber(key).value_or(defaultValue);
}

std::optional<double> McpArgs::optionalNumber(const std::string& key) const
{
  const auto v = value(key);
  if (v.isUndefined() || v.isNull())
  {
    return std::nullopt;
  }
  if (!v.isDouble())
  {
    fail(key, "a number");
  }
  return v.toDouble();
}

int McpArgs::requireInt(const std::string& key) const
{
  if (const auto result = optionalInt(key))
  {
    return *result;
  }
  fail(key, "an integer");
}

int McpArgs::integer(const std::string& key, const int defaultValue) const
{
  return optionalInt(key).value_or(defaultValue);
}

std::optional<int> McpArgs::optionalInt(const std::string& key) const
{
  const auto result = optionalNumber(key);
  if (!result)
  {
    return std::nullopt;
  }
  if (*result != std::floor(*result))
  {
    fail(key, "an integer");
  }
  return static_cast<int>(*result);
}

size_t McpArgs::count(const std::string& key, const size_t defaultValue) const
{
  const auto result = optionalInt(key);
  if (!result)
  {
    return defaultValue;
  }
  if (*result < 0)
  {
    fail(key, "a non-negative integer");
  }
  return static_cast<size_t>(*result);
}

bool McpArgs::boolean(const std::string& key, const bool defaultValue) const
{
  return optionalBoolean(key).value_or(defaultValue);
}

std::optional<bool> McpArgs::optionalBoolean(const std::string& key) const
{
  const auto v = value(key);
  if (v.isUndefined() || v.isNull())
  {
    return std::nullopt;
  }
  if (!v.isBool())
  {
    fail(key, "true or false");
  }
  return v.toBool();
}

std::string McpArgs::requireString(const std::string& key) const
{
  if (const auto result = optionalString(key))
  {
    return *result;
  }
  fail(key, "a string");
}

std::string McpArgs::string(const std::string& key, const std::string& defaultValue) const
{
  return optionalString(key).value_or(defaultValue);
}

std::optional<std::string> McpArgs::optionalString(const std::string& key) const
{
  const auto v = value(key);
  if (v.isUndefined() || v.isNull())
  {
    return std::nullopt;
  }
  if (!v.isString())
  {
    fail(key, "a string");
  }
  return toStdString(v.toString());
}

std::string McpArgs::requireEnum(
  const std::string& key, const std::vector<std::string>& allowed) const
{
  const auto result = requireString(key);
  if (std::find(allowed.begin(), allowed.end(), result) == allowed.end())
  {
    throwMcpError(
      "{}: expected one of [{}], got \"{}\"",
      pathOf(key),
      kdl::str_join(allowed, ", "),
      result);
  }
  return result;
}

std::string McpArgs::enumValue(
  const std::string& key,
  const std::vector<std::string>& allowed,
  const std::string& defaultValue) const
{
  return has(key) ? requireEnum(key, allowed) : defaultValue;
}

vm::vec3d McpArgs::requireVec3(const std::string& key) const
{
  if (!has(key))
  {
    fail(key, "a 3d vector [x, y, z]");
  }
  return vec3FromJson(value(key), pathOf(key));
}

vm::vec3d McpArgs::vec3(const std::string& key, const vm::vec3d& defaultValue) const
{
  return has(key) ? requireVec3(key) : defaultValue;
}

std::optional<vm::vec3d> McpArgs::optionalVec3(const std::string& key) const
{
  return has(key) ? std::optional{requireVec3(key)} : std::nullopt;
}

vm::vec2f McpArgs::requireVec2(const std::string& key) const
{
  if (!has(key))
  {
    fail(key, "a 2d vector [x, y]");
  }
  return vec2FromJson(value(key), pathOf(key));
}

std::optional<vm::vec2f> McpArgs::optionalVec2(const std::string& key) const
{
  return has(key) ? std::optional{requireVec2(key)} : std::nullopt;
}

vm::vec2d McpArgs::requireVec2d(const std::string& key) const
{
  if (!has(key))
  {
    fail(key, "a 2d point [x, y]");
  }
  return vec2dFromJson(value(key), pathOf(key));
}

vm::bbox3d McpArgs::requireBounds(const std::string& key) const
{
  if (!has(key))
  {
    fail(key, "a bounding box {min, max}, {origin, size} or {center, size}");
  }
  return boundsFromJson(value(key), pathOf(key));
}

std::optional<vm::bbox3d> McpArgs::optionalBounds(const std::string& key) const
{
  return has(key) ? std::optional{requireBounds(key)} : std::nullopt;
}

vm::axis::type McpArgs::axis(
  const std::string& key, const vm::axis::type defaultValue) const
{
  if (!has(key))
  {
    return defaultValue;
  }
  const auto name = requireEnum(key, {"x", "y", "z"});
  return name == "x" ? vm::axis::x : name == "y" ? vm::axis::y : vm::axis::z;
}

std::vector<vm::vec3d> McpArgs::vec3Array(const std::string& key) const
{
  auto result = std::vector<vm::vec3d>{};
  const auto array = requireArray(key);
  auto index = 0;
  for (const auto& element : array)
  {
    result.push_back(
      vec3FromJson(element, pathOf(key) + "[" + std::to_string(index++) + "]"));
  }
  return result;
}

std::vector<std::string> McpArgs::stringArray(const std::string& key) const
{
  if (!has(key))
  {
    return {};
  }

  // A bare string is accepted as a single-element array; it is a common slip and there is
  // no ambiguity in accepting it.
  const auto v = value(key);
  if (v.isString())
  {
    return {toStdString(v.toString())};
  }

  auto result = std::vector<std::string>{};
  for (const auto& element : requireArray(key))
  {
    if (!element.isString())
    {
      fail(key, "an array of strings");
    }
    result.push_back(toStdString(element.toString()));
  }
  return result;
}

std::vector<uint64_t> McpArgs::idArray(const std::string& key) const
{
  if (!has(key))
  {
    return {};
  }

  const auto v = value(key);
  if (v.isDouble())
  {
    return {static_cast<uint64_t>(v.toDouble())};
  }

  auto result = std::vector<uint64_t>{};
  for (const auto& element : requireArray(key))
  {
    if (!element.isDouble() || element.toDouble() < 0.0)
    {
      fail(key, "an array of node ids");
    }
    result.push_back(static_cast<uint64_t>(element.toDouble()));
  }
  return result;
}

std::vector<McpArgs> McpArgs::objectArray(const std::string& key) const
{
  if (!has(key))
  {
    return {};
  }

  auto result = std::vector<McpArgs>{};
  auto index = 0;
  for (const auto& element : requireArray(key))
  {
    if (!element.isObject())
    {
      fail(key, "an array of objects");
    }
    result.emplace_back(
      element.toObject(), pathOf(key) + "[" + std::to_string(index++) + "]");
  }
  return result;
}

QJsonArray McpArgs::requireArray(const std::string& key) const
{
  const auto v = value(key);
  if (!v.isArray())
  {
    fail(key, "an array");
  }
  return v.toArray();
}

std::optional<McpArgs> McpArgs::optionalObject(const std::string& key) const
{
  if (!has(key))
  {
    return std::nullopt;
  }
  return requireObject(key);
}

McpArgs McpArgs::requireObject(const std::string& key) const
{
  const auto v = value(key);
  if (!v.isObject())
  {
    fail(key, "an object");
  }
  return McpArgs{v.toObject(), pathOf(key)};
}

QJsonValue McpArgs::value(const std::string& key) const
{
  return m_object.value(toQString(key));
}

std::string McpArgs::pathOf(const std::string& key) const
{
  return m_path.empty() ? key : m_path + "." + key;
}

void McpArgs::fail(const std::string& key, const std::string& expected) const
{
  if (has(key))
  {
    throwMcpError("{}: expected {}", pathOf(key), expected);
  }
  throwMcpError("{}: required parameter is missing, expected {}", pathOf(key), expected);
}

} // namespace tb::mcp
