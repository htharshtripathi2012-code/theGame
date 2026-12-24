#include "backend.h"

#include <algorithm>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkInterface>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QSysInfo>
#include <QUrl>
#include <cmath>
#include <limits>
#include <utility>

namespace {

QByteArray corsHeadersForRequest(const QByteArray &request) {
    QByteArray origin;
    for (const QByteArray &line : request.split('\n')) {
        if (line.left(7).toLower() == "origin:") {
            origin = line.mid(line.indexOf(':') + 1).trimmed();
            break;
        }
    }
    if (origin.isEmpty())
        return {};

    const QUrl url(QString::fromUtf8(origin));
    if (!url.isValid() || url.scheme() != "http")
        return {};

    const QString host = url.host().toLower();
    bool local = host == "localhost" || host.endsWith(".localhost") || host.endsWith(".local");
    QHostAddress address;
    if (!local && address.setAddress(host) && address.protocol() == QAbstractSocket::IPv4Protocol) {
        bool ok = false;
        const quint32 ipv4 = address.toIPv4Address(&ok);
        local = address.isLoopback()
                || (ok && ((ipv4 & 0xff000000U) == 0x0a000000U
                           || (ipv4 & 0xfff00000U) == 0xac100000U
                           || (ipv4 & 0xffff0000U) == 0xc0a80000U
                           || (ipv4 & 0xffff0000U) == 0xa9fe0000U));
    }
    if (!local)
        return {};

    return "Access-Control-Allow-Origin: " + origin + "\r\n"
           "Vary: Origin\r\n";
}

QByteArray headerValue(const QByteArray &headers, const QByteArray &name) {
    for (const QByteArray &line : headers.split('\n')) {
        const qsizetype colon = line.indexOf(':');
        if (colon >= 0 && line.left(colon).trimmed().compare(name, Qt::CaseInsensitive) == 0)
            return line.mid(colon + 1).trimmed();
    }
    return {};
}

QJsonObject parseJsonObject(const QByteArray &body, bool *ok) {
    const QJsonDocument document = QJsonDocument::fromJson(body);
    *ok = document.isObject();
    return *ok ? document.object() : QJsonObject();
}

bool jsonInteger(const QJsonValue &value, int *number) {
    const double raw = value.toDouble(-1);
    if (!value.isDouble() || !std::isfinite(raw) || std::floor(raw) != raw
        || raw < std::numeric_limits<int>::min() || raw > std::numeric_limits<int>::max())
        return false;
    *number = static_cast<int>(raw);
    return true;
}

QByteArray jsonBytes(const QJsonObject &object) {
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QString randomToken() {
    QString token;
    for (int i = 0; i < 4; ++i)
        token += QString::number(QRandomGenerator::system()->generate64(), 16).rightJustified(16, '0');
    return token;
}

QByteArray pinHash(const QByteArray &salt, const QString &pin) {
    return QCryptographicHash::hash(salt + pin.toUtf8(), QCryptographicHash::Sha256);
}

QJsonArray numbersToJson(const QList<int> &numbers) {
    QJsonArray array;
    for (int number : numbers)
        array.append(number);
    return array;
}

} // namespace

Backend::Backend(QObject *parent) : QObject(parent) {
    connect(&m_server, &QTcpServer::newConnection, this, &Backend::acceptConnections);
    if (initializeStore())
        restoreActiveGame();
}

Backend::~Backend() {
    m_server.close();
}

bool Backend::initializeStore() {
    QString path = qEnvironmentVariable("BINGO_DB_PATH");
    if (path.isEmpty()) {
        const QString appData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        if (appData.isEmpty()) {
            m_error = "Could not find a writable application data directory.";
            return false;
        }
        path = appData + "/bingo.sqlite";
    }
    m_storeReady = m_store.open(path, &m_error);
    return m_storeReady;
}

bool Backend::restoreActiveGame() {
    SavedGame saved;
    bool found = false;
    if (!m_store.loadActiveGame(&saved, &found, &m_error))
        return false;
    if (!found)
        return true;

    m_gameId = saved.id;
    m_minimum = saved.minimum;
    m_maximum = saved.maximum;
    m_useLetters = saved.useLetters;
    m_totalCount = m_maximum - m_minimum + 1;
    m_remaining = saved.remaining;
    m_called = saved.called;
    m_pinSalt = saved.pinSalt;
    m_pinHash = saved.pinHash;
    if (m_minimum < 1 || m_maximum < m_minimum || m_maximum > 999
        || m_pinSalt.isEmpty() || m_pinHash.isEmpty()) {
        m_error = "The saved game has invalid settings.";
        return false;
    }
    QSet<int> knownNumbers;
    for (int number : std::as_const(m_called)) {
        if (number < m_minimum || number > m_maximum || knownNumbers.contains(number)) {
            m_error = "The saved draw history is invalid.";
            return false;
        }
        knownNumbers.insert(number);
    }
    for (int number : std::as_const(m_remaining)) {
        if (number < m_minimum || number > m_maximum || knownNumbers.contains(number)) {
            m_error = "The saved draw history is invalid.";
            return false;
        }
        knownNumbers.insert(number);
    }
    if (knownNumbers.size() != m_totalCount) {
        m_error = "The saved draw history is incomplete.";
        return false;
    }
    if (!m_called.isEmpty())
        m_currentLabel = formatNumber(m_called.last());
    if (m_called.size() > 1)
        m_previousLabel = formatNumber(m_called.at(m_called.size() - 2));

    const QString host = qEnvironmentVariable("BINGO_HOST", "0.0.0.0");
    QHostAddress bindAddress;
    if (!bindAddress.setAddress(host) || bindAddress.protocol() != QAbstractSocket::IPv4Protocol) {
        m_error = "BINGO_HOST must be an IPv4 address.";
        return false;
    }
    int port = 33169;
    if (qEnvironmentVariableIsSet("BINGO_PORT")) {
        bool ok = false;
        port = qEnvironmentVariable("BINGO_PORT").toInt(&ok);
        if (!ok || port < 1 || port > 65535) {
            m_error = "BINGO_PORT must be a port number from 1 to 65535.";
            return false;
        }
    }
    m_bindAddress = bindAddress;
    if (!m_server.listen(m_bindAddress, quint16(port))) {
        m_error = "Could not resume the saved game: " + m_server.errorString();
        return false;
    }
    updateClientUrls();
    m_sessionStarted = true;
    emit sessionStartedChanged();
    emit gameChanged();
    return true;
}

QString Backend::formatNumber(int number) const {
    if (!m_useLetters || m_totalCount <= 0 || number < m_minimum || number > m_maximum)
        return QString::number(number);

    static const QString letters = "BINGO";
    const int bucket = qMin(4, ((number - m_minimum) * letters.size()) / m_totalCount);
    return QString("%1 %2").arg(letters.at(bucket)).arg(number);
}

bool Backend::startSession(int minimum, int maximum, bool useLetters, const QString &adminPin) {
    const QString pin = adminPin.trimmed();
    if (minimum < 1 || maximum < minimum || maximum > 999) {
        m_error = "Choose a range from 1 to 999.";
        emit errorChanged();
        return false;
    }
    if (pin.isEmpty() || pin.size() > 64) {
        m_error = "Choose an admin PIN between 1 and 64 characters.";
        emit errorChanged();
        return false;
    }
    if (!m_storeReady) {
        emit errorChanged();
        return false;
    }

    const QString host = qEnvironmentVariable("BINGO_HOST", "0.0.0.0");
    QHostAddress bindAddress;
    if (!bindAddress.setAddress(host) || bindAddress.protocol() != QAbstractSocket::IPv4Protocol) {
        m_error = "BINGO_HOST must be an IPv4 address.";
        emit errorChanged();
        return false;
    }
    int port = 33169;
    if (qEnvironmentVariableIsSet("BINGO_PORT")) {
        bool ok = false;
        port = qEnvironmentVariable("BINGO_PORT").toInt(&ok);
        if (!ok || port < 1 || port > 65535) {
            m_error = "BINGO_PORT must be a port number from 1 to 65535.";
            emit errorChanged();
            return false;
        }
    }

    if (m_gameId != 0)
        stopSession();
    if (m_gameId != 0 || m_sessionStarted) {
        emit errorChanged();
        return false;
    }

    m_bindAddress = bindAddress;
    if (!m_server.listen(m_bindAddress, quint16(port))) {
        m_error = m_server.errorString();
        emit errorChanged();
        return false;
    }

    m_minimum = minimum;
    m_maximum = maximum;
    m_useLetters = useLetters;
    m_totalCount = maximum - minimum + 1;
    m_remaining.clear();
    m_called.clear();
    for (int number = minimum; number <= maximum; ++number)
        m_remaining.append(number);
    for (int i = m_remaining.size() - 1; i > 0; --i) {
        const int swapIndex = QRandomGenerator::global()->bounded(i + 1);
        std::swap(m_remaining[i], m_remaining[swapIndex]);
    }

    m_pinSalt = QByteArray::fromHex(randomToken().toLatin1().left(32));
    m_pinHash = pinHash(m_pinSalt, pin);
    SavedGame saved;
    saved.minimum = minimum;
    saved.maximum = maximum;
    saved.useLetters = useLetters;
    saved.remaining = m_remaining;
    saved.pinSalt = m_pinSalt;
    saved.pinHash = m_pinHash;
    if (!m_store.createGame(saved, &m_gameId, &m_error)) {
        m_server.close();
        m_remaining.clear();
        m_totalCount = 0;
        emit errorChanged();
        return false;
    }

    m_error.clear();
    m_currentLabel.clear();
    m_previousLabel.clear();
    m_adminTokens.clear();
    updateClientUrls();
    m_sessionStarted = true;
    emit sessionStartedChanged();
    emit gameChanged();
    emit errorChanged();
    return true;
}

bool Backend::drawNumber() {
    if (!m_sessionStarted || m_remaining.isEmpty())
        return false;

    SavedGame saved;
    saved.id = m_gameId;
    saved.remaining = m_remaining.mid(1);
    saved.called = m_called;
    saved.called.append(m_remaining.first());
    QString error;
    if (!m_store.updateGame(saved, &error)) {
        m_error = error;
        emit errorChanged();
        return false;
    }

    m_previousLabel = m_currentLabel;
    m_called = saved.called;
    m_currentLabel = formatNumber(m_remaining.takeFirst());
    m_error.clear();
    emit gameChanged();
    emit errorChanged();
    broadcastState();
    return true;
}

void Backend::stopSession() {
    if (m_gameId != 0) {
        QString error;
        if (!m_store.endGame(m_gameId, &error)) {
            m_error = error;
            emit errorChanged();
            return;
        }
    }

    const bool wasStarted = m_sessionStarted;
    m_server.close();
    for (QTcpSocket *socket : std::as_const(m_publicEventClients)) {
        socket->disconnect(this);
        socket->disconnectFromHost();
        socket->deleteLater();
    }
    for (QTcpSocket *socket : std::as_const(m_adminEventClients)) {
        socket->disconnect(this);
        socket->disconnectFromHost();
        socket->deleteLater();
    }
    m_publicEventClients.clear();
    m_adminEventClients.clear();
    m_remaining.clear();
    m_called.clear();
    m_clientUrls.clear();
    m_currentLabel.clear();
    m_previousLabel.clear();
    m_pinSalt.clear();
    m_pinHash.clear();
    m_adminTokens.clear();
    m_totalCount = 0;
    m_gameId = 0;
    m_sessionStarted = false;
    m_error.clear();
    if (wasStarted)
        emit sessionStartedChanged();
    emit gameChanged();
    emit errorChanged();
}

bool Backend::updateClientUrls() {
    m_clientUrls.clear();
    const QString portText = QString::number(m_server.serverPort());
    QString hostname = QSysInfo::machineHostName().trimmed();
    if (!hostname.isEmpty() && hostname.compare("localhost", Qt::CaseInsensitive) != 0) {
        if (!hostname.contains('.'))
            hostname += ".local";
        m_clientUrls.append("http://" + hostname + ":" + portText);
    }
    if (m_bindAddress == QHostAddress::AnyIPv4) {
        for (const QHostAddress &address : QNetworkInterface::allAddresses()) {
            if (address.protocol() == QAbstractSocket::IPv4Protocol && !address.isLoopback()
                && address != QHostAddress::AnyIPv4) {
                const QString url = "http://" + address.toString() + ":" + portText;
                if (!m_clientUrls.contains(url))
                    m_clientUrls.append(url);
            }
        }
    } else {
        const QString url = "http://" + m_bindAddress.toString() + ":" + portText;
        if (!m_clientUrls.contains(url))
            m_clientUrls.append(url);
    }
    return true;
}

bool Backend::authenticateAdmin(const QByteArray &request) const {
    const QString token = cookieValue(request, "bingo_admin");
    return !token.isEmpty() && m_adminTokens.contains(token);
}

QString Backend::cookieValue(const QByteArray &request, const QByteArray &name) const {
    const QByteArray cookieHeader = headerValue(request, "Cookie");
    for (const QByteArray &part : cookieHeader.split(';')) {
        const qsizetype equals = part.indexOf('=');
        if (equals >= 0 && part.left(equals).trimmed() == name)
            return QString::fromLatin1(part.mid(equals + 1).trimmed());
    }
    return {};
}

bool Backend::findPlayer(const QByteArray &request, QJsonObject *player, QString *error) {
    const QString token = cookieValue(request, "bingo_player");
    if (token.isEmpty()) {
        *error = "Player session not found. Join this game first.";
        return false;
    }
    const QString tokenHash = QString::fromLatin1(
        QCryptographicHash::hash(token.toLatin1(), QCryptographicHash::Sha256).toHex());
    if (!m_store.findPlayer(tokenHash, m_gameId, player, error))
        return false;
    if (player->isEmpty()) {
        *error = "Player session not found. Join this game first.";
        return false;
    }
    return true;
}

QJsonArray Backend::newPlayerCard() const {
    QJsonArray card;
    for (int i = 0; i < 25; ++i)
        card.append(0);
    for (int column = 0; column < 5; ++column) {
        QList<int> numbers;
        const int first = column * 15 + 1;
        for (int number = first; number < first + 15; ++number)
            numbers.append(number);
        for (int i = numbers.size() - 1; i > 0; --i) {
            const int swapIndex = QRandomGenerator::global()->bounded(i + 1);
            std::swap(numbers[i], numbers[swapIndex]);
        }
        for (int row = 0; row < 5; ++row) {
            if (column == 2 && row == 2)
                continue;
            card.replace(row * 5 + column, numbers.takeFirst());
        }
    }
    return card;
}

bool Backend::checkClaim(const QJsonObject &player, QJsonObject *claim, QString *error) const {
    const QJsonArray card = player.value("card").toArray();
    const QJsonArray markedArray = player.value("marks").toArray();
    QSet<int> marks;
    for (const QJsonValue &value : markedArray)
        marks.insert(value.toInt());
    const QSet<int> called(m_called.cbegin(), m_called.cend());

    QJsonArray markedNumbers;
    QJsonArray calledMarks;
    QJsonArray uncalledMarks;
    QList<int> sortedMarks = marks.values();
    std::sort(sortedMarks.begin(), sortedMarks.end());
    for (int number : sortedMarks) {
        markedNumbers.append(number);
        (called.contains(number) ? calledMarks : uncalledMarks).append(number);
    }

    QList<QPair<QString, QList<int>>> patterns;
    for (int row = 0; row < 5; ++row) {
        QList<int> line;
        for (int column = 0; column < 5; ++column)
            line.append(row * 5 + column);
        patterns.append({"row-" + QString::number(row), line});
    }
    for (int column = 0; column < 5; ++column) {
        QList<int> line;
        for (int row = 0; row < 5; ++row)
            line.append(row * 5 + column);
        patterns.append({"column-" + QString::number(column), line});
    }
    QList<int> diagonalA, diagonalB;
    for (int i = 0; i < 5; ++i) {
        diagonalA.append(i * 5 + i);
        diagonalB.append(i * 5 + 4 - i);
    }
    patterns.append({"diagonal-main", diagonalA});
    patterns.append({"diagonal-anti", diagonalB});

    const QSet<QString> lockedPatterns = m_store.winningPatterns(m_gameId, error);
    if (!error->isEmpty())
        return false;
    QJsonArray markedLines;
    QJsonArray winningLines;
    QJsonArray winningPatternKeys;
    bool completedPatternWasAlreadyWon = false;
    for (const auto &pattern : patterns) {
        bool allMarked = true;
        bool allCalled = true;
        QJsonArray numbers;
        for (int index : pattern.second) {
            const int number = card.at(index).toInt();
            if (number == 0)
                continue;
            numbers.append(number);
            allMarked = allMarked && marks.contains(number);
            allCalled = allCalled && called.contains(number);
        }
        if (allMarked) {
            markedLines.append(numbers);
            if (allCalled) {
                if (lockedPatterns.contains(pattern.first)) {
                    completedPatternWasAlreadyWon = true;
                } else {
                    winningLines.append(numbers);
                    winningPatternKeys.append(pattern.first);
                }
            }
        }
    }

    *claim = {
        {"nickname", player.value("nickname")},
        {"card", card},
        {"marks", markedNumbers},
        {"calledMarks", calledMarks},
        {"uncalledMarks", uncalledMarks},
        {"markedLines", markedLines},
        {"winningLines", winningLines},
        {"winningPatterns", winningPatternKeys},
        {"calledNumbers", numbersToJson(m_called)},
        {"valid", !winningLines.isEmpty()},
        {"reason", winningLines.isEmpty()
                               ? completedPatternWasAlreadyWon
                                     ? "The completed pattern has already been won."
                                     : "No fully marked line has all its numbers in the draw history."
                               : "At least one available fully marked line matches the draw history."}
    };
    return true;
}

void Backend::acceptConnections() {
    while (m_server.hasPendingConnections()) {
        QTcpSocket *socket = m_server.nextPendingConnection();
        socket->setParent(this);
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] { readRequest(socket); });
        connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
            m_publicEventClients.removeAll(socket);
            m_adminEventClients.removeAll(socket);
            socket->deleteLater();
        });
    }
}

