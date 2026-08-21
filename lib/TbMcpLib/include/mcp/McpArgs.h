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

#include <QJsonArray>
#include <QJsonObject>

#include "vm/bbox.h"
#include "vm/util.h"
#include "vm/vec.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace tb::mcp
{

/**
 * Typed, self-describing accessors for a command's parameter object. Every failure
 * reports the parameter name and what was expected, so a client can fix the call without
 * guessing.
 */
class McpArgs
{
private:
  QJsonObject m_object;
  std::string m_path;

public:
  explicit McpArgs(QJsonObject object, std::string path = {});

  const QJsonObject& object() const;
  bool has(const std::string& key) const;
  std::vector<std::string> keys() const;

  double requireNumber(const std::string& key) const;
  double number(const std::string& key, double defaultValue) const;
  std::optional<double> optionalNumber(const std::string& key) const;

  int requireInt(const std::string& key) const;
  int integer(const std::string& key, int defaultValue) const;
  std::optional<int> optionalInt(const std::string& key) const;
  size_t count(const std::string& key, size_t defaultValue) const;

  bool boolean(const std::string& key, bool defaultValue) const;
  std::optional<bool> optionalBoolean(const std::string& key) const;

  std::string requireString(const std::string& key) const;
  std::string string(const std::string& key, const std::string& defaultValue) const;
  std::optional<std::string> optionalString(const std::string& key) const;

  /** Returns the value of an enumerated parameter, validated against `allowed`. */
  std::string requireEnum(
    const std::string& key, const std::vector<std::string>& allowed) const;
  std::string enumValue(
    const std::string& key,
    const std::vector<std::string>& allowed,
    const std::string& defaultValue) const;

  vm::vec3d requireVec3(const std::string& key) const;
  vm::vec3d vec3(const std::string& key, const vm::vec3d& defaultValue) const;
  std::optional<vm::vec3d> optionalVec3(const std::string& key) const;

  vm::vec2f requireVec2(const std::string& key) const;
  std::optional<vm::vec2f> optionalVec2(const std::string& key) const;

  /** The same, in double precision, for geometry that is laid out in world units. */
  vm::vec2d requireVec2d(const std::string& key) const;

  vm::bbox3d requireBounds(const std::string& key) const;
  std::optional<vm::bbox3d> optionalBounds(const std::string& key) const;

  /** Parses "x", "y" or "z" into a vm::axis::type. */
  vm::axis::type axis(const std::string& key, vm::axis::type defaultValue) const;

  std::vector<vm::vec3d> vec3Array(const std::string& key) const;
  std::vector<std::string> stringArray(const std::string& key) const;
  std::vector<uint64_t> idArray(const std::string& key) const;
  std::vector<McpArgs> objectArray(const std::string& key) const;

  QJsonArray requireArray(const std::string& key) const;
  std::optional<McpArgs> optionalObject(const std::string& key) const;
  McpArgs requireObject(const std::string& key) const;

private:
  QJsonValue value(const std::string& key) const;
  std::string pathOf(const std::string& key) const;
  [[noreturn]] void fail(const std::string& key, const std::string& expected) const;
};

} // namespace tb::mcp
