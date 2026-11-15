/*
 Copyright (C) 2026 Kristian Duske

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

#include "ql/QueryCompletion.h"

#include "base/ParserException.h"
#include "base/Result.h"
#include "el/Expression.h"
#include "el/ExpressionNode.h"
#include "el/ParseExpression.h"
#include "el/ParseMode.h"
#include "el/Parser.h"
#include "ql/EntityNodeLazyMap.h"
#include "ql/Query.h"
#include "ql/QueryDomainInference.h"

#include "kd/contracts.h"
#include "kd/flat_map.h"
#include "kd/ranges/concat_view.h"
#include "kd/ranges/to.h"
#include "kd/reflection_impl.h"
#include "kd/string_compare.h"
#include "kd/string_utils.h"
#include "kd/unpack.h"

#include <fmt/format.h>
#include <fmt/ranges.h>

#include <algorithm>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace tb::ql
{
namespace
{

// the range of the name that contains or touches `position`, or an empty range at
// `position` if there is no such name
std::tuple<size_t, size_t> nameRangeAt(const std::string_view text, const size_t position)
{
  auto start = position;
  while (start > 0 && el::isNameChar(text[start - 1]))
  {
    --start;
  }

  auto end = position;
  while (end < text.size() && el::isNameChar(text[end]))
  {
    ++end;
  }

  return {start, end};
}

struct CompletionToken
{
  el::ElToken::Type type;
  std::string data;
};

/**
 * Returns the tokens of `text`, the text before the name at the cursor.
 *
 * Returns nothing if a name appended to `text` wouldn't be a token of its own, such as
 * within a string or a comment, or if `text` can't be tokenized.
 */
std::optional<std::vector<CompletionToken>> tokenizeBeforeName(
  const std::string_view text)
{
  const auto textWithName = fmt::format("{}x", text);
  auto tokenizer = el::Tokenizer{textWithName, 1, 1};
  auto tokens = std::vector<CompletionToken>{};

  try
  {
    for (auto token = tokenizer.nextToken(); !token.hasType(el::ElToken::Eof);
         token = tokenizer.nextToken())
    {
      if (token.position() == text.size())
      {
        return tokens;
      }
      tokens.push_back({token.type(), token.data()});
    }
  }
  catch (const ParserException&)
  {
  }

  return std::nullopt;
}

/**
 * Returns the brackets that close the ones left open by the given tokens, innermost
 * first and separated by spaces, or nothing if a closing bracket doesn't match.
 */
std::optional<std::string> closingBrackets(const std::vector<CompletionToken>& tokens)
{
  auto closers = std::vector<std::string>{};
  for (const auto& token : tokens)
  {
    switch (token.type)
    {
    case el::ElToken::OParen:
      closers.emplace_back(")");
      break;
    case el::ElToken::OBracket:
      closers.emplace_back("]");
      break;
    case el::ElToken::OBrace:
      closers.emplace_back("}");
      break;
    case el::ElToken::DoubleOBrace:
      closers.emplace_back("}}");
      break;
    case el::ElToken::CParen:
    case el::ElToken::CBracket:
    case el::ElToken::CBrace:
    case el::ElToken::DoubleCBrace:
      if (closers.empty() || closers.back() != token.data)
      {
        return std::nullopt;
      }
      closers.pop_back();
      break;
    default:
      break;
    }
  }

  return fmt::format("{}", fmt::join(closers | std::views::reverse, " "));
}

/**
 * Returns the names in the chain of dot accesses that the given tokens end with, such as
 * `bounds` and `min` for `bounds.min.`. Returns nothing if the tokens don't end with a
 * dot, or if the chain doesn't begin with a name, as in `vec(0, 0, 0).x.`.
 */
std::vector<std::string> dotAccessNames(const std::vector<CompletionToken>& tokens)
{
  auto names = std::vector<std::string>{};
  auto i = tokens.size();
  while (i >= 2 && tokens[i - 1].type == el::ElToken::Dot
         && tokens[i - 2].type == el::ElToken::Name)
  {
    names.insert(names.begin(), tokens[i - 2].data);
    i -= 2;
  }

  return i == 0 || tokens[i - 1].type != el::ElToken::Dot ? names
                                                          : std::vector<std::string>{};
}

using KeyTypes = kdl::flat_map<std::string, el::ValueType>;

// only names can follow a dot, and the values of entity properties are strings
KeyTypes propertyKeyTypes(const std::vector<std::string>& propertyKeys)
{
  return propertyKeys | std::views::filter(el::isName)
         | std::views::transform(
           [](const auto& key) { return std::pair{key, el::ValueType::String}; })
         | kdl::ranges::to<kdl::flat_map>();
}

/**
 * Returns the keys of a value of the given type that is stored under the given name, and
 * the types of their values. The keys of a lazy map depend on what it represents, so they
 * are looked up by its name.
 */
