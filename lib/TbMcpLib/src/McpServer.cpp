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

#include "mcp/McpServer.h"

#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtDebug>

#include "mcp/McpArgs.h"
#include "mcp/McpError.h"
#include "mcp/McpJson.h"

namespace tb::mcp
{
namespace
{

/**
 * A single request line is capped so that a client that never sends a newline cannot grow
 * the buffer without bound. Batches of a few thousand commands stay well under this.
 */
constexpr int MaxRequestLength = 64 * 1024 * 1024;

} // namespace

McpServer::McpServer(ui::AppController& appController, QObject* parent)
  : QObject{parent}
  , m_registry{createCommandRegistry()}
  , m_context{appController}
{
  m_context.setCommandRegistry(&m_registry);
}

McpServer::~McpServer()
{
  removePortFile();
}

QString McpServer::portFilePath()
{
  return QDir{QStandardPaths::writableLocation(QStandardPaths::TempLocation)}.filePath(
    "trenchbroom-mcp.port");
}

bool McpServer::listen(const quint16 port)
{
  if (!m_tcpServer)
  {
    m_tcpServer = new QTcpServer{this};
    connect(m_tcpServer, &QTcpServer::newConnection, this, &McpServer::acceptConnection);
  }

  if (!m_tcpServer->listen(QHostAddress::LocalHost, port))
  {
    qWarning().noquote() << "TrenchBroom MCP server could not listen on port" << port
                         << ":" << m_tcpServer->errorString();
    return false;
  }

  writePortFile();

  qInfo().noquote() << "TrenchBroom MCP server listening on 127.0.0.1:"
                    << m_tcpServer->serverPort();
  return true;
}

namespace
{

/** True if something is already accepting connections on this loopback port. */
bool portIsLive(const quint16 port)
{
  auto probe = QTcpSocket{};
  probe.connectToHost(QHostAddress::LocalHost, port);
  const auto connected = probe.waitForConnected(150);
  probe.abort();
  return connected;
}

} // namespace

void McpServer::writePortFile() const
{
  const auto ours = m_tcpServer->serverPort();

  // The port file is shared by every instance, and a client with no port configured
  // follows it. A second editor must not redirect clients away from the first, but a file
  // left behind by an instance that was killed must not strand them either - so it is
  // claimed only when it is absent, already ours, or pointing at nothing.
  auto existing = QFile{portFilePath()};
  if (existing.exists() && existing.open(QIODevice::ReadOnly | QIODevice::Text))
  {
    auto ok = false;
    const auto recorded = existing.readAll().trimmed().toUShort(&ok);
    existing.close();

    if (ok && recorded != ours && portIsLive(recorded))
    {
      qInfo().noquote()
        << "Another TrenchBroom is serving MCP on port" << recorded
        << "- leaving it as the one clients find. This instance is on port" << ours
        << "; point a client at it explicitly to use it.";
      return;
    }
  }

  auto file = QFile{portFilePath()};
  if (file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
  {
    file.write(QByteArray::number(ours));
  }
  else
  {
    qWarning().noquote() << "TrenchBroom MCP server could not write" << portFilePath()
                         << "- clients will have to be told the port explicitly";
  }
}

void McpServer::removePortFile() const
{
  // Only clear the file if it still points at this instance; another editor may have
  // claimed it since.
  auto file = QFile{portFilePath()};
  if (file.open(QIODevice::ReadOnly | QIODevice::Text))
  {
    auto ok = false;
    const auto recorded = file.readAll().trimmed().toUShort(&ok);
    file.close();
    if (ok && m_tcpServer && recorded != m_tcpServer->serverPort())
    {
      return;
    }
  }
  QFile::remove(portFilePath());
}

quint16 McpServer::port() const
{
  return m_tcpServer ? m_tcpServer->serverPort() : quint16{0};
}

void McpServer::acceptConnection()
{
  while (auto* socket = m_tcpServer->nextPendingConnection())
  {
    m_buffers.insert(socket, QByteArray{});

    connect(
      socket, &QTcpSocket::readyRead, this, [this, socket]() { readFrom(*socket); });
    connect(socket, &QTcpSocket::disconnected, this, [this, socket]() {
      m_buffers.remove(socket);
      socket->deleteLater();
    });

    send(*socket, helloMessage());
  }
}

void McpServer::readFrom(QTcpSocket& socket)
{
  auto& buffer = m_buffers[&socket];
  buffer.append(socket.readAll());

  for (auto newline = buffer.indexOf('\n'); newline >= 0; newline = buffer.indexOf('\n'))
  {
    const auto line = buffer.left(newline);
    buffer.remove(0, newline + 1);

    if (!line.trimmed().isEmpty())
    {
      handleRequest(socket, line);
    }
  }

  if (buffer.size() > MaxRequestLength)
  {
    qWarning().noquote() << "TrenchBroom MCP server: request exceeds" << MaxRequestLength
                         << "bytes, closing connection";
    buffer.clear();
    socket.disconnectFromHost();
  }
}

void McpServer::handleRequest(QTcpSocket& socket, const QByteArray& line)
{
  auto parseError = QJsonParseError{};
  const auto document = QJsonDocument::fromJson(line, &parseError);

  auto response = QJsonObject{};

  if (parseError.error != QJsonParseError::NoError || !document.isObject())
  {
    response["id"] = QJsonValue::Null;
    response["ok"] = false;
    response["error"] =
      QStringLiteral("malformed request: %1").arg(parseError.errorString());
    send(socket, response);
    return;
  }

  const auto request = document.object();
  response["id"] = request.value("id");

  const auto name = toStdString(request.value("command").toString());
  if (name.empty())
  {
    response["ok"] = false;
    response["error"] = QStringLiteral("request has no \"command\"");
    send(socket, response);
    return;
  }

  const auto paramsValue = request.value("params");
  if (!paramsValue.isUndefined() && !paramsValue.isNull() && !paramsValue.isObject())
  {
    response["ok"] = false;
    response["error"] = QStringLiteral("\"params\" must be an object");
    send(socket, response);
    return;
  }

  const auto args = McpArgs{paramsValue.toObject()};

  try
  {
    response["result"] = m_registry.execute(m_context, name, args);
    response["ok"] = true;
  }
  catch (const McpError& e)
  {
    response["ok"] = false;
    response["error"] = QString::fromUtf8(e.what());
  }
  catch (const std::exception& e)
  {
    response["ok"] = false;
    response["error"] =
      QStringLiteral("%1 failed: %2").arg(toQString(name), QString::fromUtf8(e.what()));
  }

  send(socket, response);
}

void McpServer::send(QTcpSocket& socket, const QJsonObject& message)
{
  auto line = QJsonDocument{message}.toJson(QJsonDocument::Compact);
  line.append('\n');
  socket.write(line);
  socket.flush();
}

QJsonObject McpServer::helloMessage() const
{
  auto commands = QJsonArray{};
  for (const auto& info : m_registry.commands())
  {
    commands.append(QJsonObject{
      {"name", toQString(info.name)},
      {"summary", toQString(info.summary)},
      {"parameters", toQString(info.parameters)},
    });
  }

  return QJsonObject{
    {"type", "hello"},
    {"server", "trenchbroom"},
    {"protocol", ProtocolVersion},
    {"commands", commands},
  };
}

} // namespace tb::mcp