void Backend::readRequest(QTcpSocket *socket) {
    if (socket->property("requestHandled").toBool())
        return;

    QByteArray request = socket->property("requestBuffer").toByteArray() + socket->readAll();
    const qsizetype headerEnd = request.indexOf("\r\n\r\n");
    if (headerEnd < 0) {
        if (request.size() > 8192) {
            socket->setProperty("requestHandled", true);
            respond(socket, 413, "Payload Too Large", "text/plain; charset=utf-8", "Request headers too large");
        } else {
            socket->setProperty("requestBuffer", request);
        }
        return;
    }

    const QByteArray headers = request.left(headerEnd + 2);
    bool contentLengthOk = true;
    const QByteArray lengthHeader = headerValue(headers, "Content-Length");
    const int contentLength = lengthHeader.isEmpty() ? 0 : lengthHeader.toInt(&contentLengthOk);
    if (!contentLengthOk || contentLength < 0) {
        socket->setProperty("requestHandled", true);
        respond(socket, 400, "Bad Request", "text/plain; charset=utf-8", "Invalid Content-Length");
        return;
    }
    if (contentLength > 65536 || headerEnd > 8192) {
        socket->setProperty("requestHandled", true);
        respond(socket, 413, "Payload Too Large", "text/plain; charset=utf-8", "Request too large");
        return;
    }
    const qsizetype bodyStart = headerEnd + 4;
    if (request.size() < bodyStart + contentLength) {
        socket->setProperty("requestBuffer", request);
        return;
    }
    socket->setProperty("requestHandled", true);
    handleRequest(socket, request.left(bodyStart), request.mid(bodyStart, contentLength));
}