KeyTypes keyTypes(
  const std::string& name,
  const el::ValueType type,
  const std::vector<std::string>& propertyKeys)
{
  switch (type)
  {
  case el::ValueType::Vec3:
    return KeyTypes{
      {"x", el::ValueType::Number},
      {"y", el::ValueType::Number},
      {"z", el::ValueType::Number},
    };
  case el::ValueType::BBox:
    return KeyTypes{
      {"min", el::ValueType::Vec3},
      {"max", el::ValueType::Vec3},
    };
  case el::ValueType::LazyMap:
    if (name == "entity")
    {
      return entityFieldTypes();
    }
    if (name == "properties")
    {
      return propertyKeyTypes(propertyKeys);
    }
    return KeyTypes{};
  default:
    return KeyTypes{};
  }
}

/**
 * Returns the keys of the value that the given chain of dot accesses refers to, which
 * begins with a field, or nothing if they are unknown.
 */
std::vector<std::string> dotAccessKeys(
  const std::vector<std::string>& names, const std::vector<std::string>& propertyKeys)
{
  auto keys =
    queryFields()
    | std::views::transform(kdl::unpack([](const auto& fieldName, const auto& field) {
        return std::pair{fieldName, field.valueType};
      }))
    | kdl::ranges::to<kdl::flat_map>();

  for (const auto& name : names)
  {
    const auto iKey = keys.find(name);
    if (iKey == keys.end())
    {
      return {};
    }
    keys = keyTypes(name, iKey->second, propertyKeys);
  }

  return keys.keys();
}

/**
 * Parses `text` followed by `word` and `closers`, which close the brackets left open in
 * `text`. If `word` completes a term, this succeeds exactly if `text` followed by `word`
 * is the beginning of a valid expression, since a bracket is the only construct that is
 * still open after a complete term.
 */
Result<el::ExpressionNode> parseWithWord(
  const std::string_view text,
  const std::string_view word,
  const std::string_view closers)
{
  return el::parseExpression(
    el::ParseMode::Strict, fmt::format("{}{} {}", text, word, closers));
}

// see parseQuery's doc comment for where type names don't need quotes
bool isTypeNamePosition(const std::string_view text, const std::string_view closers)
{
  // a type name is quoted if the query is the same as with a string in its place
  const auto withTypeName =
    parseWithWord(text, "brush", closers) | kdl::transform(quoteTypeNames);
  const auto withString =
    parseWithWord(text, R"("brush")", closers) | kdl::transform(quoteTypeNames);
  return withTypeName.is_success() && withString.is_success()
         && withTypeName.value() == withString.value();
}

// the names of the built-in functions that are usually called with the given notation
std::vector<std::string> builtinFunctionNames(const el::FunctionNotation notation)
{
  return el::builtinFunctions()
         | std::views::filter(kdl::unpack([&](const auto&, const auto& function) {
             return function.notation == notation;
           }))
         | std::views::keys | kdl::ranges::to<std::vector>();
}

// see completeQuery's doc comment for which words are offered where; `text` is the text
// before the name at the cursor
std::vector<std::string> completionWords(
  const std::string_view text, const std::vector<std::string>& propertyKeys)
{
  const auto tokens = tokenizeBeforeName(text);
  if (!tokens)
  {
    return {};
  }

  const auto closers = closingBrackets(*tokens);
  if (!closers)
  {
    return {};
  }

  if (const auto names = dotAccessNames(*tokens); !names.empty())
  {
    // any name can follow a dot, but which keys are useful depends on the value
    return parseWithWord(text, "x", *closers).is_success()
             ? dotAccessKeys(names, propertyKeys)
             : std::vector<std::string>{};
  }

  if (isTypeNamePosition(text, *closers))
  {
    return fullDomain() | std::views::transform([](const auto type) {
             return kdl::str_to_string(type);
           })
           | kdl::ranges::to<std::vector>();
  }

  auto words = std::vector<std::string>{};

  // unlike a name, which can also follow a dot or be the key of a map, a call can only
  // begin a term
  if (parseWithWord(text, "x()", *closers).is_success())
  {
    words = kdl::views::concat(
              queryFields() | std::views::keys,
              el::keywords(),
              builtinFunctionNames(el::FunctionNotation::Prefix))
            | kdl::ranges::to<std::vector>();
  }

  // `is` stands for any infix function
  if (parseWithWord(text, "is x", *closers).is_success())
  {
    const auto infixFunctionNames = builtinFunctionNames(el::FunctionNotation::Infix);
    words.insert(words.end(), infixFunctionNames.begin(), infixFunctionNames.end());
  }

  return words;
}

} // namespace

kdl_reflect_impl(QueryCompletion);

QueryCompletion completeQuery(
  const std::string_view inputText,
  const size_t cursorPosition,
  const std::vector<std::string>& propertyKeys)
{
  contract_pre(cursorPosition <= inputText.size());

  const auto [start, end] = nameRangeAt(inputText, cursorPosition);

  // a name can't begin with a digit
  if (start < end && !el::isNameStartChar(inputText[start]))
  {
    return {start, end, {}};
  }

  const auto prefix = inputText.substr(start, cursorPosition - start);
  const auto isPrefix = [&](const auto& word) {
    return kdl::ci::str_is_prefix(word, prefix);
  };

  auto words = completionWords(inputText.substr(0, start), propertyKeys)
               | std::views::filter(isPrefix) | kdl::ranges::to<std::vector>();
  std::ranges::sort(words, kdl::ci::string_less{});

  return {start, end, std::move(words)};
}

} // namespace tb::ql