void Backend::handleRequest(QTcpSocket *socket, const QByteArray &request, const QByteArray &body) {
    const QByteArray corsHeaders = corsHeadersForRequest(request);
    const QByteArray requestLine = request.left(request.indexOf("\r\n"));
    const QList<QByteArray> parts = requestLine.split(' ');
    if (parts.size() < 2) {
        respond(socket, 400, "Bad Request", "text/plain; charset=utf-8", "Invalid request", corsHeaders);
        return;
    }
    if (parts[0] == "OPTIONS") {
        const QByteArray response = "HTTP/1.1 204 No Content\r\n" + corsHeaders
                                    + "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
                                      "Access-Control-Allow-Headers: Content-Type\r\n"
                                      "Access-Control-Max-Age: 600\r\n"
                                      "Content-Length: 0\r\n"
                                      "Connection: close\r\n\r\n";
        socket->write(response);
        socket->disconnectFromHost();
        return;
    }
    if (parts[0] != "GET" && parts[0] != "POST") {
        respond(socket, 405, "Method Not Allowed", "text/plain; charset=utf-8", "Only GET and POST are supported",
                corsHeaders);
        return;
    }

    const QUrl url = QUrl::fromEncoded(parts[1]);
    const QByteArray path = url.path().toUtf8();
    const bool admin = authenticateAdmin(request);
    auto servePage = [&](const QString &resource, const QByteArray &extraHeaders = QByteArray()) {
        QFile page(resource);
        if (!page.open(QIODevice::ReadOnly)) {
            respond(socket, 500, "Internal Server Error", "text/plain; charset=utf-8",
                    "The page could not be loaded", corsHeaders);
            return;
        }
        respond(socket, 200, "OK", "text/html; charset=utf-8", page.readAll(), corsHeaders, extraHeaders);
    };
    auto sendJson = [&](int status, const QByteArray &reason, const QJsonObject &object,
                        const QByteArray &extraHeaders = QByteArray()) {
        respond(socket, status, reason, "application/json; charset=utf-8", jsonBytes(object), corsHeaders,
                extraHeaders);
    };

    if (parts[0] == "POST" && path == "/admin-login") {
        bool jsonOk = false;
        const QJsonObject credentials = parseJsonObject(body, &jsonOk);
        if (!jsonOk || !credentials.value("pin").isString()) {
            sendJson(400, "Bad Request", {{"error", "A valid PIN is required."}});
            return;
        }
        const QString remote = socket->peerAddress().toString();
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const QPair<int, qint64> attempt = m_loginAttempts.value(remote);
        if (attempt.second > now) {
            sendJson(429, "Too Many Requests", {{"error", "Too many attempts. Wait before trying again."}});
            return;
        }
        const QString pin = credentials.value("pin").toString().trimmed();
        if (!m_sessionStarted || pinHash(m_pinSalt, pin) != m_pinHash) {
            QPair<int, qint64> updated = attempt;
            ++updated.first;
            if (updated.first >= 5) {
                updated.first = 0;
                updated.second = now + 30000;
            }
            m_loginAttempts.insert(remote, updated);
            sendJson(401, "Unauthorized", {{"error", "The PIN is incorrect."}});
            return;
        }
        m_loginAttempts.remove(remote);
        const QString token = randomToken();
        m_adminTokens.insert(token);
        const QString next = credentials.value("next").toString();
        const QString redirect = next == "/" ? "/" : "/admin";
        const QByteArray cookie = "Set-Cookie: bingo_admin=" + token.toLatin1()
                                  + "; Path=/; HttpOnly; SameSite=Strict\r\n";
        sendJson(200, "OK", {{"redirect", redirect}}, cookie);
        return;
    }

    if (parts[0] == "GET" && path == "/login") {
        servePage(":/login.html", "Cache-Control: no-store\r\n");
        return;
    }
    if (parts[0] == "GET" && path == "/play") {
        servePage(":/play.html", "Cache-Control: no-store\r\n");
        return;
    }
    if (parts[0] == "GET" && path == "/") {
        servePage(":/client.html", "Cache-Control: no-store\r\n");
        return;
    }
    if (parts[0] == "GET" && path == "/admin") {
        if (!admin) {
            respond(socket, 302, "Found", "text/plain; charset=utf-8", "Admin PIN required",
                    corsHeaders, "Location: /login?next=%2Fadmin\r\n");
            return;
        }
        servePage(":/admin.html", "Cache-Control: no-store\r\n");
        return;
    }
    if (parts[0] == "GET" && (path == "/events" || path == "/admin-events")) {
        if (path == "/admin-events" && !admin) {
            respond(socket, 401, "Unauthorized", "application/json; charset=utf-8",
                    "{\"error\":\"Admin PIN required.\"}", corsHeaders);
            return;
        }
        socket->write("HTTP/1.1 200 OK\r\n"
                      "Content-Type: text/event-stream; charset=utf-8\r\n"
                      "Cache-Control: no-store, no-cache, must-revalidate\r\n"
                      "Connection: keep-alive\r\n"
                      "X-Accel-Buffering: no\r\n"
                      + corsHeaders + "\r\n");
        if (path == "/events") {
            m_publicEventClients.append(socket);
            sendPublicState(socket);
        } else {
            m_adminEventClients.append(socket);
            sendAdminState(socket);
        }
        return;
    }

    if (parts[0] == "POST" && path == "/draw") {
        if (!admin) {
            sendJson(401, "Unauthorized", {{"error", "Admin PIN required."}});
            return;
        }
        if (!m_sessionStarted || m_remaining.isEmpty()) {
            sendJson(409, "Conflict", {{"error", "No numbers remain to call."}});
            return;
        }
        if (!drawNumber()) {
            sendJson(500, "Internal Server Error",
                     {{"error", m_error.isEmpty() ? "Could not draw the next number." : m_error}});
            return;
        }
        sendJson(200, "OK", {{"current", m_currentLabel}});
        return;
    }

    if (parts[0] == "POST" && path == "/join") {
        if (!m_sessionStarted) {
            sendJson(409, "Conflict", {{"error", "There is no active game."}});
            return;
        }
        if (!playerCardsAvailable()) {
            sendJson(409, "Conflict", {{"error", "Player cards require a game with numbers 1 through 75."}});
            return;
        }
        bool jsonOk = false;
        const QJsonObject requestObject = parseJsonObject(body, &jsonOk);
        const QString nickname = requestObject.value("nickname").toString().trimmed();
        if (!jsonOk || nickname.isEmpty() || nickname.size() > 40) {
            sendJson(400, "Bad Request", {{"error", "Enter a nickname from 1 to 40 characters."}});
            return;
        }

        QJsonObject player;
        QString error;
        if (!findPlayer(request, &player, &error)) {
            if (!error.startsWith("Player session not found")) {
                sendJson(500, "Internal Server Error", {{"error", error}});
                return;
            }
            QString token;
            bool created = false;
            for (int attempt = 0; attempt < 8 && !created; ++attempt) {
                token = randomToken();
                const QString tokenHash = QString::fromLatin1(
                    QCryptographicHash::hash(token.toLatin1(), QCryptographicHash::Sha256).toHex());
                const QJsonArray card = newPlayerCard();
                qint64 playerId = 0;
                if (m_store.createPlayer(m_gameId, nickname, tokenHash, card, &playerId, &error)) {
                    player = {{"id", playerId}, {"nickname", nickname}, {"card", card}, {"marks", QJsonArray()}};
                    created = true;
                }
            }
            if (!created) {
                sendJson(500, "Internal Server Error", {{"error", error}});
                return;
            }
            const QByteArray cookie = "Set-Cookie: bingo_player=" + token.toLatin1()
                                      + "; Path=/; HttpOnly; SameSite=Strict; Max-Age=2592000\r\n"
                                      "Cache-Control: no-store\r\n";
            broadcastState();
            sendJson(200, "OK", player, cookie);
            return;
        }
        if (player.value("active").toBool()) {
            if (!m_store.touchPlayer(player.value("id").toInteger(), &error)) {
                sendJson(500, "Internal Server Error", {{"error", error}});
                return;
            }
            player.insert("lastActiveAt", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
        }
        broadcastState();
        sendJson(200, "OK", player, "Cache-Control: no-store\r\n");
        return;
    }

    if (parts[0] == "GET" && path == "/player-state") {
        if (!m_sessionStarted || !playerCardsAvailable()) {
            sendJson(409, "Conflict", {{"error", "Player cards require an active 1–75 game."}});
            return;
        }
        QJsonObject player;
        QString error;
        if (!findPlayer(request, &player, &error)) {
            const int status = error.startsWith("Player session not found") ? 401 : 500;
            sendJson(status, status == 401 ? "Unauthorized" : "Internal Server Error", {{"error", error}});
            return;
        }
        if (player.value("active").toBool()) {
            if (!m_store.touchPlayer(player.value("id").toInteger(), &error)) {
                sendJson(500, "Internal Server Error", {{"error", error}});
                return;
            }
            player.insert("lastActiveAt", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
            broadcastState();
        }
        sendJson(200, "OK", player, "Cache-Control: no-store\r\n");
        return;
    }

    if (parts[0] == "POST" && (path == "/leave" || path == "/resume" || path == "/presence")) {
        if (!m_sessionStarted || !playerCardsAvailable()) {
            sendJson(409, "Conflict", {{"error", "There is no active 1–75 game."}});
            return;
        }
        QJsonObject player;
        QString error;
        if (!findPlayer(request, &player, &error)) {
            const int status = error.startsWith("Player session not found") ? 401 : 500;
            sendJson(status, status == 401 ? "Unauthorized" : "Internal Server Error", {{"error", error}});
            return;
        }

        const qint64 playerId = player.value("id").toInteger();
        if (path == "/leave") {
            if (!m_store.setPlayerActive(playerId, false, &error)) {
                sendJson(500, "Internal Server Error", {{"error", error}});
                return;
            }
            player.insert("active", false);
        } else if (path == "/resume") {
            if (!m_store.setPlayerActive(playerId, true, &error)) {
                sendJson(500, "Internal Server Error", {{"error", error}});
                return;
            }
            player.insert("active", true);
        } else if (player.value("active").toBool()) {
            if (!m_store.touchPlayer(playerId, &error)) {
                sendJson(500, "Internal Server Error", {{"error", error}});
                return;
            }
        }
        player.insert("lastActiveAt", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
        broadcastState();
        sendJson(200, "OK", player, "Cache-Control: no-store\r\n");
        return;
    }

    if (parts[0] == "POST" && (path == "/marks" || path == "/claim")) {
        if (!m_sessionStarted || !playerCardsAvailable()) {
            sendJson(409, "Conflict", {{"error", "There is no active 1–75 game."}});
            return;
        }
        QJsonObject player;
        QString error;
        if (!findPlayer(request, &player, &error)) {
            const int status = error.startsWith("Player session not found") ? 401 : 500;
            sendJson(status, status == 401 ? "Unauthorized" : "Internal Server Error", {{"error", error}});
            return;
        }
        if (!player.value("active").toBool()) {
            sendJson(409, "Conflict", {{"error", "Resume your player session before playing."}});
            return;
        }
        if (!m_store.touchPlayer(player.value("id").toInteger(), &error)) {
            sendJson(500, "Internal Server Error", {{"error", error}});
            return;
        }
        if (path == "/marks") {
            bool jsonOk = false;
            const QJsonObject marksRequest = parseJsonObject(body, &jsonOk);
            const QJsonValue marksValue = marksRequest.value("marks");
            if (!jsonOk || !marksValue.isArray()) {
                sendJson(400, "Bad Request", {{"error", "Marks must be sent as an array."}});
                return;
            }
            QSet<int> cardNumbers;
            for (const QJsonValue &value : player.value("card").toArray())
                if (value.toInt() > 0)
                    cardNumbers.insert(value.toInt());
            QSet<int> uniqueMarks;
            for (const QJsonValue &value : marksValue.toArray()) {
                int number = 0;
                if (!jsonInteger(value, &number) || number < 1 || !cardNumbers.contains(number)
                    || uniqueMarks.contains(number)) {
                    sendJson(400, "Bad Request", {{"error", "A mark is not on this player's card."}});
                    return;
                }
                uniqueMarks.insert(number);
            }
            QList<int> sortedMarks = uniqueMarks.values();
            std::sort(sortedMarks.begin(), sortedMarks.end());
            const QJsonArray normalizedMarks = numbersToJson(sortedMarks);
            if (!m_store.updateMarks(player.value("id").toInteger(), normalizedMarks, &error)) {
                sendJson(500, "Internal Server Error", {{"error", error}});
                return;
            }
            broadcastState();
            sendJson(200, "OK", {{"saved", true}, {"marks", normalizedMarks}});
            return;
        }

        QJsonObject claim;
        if (!checkClaim(player, &claim, &error)) {
            sendJson(500, "Internal Server Error", {{"error", error}});
            return;
        }
        qint64 claimId = 0;
        if (!m_store.createClaim(m_gameId, player.value("id").toInteger(), claim, &claimId, &error)) {
            sendJson(500, "Internal Server Error", {{"error", error}});
            return;
        }
        broadcastState();
        sendJson(201, "Created", {{"accepted", true}, {"message", "Claim sent to the admin for review."}});
        return;
    }

    if (parts[0] == "POST" && path == "/claim-decision") {
        if (!admin) {
            sendJson(401, "Unauthorized", {{"error", "Admin PIN required."}});
            return;
        }
        bool jsonOk = false;
        const QJsonObject decision = parseJsonObject(body, &jsonOk);
        const QJsonValue idValue = decision.value("id");
        const double rawId = idValue.toDouble(-1);
        const bool validId = idValue.isDouble() && std::isfinite(rawId) && std::floor(rawId) == rawId
                             && rawId > 0 && rawId <= 9007199254740991.0;
        const qint64 claimId = validId ? static_cast<qint64>(rawId) : 0;
        const QString result = decision.value("decision").toString();
        if (!jsonOk || claimId <= 0 || (result != "confirmed" && result != "declined")) {
            sendJson(400, "Bad Request", {{"error", "Choose a valid claim and decision."}});
            return;
        }
        QString error;
        if (!m_store.decideClaim(m_gameId, claimId, result, &error)) {
            sendJson(409, "Conflict", {{"error", error}});
            return;
        }
        broadcastState();
        sendJson(200, "OK", {{"saved", true}});
        return;
    }

    if (parts[0] == "POST" && path == "/claim-announce") {
        if (!admin) {
            sendJson(401, "Unauthorized", {{"error", "Admin PIN required."}});
            return;
        }
        bool jsonOk = false;
        const QJsonObject announcement = parseJsonObject(body, &jsonOk);
        const QJsonValue idValue = announcement.value("id");
        const double rawId = idValue.toDouble(-1);
        const bool validId = idValue.isDouble() && std::isfinite(rawId)
                             && std::floor(rawId) == rawId && rawId >= 0
                             && rawId <= 9007199254740991.0;
        const qint64 claimId = validId ? static_cast<qint64>(rawId) : -1;
        const QJsonValue showValue = announcement.value("show");
        if (!jsonOk || claimId < 0 || !showValue.isBool()
            || (showValue.toBool() && claimId == 0)) {
            sendJson(400, "Bad Request", {{"error", "Choose a confirmed winner to show or hide."}});
            return;
        }
        QString error;
        if (!m_store.setClaimAnnouncement(m_gameId, claimId, showValue.toBool(), &error)) {
            sendJson(409, "Conflict", {{"error", error}});
            return;
        }
        broadcastState();
        sendJson(200, "OK", {{"saved", true}});
        return;
    }

    sendJson(404, "Not Found", {{"error", "Not found."}});
}

void Backend::respond(QTcpSocket *socket, int status, const QByteArray &reason, const QByteArray &contentType,
                      const QByteArray &body, const QByteArray &corsHeaders, const QByteArray &extraHeaders) {
    const QByteArray header = "HTTP/1.1 " + QByteArray::number(status) + " " + reason + "\r\n"
                              "Content-Type: " + contentType + "\r\n"
                              + corsHeaders
                              + "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
                                "Access-Control-Allow-Headers: Content-Type\r\n"
                              + extraHeaders
                              + "Content-Length: " + QByteArray::number(body.size()) + "\r\n"
                                "Connection: close\r\n\r\n";
    socket->write(header);
    socket->write(body);
    socket->disconnectFromHost();
}

QByteArray Backend::publicStateJson() const {
    QString error;
    const QJsonObject announcement = m_store.publicAnnouncement(m_gameId, &error);
    if (!error.isEmpty())
        qWarning() << "Could not load TV winner announcement:" << error;
    return jsonBytes({
        {"current", m_currentLabel},
        {"winnerAnnouncement", announcement}
    });
}

QByteArray Backend::adminStateJson() const {
    QJsonArray remaining;
    QJsonArray remainingLabels;
    QJsonArray called;
    QJsonArray calledLabels;
    for (int number : m_remaining) {
        remaining.append(number);
        remainingLabels.append(formatNumber(number));
    }
    for (int number : m_called) {
        called.append(number);
        calledLabels.append(formatNumber(number));
    }
    QString claimsError;
    const QJsonArray currentClaims = m_store.claims(m_gameId, &claimsError);
    QString playersError;
    const QJsonArray currentPlayers = m_store.players(m_gameId, &playersError);
    QJsonObject state;
    state.insert("current", m_currentLabel);
    state.insert("previous", m_previousLabel);
    state.insert("next", nextLabel());
    state.insert("minimum", m_minimum);
    state.insert("maximum", m_maximum);
    state.insert("total", m_totalCount);
    state.insert("remaining", remaining);
    state.insert("remainingLabels", remainingLabels);
    state.insert("called", called);
    state.insert("calledLabels", calledLabels);
    state.insert("claims", currentClaims);
    state.insert("players", currentPlayers);
    if (!claimsError.isEmpty())
        state.insert("claimsError", claimsError);
    if (!playersError.isEmpty())
        state.insert("playersError", playersError);
    return QJsonDocument(state).toJson(QJsonDocument::Compact);
}

void Backend::sendPublicState(QTcpSocket *socket) {
    socket->write("event: state\ndata: ");
    socket->write(publicStateJson());
    socket->write("\n\n");
}

void Backend::sendAdminState(QTcpSocket *socket) {
    socket->write("event: state\ndata: ");
    socket->write(adminStateJson());
    socket->write("\n\n");
}

void Backend::broadcastState() {
    const QList<QTcpSocket *> publicClients = m_publicEventClients;
    for (QTcpSocket *socket : publicClients) {
        if (socket->state() == QAbstractSocket::ConnectedState)
            sendPublicState(socket);
    }
    const QList<QTcpSocket *> adminClients = m_adminEventClients;
    for (QTcpSocket *socket : adminClients) {
        if (socket->state() == QAbstractSocket::ConnectedState)
            sendAdminState(socket);
    }
}
