#include <algorithm>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTcpSocket>
#include <QTimer>
#include <QTemporaryDir>
#include <QSet>
#include <QtTest>
#include <memory>

#include "backend.h"
#include "theme.h"
#include "translator.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

QJsonObject latestEvent(const QByteArray &events) {
    const qsizetype start = events.lastIndexOf("data: ");
    const qsizetype end = events.indexOf("\n\n", start);
    if (start < 0 || end < 0)
        return {};
    return QJsonDocument::fromJson(events.mid(start + 6, end - start - 6)).object();
}

QByteArray httpRequest(quint16 port, const QByteArray &request, bool eventStream = false) {
    QTcpSocket socket;
    QByteArray response;
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&socket, &QTcpSocket::connected, &loop, [&] { socket.write(request); });
    QObject::connect(&socket, &QTcpSocket::readyRead, &loop, [&] {
        response += socket.readAll();
        const qsizetype headerEnd = response.indexOf("\r\n\r\n");
        if (eventStream && headerEnd >= 0 && response.mid(headerEnd + 4).contains("\n\n"))
            loop.quit();
    });
    QObject::connect(&socket, &QTcpSocket::disconnected, &loop, [&] {
        if (socket.isOpen())
            response += socket.readAll();
        loop.quit();
    });
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    socket.connectToHost(QHostAddress::LocalHost, port);
    timeout.start(3000);
    loop.exec();
    if (socket.isOpen())
        response += socket.readAll();
    socket.abort();
    return response;
}

QByteArray responseBody(const QByteArray &response) {
    const qsizetype headerEnd = response.indexOf("\r\n\r\n");
    return headerEnd < 0 ? QByteArray() : response.mid(headerEnd + 4);
}

QByteArray responseHeader(const QByteArray &response, const QByteArray &name) {
    const qsizetype headerEnd = response.indexOf("\r\n\r\n");
    if (headerEnd < 0)
        return {};
    for (const QByteArray &line : response.left(headerEnd).split('\n')) {
        const qsizetype colon = line.indexOf(':');
        if (colon >= 0 && line.left(colon).trimmed().compare(name, Qt::CaseInsensitive) == 0)
            return line.mid(colon + 1).trimmed();
    }
    return {};
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

} // namespace

class BingoCallerTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QQuickStyle::setStyle("Material");
        qputenv("BINGO_HOST", "0.0.0.0");
        qputenv("BINGO_PORT", "33170");
    }

    void init() {
        m_databaseDir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_databaseDir->isValid());
        qputenv("BINGO_DB_PATH", m_databaseDir->filePath("bingo.sqlite").toUtf8());
    }

    void portConfigurationRejectsEphemeralPort() {
        qputenv("BINGO_PORT", "0");
        Backend backend;
        QVERIFY(!backend.startSession(1, 5, false, "test-pin"));
        QVERIFY(backend.error().contains("1 to 65535"));
        qputenv("BINGO_PORT", "33170");
    }

    void pinAcceptsOneCharacterAndEnforcesBounds() {
        Backend backend;
        QVERIFY(!backend.startSession(1, 5, false, ""));
        QVERIFY(backend.error().contains("1 and 64"));
        QVERIFY(!backend.startSession(1, 5, false, QString(65, 'x')));
        QVERIFY(backend.startSession(1, 5, false, "7"));
        backend.stopSession();
    }

    void sessionValidatesRangeAndDrawsWithoutRepeats() {
        Backend backend;
        QVERIFY(!backend.startSession(0, 10, false, "test-pin"));
        QVERIFY(!backend.sessionStarted());
        QVERIFY(backend.startSession(1, 5, true, "test-pin"));
        QCOMPARE(backend.totalCount(), 5);
        QCOMPARE(backend.remainingCount(), 5);

        QSet<QString> calls;
        QString firstCall;
        for (int i = 0; i < 5; ++i) {
            QVERIFY(backend.drawNumber());
            if (i == 0)
                firstCall = backend.currentLabel();
            if (i == 1)
                QCOMPARE(backend.previousLabel(), firstCall);
            calls.insert(backend.currentLabel());
            QCOMPARE(backend.remainingCount(), 4 - i);
        }
        QCOMPARE(calls.size(), 5);
        QCOMPARE(backend.remainingCount(), 0);
        QVERIFY(backend.nextLabel().isEmpty());
        QVERIFY(!backend.drawNumber());
        backend.stopSession();
        QVERIFY(!backend.sessionStarted());
        QVERIFY(backend.previousLabel().isEmpty());
    }

    void formatUsesStandardBingoColumns() {
        Backend backend;
        QVERIFY(backend.startSession(1, 75, true, "test-pin"));
        QCOMPARE(backend.formatNumber(1), QString("B 1"));
        QCOMPARE(backend.formatNumber(15), QString("B 15"));
        QCOMPARE(backend.formatNumber(16), QString("I 16"));
        QCOMPARE(backend.formatNumber(30), QString("I 30"));
        QCOMPARE(backend.formatNumber(31), QString("N 31"));
        QCOMPARE(backend.formatNumber(46), QString("G 46"));
        QCOMPARE(backend.formatNumber(61), QString("O 61"));
        backend.stopSession();
    }

    void hostServesPageAndLiveEvents() {
        Backend backend;
        QVERIFY(backend.startSession(1, 3, false, "test-pin"));
        QCOMPARE(backend.serverPort(), 33170);
        QCOMPARE(backend.serverAddress(), QString("0.0.0.0"));
        QVERIFY(!backend.clientUrls().isEmpty());

        const quint16 port = quint16(backend.serverPort());
        const QByteArray tvPage = httpRequest(
            port, "GET / HTTP/1.1\r\nHost: helium.local\r\n\r\n");
        QVERIFY(tvPage.startsWith("HTTP/1.1 200 OK"));
        QVERIFY(tvPage.contains("<h1>Current number</h1>"));
        QVERIFY(tvPage.contains("EventSource(\"/events\")"));
        const QByteArray protectedAdmin = httpRequest(
            port, "GET /admin HTTP/1.1\r\nHost: helium.local\r\n\r\n");
        QVERIFY(protectedAdmin.startsWith("HTTP/1.1 302 Found"));
        const QByteArray protectedAdminEvents = httpRequest(
            port, "GET /admin-events HTTP/1.1\r\nHost: helium.local\r\n\r\n");
        QVERIFY(protectedAdminEvents.startsWith("HTTP/1.1 401 Unauthorized"));
        const QByteArray protectedDraw = httpRequest(
            port, "POST /draw HTTP/1.1\r\nHost: helium.local\r\n\r\n");
        QVERIFY(protectedDraw.startsWith("HTTP/1.1 401 Unauthorized"));

        const QByteArray loginBody = R"({"pin":"test-pin","next":"/admin"})";
        const QByteArray loginRequest = "POST /admin-login HTTP/1.1\r\nHost: helium.local\r\n"
                                        "Content-Type: application/json\r\nContent-Length: "
                                        + QByteArray::number(loginBody.size()) + "\r\n\r\n" + loginBody;
        const QByteArray loginResponse = httpRequest(port, loginRequest);
        QVERIFY(loginResponse.startsWith("HTTP/1.1 200 OK"));
        const QByteArray cookie = responseHeader(loginResponse, "Set-Cookie").split(';').first();
        QVERIFY(cookie.startsWith("bingo_admin="));

        const QByteArray playPage = httpRequest(
            port, "GET /play HTTP/1.1\r\nHost: helium.local\r\n\r\n");
        QVERIFY(playPage.contains("I think I won"));
        QVERIFY(playPage.contains("Bingo claims are visible to the admin for verification."));
        QVERIFY(playPage.contains("Leave game"));
        QVERIFY(playPage.contains("Resume game"));
        QVERIFY(!playPage.contains("EventSource(\"/events\")"));

        QTcpSocket pageSocket;
        QByteArray pageResponse;
        connect(&pageSocket, &QTcpSocket::readyRead, this, [&] { pageResponse += pageSocket.readAll(); });
        pageSocket.connectToHost(QHostAddress::LocalHost, port);
        QVERIFY(pageSocket.waitForConnected(1000));
        pageSocket.write("GET / HTTP/1.1\r\nHost: helium.local:"
                         + QByteArray::number(backend.serverPort())
                         + "\r\nOrigin: http://helium.local:"
                         + QByteArray::number(backend.serverPort()) + "\r\n\r\n");
        QVERIFY(pageSocket.waitForBytesWritten(1000));
        QTRY_VERIFY_WITH_TIMEOUT(pageResponse.contains("<h1>Current number</h1>"), 3000);
        QVERIFY(pageResponse.contains("Access-Control-Allow-Origin: http://helium.local:"));
        QVERIFY(!pageResponse.contains("Called numbers"));
        QVERIFY(!pageResponse.contains("remaining"));

        QTcpSocket preflightSocket;
        QByteArray preflightResponse;
        connect(&preflightSocket, &QTcpSocket::readyRead, this, [&] {
            preflightResponse += preflightSocket.readAll();
        });
        preflightSocket.connectToHost(QHostAddress::LocalHost, port);
        QVERIFY(preflightSocket.waitForConnected(1000));
        preflightSocket.write("OPTIONS /admin-events HTTP/1.1\r\nHost: helium.local\r\n"
                              "Origin: http://tv.local\r\nAccess-Control-Request-Method: GET\r\n\r\n");
        QVERIFY(preflightSocket.waitForBytesWritten(1000));
        QTRY_VERIFY_WITH_TIMEOUT(preflightResponse.contains("204 No Content"), 3000);
        QVERIFY(preflightResponse.contains("Access-Control-Allow-Origin: http://tv.local"));
        QVERIFY(preflightResponse.contains("Access-Control-Allow-Methods: GET, POST, OPTIONS"));

        QTcpSocket adminPageSocket;
        QByteArray adminPageResponse;
        connect(&adminPageSocket, &QTcpSocket::readyRead, this, [&] {
            adminPageResponse += adminPageSocket.readAll();
        });
        adminPageSocket.connectToHost(QHostAddress::LocalHost, port);
        QVERIFY(adminPageSocket.waitForConnected(1000));
        adminPageSocket.write("GET /admin HTTP/1.1\r\nHost: helium.local\r\nCookie: " + cookie + "\r\n\r\n");
        QVERIFY(adminPageSocket.waitForBytesWritten(1000));
        QTRY_VERIFY_WITH_TIMEOUT(adminPageResponse.contains("id=\"query\""), 3000);
        QVERIFY(adminPageResponse.contains("id=\"sequence\""));
        QVERIFY(adminPageResponse.contains("id=\"drawNext\""));
        QVERIFY(adminPageResponse.contains("Player win claims"));
        QVERIFY(adminPageResponse.contains("id=\"players\""));
        QVERIFY(adminPageResponse.contains("IP addresses and device fingerprints are not added to player records"));

        QTcpSocket publicEventSocket;
        QByteArray publicEvents;
        connect(&publicEventSocket, &QTcpSocket::readyRead, this, [&] {
            publicEvents += publicEventSocket.readAll();
        });
        publicEventSocket.connectToHost(QHostAddress::LocalHost, port);
        QVERIFY(publicEventSocket.waitForConnected(1000));
        publicEventSocket.write("GET /events HTTP/1.1\r\nHost: helium.local\r\n"
                                "Origin: http://helium.local\r\n\r\n");
        QVERIFY(publicEventSocket.waitForBytesWritten(1000));
        QTRY_VERIFY_WITH_TIMEOUT(latestEvent(publicEvents).contains("current"), 3000);
        QCOMPARE(latestEvent(publicEvents).keys().size(), 2);
        QVERIFY(latestEvent(publicEvents).value("winnerAnnouncement").toObject().isEmpty());
        QVERIFY(!publicEvents.contains("remaining"));
        QVERIFY(publicEvents.contains("Access-Control-Allow-Origin: http://helium.local"));

        QTcpSocket adminEventSocket;
        QByteArray adminEvents;
        connect(&adminEventSocket, &QTcpSocket::readyRead, this, [&] {
            adminEvents += adminEventSocket.readAll();
        });
        adminEventSocket.connectToHost(QHostAddress::LocalHost, port);
        QVERIFY(adminEventSocket.waitForConnected(1000));
        adminEventSocket.write("GET /admin-events HTTP/1.1\r\nHost: helium.local\r\n"
                               "Origin: http://helium.local\r\nCookie: " + cookie + "\r\n\r\n");
        QVERIFY(adminEventSocket.waitForBytesWritten(1000));
        QTRY_VERIFY_WITH_TIMEOUT(latestEvent(adminEvents).contains("remaining"), 3000);
        QCOMPARE(latestEvent(adminEvents).value("remaining").toArray().size(), 3);
        const QString upcoming = latestEvent(adminEvents).value("next").toString();
        QCOMPARE(upcoming, backend.nextLabel());

        const QByteArray drawResponse = httpRequest(
            port, "POST /draw HTTP/1.1\r\nHost: helium.local\r\nCookie: " + cookie + "\r\n\r\n");
        QVERIFY(drawResponse.startsWith("HTTP/1.1 200 OK"));
        QCOMPARE(QJsonDocument::fromJson(responseBody(drawResponse)).object().value("current").toString(),
                 upcoming);
        QTRY_COMPARE_WITH_TIMEOUT(latestEvent(adminEvents).value("remaining").toArray().size(), 2, 3000);
        const QJsonObject updatedAdmin = latestEvent(adminEvents);
        QCOMPARE(updatedAdmin.value("previous").toString(), QString());
        QCOMPARE(updatedAdmin.value("current").toString(), upcoming);
        QCOMPARE(updatedAdmin.value("next").toString(), backend.nextLabel());
        QTRY_VERIFY_WITH_TIMEOUT(latestEvent(publicEvents).contains("current"), 3000);
        QCOMPARE(latestEvent(publicEvents).keys().size(), 2);
        QCOMPARE(latestEvent(publicEvents).value("current").toString(), upcoming);
        for (int i = 0; i < 2; ++i) {
            const QByteArray finalDrawResponse = httpRequest(
                port, "POST /draw HTTP/1.1\r\nHost: helium.local\r\nCookie: " + cookie + "\r\n\r\n");
            QVERIFY(finalDrawResponse.startsWith("HTTP/1.1 200 OK"));
        }
        const QByteArray exhaustedDrawResponse = httpRequest(
            port, "POST /draw HTTP/1.1\r\nHost: helium.local\r\nCookie: " + cookie + "\r\n\r\n");
        QVERIFY(exhaustedDrawResponse.startsWith("HTTP/1.1 409 Conflict"));
    }

    void playerClaimsAreCheckedAndVisibleToAuthenticatedAdmin() {
        Backend backend;
        QVERIFY(backend.startSession(1, 75, false, "test-pin"));
        QVERIFY(backend.playerCardsAvailable());
        const quint16 port = quint16(backend.serverPort());

        const QByteArray joinBody = R"({"nickname":"Player One"})";
        const QByteArray joinRequest = "POST /join HTTP/1.1\r\nHost: helium.local\r\n"
                                       "Content-Type: application/json\r\nContent-Length: "
                                       + QByteArray::number(joinBody.size()) + "\r\n\r\n" + joinBody;
        const QByteArray joinResponse = httpRequest(port, joinRequest);
        QVERIFY(joinResponse.startsWith("HTTP/1.1 200 OK"));
        const QByteArray playerCookie = responseHeader(joinResponse, "Set-Cookie").split(';').first();
        QVERIFY(playerCookie.startsWith("bingo_player="));
        QVERIFY(!responseBody(joinResponse).contains("\"current\""));
        const QJsonObject player = QJsonDocument::fromJson(responseBody(joinResponse)).object();
        const QJsonArray card = player.value("card").toArray();
        QCOMPARE(card.size(), 25);
        QCOMPARE(card.at(12).toInt(), 0);
        const QByteArray secondJoinBody = R"({"nickname":"Player Two"})";
        const QByteArray secondJoinRequest = "POST /join HTTP/1.1\r\nHost: helium.local\r\n"
                                             "Content-Type: application/json\r\nContent-Length: "
                                             + QByteArray::number(secondJoinBody.size()) + "\r\n\r\n" + secondJoinBody;
        const QByteArray secondJoinResponse = httpRequest(port, secondJoinRequest);
        QVERIFY(secondJoinResponse.startsWith("HTTP/1.1 200 OK"));
        const QByteArray secondPlayerCookie = responseHeader(secondJoinResponse, "Set-Cookie").split(';').first();
        const QJsonArray secondCard = QJsonDocument::fromJson(responseBody(secondJoinResponse))
                                          .object().value("card").toArray();
        QCOMPARE(secondCard.size(), 25);
        QVERIFY(secondCard != card);
        const QByteArray playerStateResponse = httpRequest(
            port, "GET /player-state HTTP/1.1\r\nHost: helium.local\r\nCookie: "
                      + playerCookie + "\r\n\r\n");
        const QJsonObject playerState = QJsonDocument::fromJson(responseBody(playerStateResponse)).object();
        QVERIFY(playerState.contains("card"));
        QVERIFY(!playerState.contains("current"));
        QVERIFY(!playerState.contains("remaining"));

        QJsonArray marks;
        QSet<int> rowNumbers;
        for (int column = 0; column < 5; ++column) {
            const int number = card.at(column).toInt();
            rowNumbers.insert(number);
            marks.append(number);
        }
        const QByteArray invalidMarksBody = R"({"marks":[999]})";
        const QByteArray invalidMarksRequest = "POST /marks HTTP/1.1\r\nHost: helium.local\r\nCookie: "
                                               + playerCookie + "\r\nContent-Type: application/json\r\nContent-Length: "
                                               + QByteArray::number(invalidMarksBody.size()) + "\r\n\r\n"
                                               + invalidMarksBody;
        QVERIFY(httpRequest(port, invalidMarksRequest).startsWith("HTTP/1.1 400 Bad Request"));
        const QByteArray fractionalMarksBody = "{\"marks\":["
                                               + QByteArray::number(card.at(0).toInt()) + ".5]}";
        const QByteArray fractionalMarksRequest = "POST /marks HTTP/1.1\r\nHost: helium.local\r\nCookie: "
                                                  + playerCookie + "\r\nContent-Type: application/json\r\nContent-Length: "
                                                  + QByteArray::number(fractionalMarksBody.size()) + "\r\n\r\n"
                                                  + fractionalMarksBody;
        QVERIFY(httpRequest(port, fractionalMarksRequest).startsWith("HTTP/1.1 400 Bad Request"));
        const QByteArray marksBody = QJsonDocument(QJsonObject{{"marks", marks}})
                                         .toJson(QJsonDocument::Compact);
        const QByteArray saveMarksRequest = "POST /marks HTTP/1.1\r\nHost: helium.local\r\nCookie: "
                                           + playerCookie + "\r\nContent-Type: application/json\r\nContent-Length: "
                                           + QByteArray::number(marksBody.size()) + "\r\n\r\n" + marksBody;
        QVERIFY(httpRequest(port, saveMarksRequest).startsWith("HTTP/1.1 200 OK"));

        const QByteArray claimRequest = "POST /claim HTTP/1.1\r\nHost: helium.local\r\nCookie: "
                                        + playerCookie + "\r\nContent-Length: 0\r\n\r\n";
        const QByteArray invalidClaimResponse = httpRequest(port, claimRequest);
        QVERIFY(invalidClaimResponse.startsWith("HTTP/1.1 201 Created"));
        QVERIFY(!responseBody(invalidClaimResponse).contains("\"valid\""));

        QSet<int> called;
        while (!std::all_of(rowNumbers.cbegin(), rowNumbers.cend(),
                            [&](int number) { return called.contains(number); })) {
            QVERIFY(backend.drawNumber());
            called.insert(backend.currentLabel().toInt());
        }
        const QByteArray validClaimResponse = httpRequest(port, claimRequest);
        QVERIFY(validClaimResponse.startsWith("HTTP/1.1 201 Created"));

        const QByteArray loginBody = R"({"pin":"test-pin","next":"/admin"})";
        const QByteArray loginRequest = "POST /admin-login HTTP/1.1\r\nHost: helium.local\r\n"
                                        "Content-Type: application/json\r\nContent-Length: "
                                        + QByteArray::number(loginBody.size()) + "\r\n\r\n" + loginBody;
        const QByteArray loginResponse = httpRequest(port, loginRequest);
        QVERIFY(loginResponse.startsWith("HTTP/1.1 200 OK"));
        const QByteArray adminCookie = responseHeader(loginResponse, "Set-Cookie").split(';').first();

        const QByteArray adminEventsRequest = "GET /admin-events HTTP/1.1\r\nHost: helium.local\r\nCookie: "
                                              + adminCookie + "\r\n\r\n";
        const QByteArray adminEventsResponse = httpRequest(port, adminEventsRequest, true);
        const QJsonObject adminState = latestEvent(adminEventsResponse);
        QCOMPARE(adminState.value("called").toArray().size(), 75 - backend.remainingCount());
        const QJsonArray claims = adminState.value("claims").toArray();
        QCOMPARE(claims.size(), 2);
        const QJsonArray players = adminState.value("players").toArray();
        QCOMPARE(players.size(), 2);
        QVERIFY(players.first().toObject().contains("lastActiveAt"));
        QVERIFY(!QJsonDocument(adminState).toJson().contains("\"ipAddress\""));
        QVERIFY(!QJsonDocument(adminState).toJson().contains("\"deviceFingerprint\""));
        const QJsonObject validClaim = claims.first().toObject();
        QVERIFY(validClaim.value("valid").toBool());
        QCOMPARE(validClaim.value("nickname").toString(), QString("Player One"));
        QCOMPARE(validClaim.value("uncalledMarks").toArray().size(), 0);
        QCOMPARE(validClaim.value("calledNumbers").toArray().size(), 75 - backend.remainingCount());
        QVERIFY(!validClaim.value("winningLines").toArray().isEmpty());
        QCOMPARE(validClaim.value("winningPatterns").toArray().first().toString(),
                 QString("row-0"));
        const QJsonObject invalidClaim = claims.last().toObject();
        QVERIFY(!invalidClaim.value("valid").toBool());
        QCOMPARE(invalidClaim.value("calledNumbers").toArray().size(), 0);
        QCOMPARE(invalidClaim.value("uncalledMarks").toArray().size(), 5);

        const QByteArray decisionBody = QJsonDocument(
            QJsonObject{{"id", validClaim.value("id")}, {"decision", "confirmed"}})
                                             .toJson(QJsonDocument::Compact);
        const QByteArray decisionRequest = "POST /claim-decision HTTP/1.1\r\nHost: helium.local\r\nCookie: "
                                           + adminCookie + "\r\nContent-Type: application/json\r\nContent-Length: "
                                           + QByteArray::number(decisionBody.size()) + "\r\n\r\n" + decisionBody;
        QVERIFY(httpRequest(port, decisionRequest).startsWith("HTTP/1.1 200 OK"));
        const QByteArray updatedEventsResponse = httpRequest(port, adminEventsRequest, true);
        const QJsonArray updatedClaims = latestEvent(updatedEventsResponse).value("claims").toArray();
        QCOMPARE(updatedClaims.first().toObject().value("decision").toString(), QString("confirmed"));

        {
            const QString connectionName = "legacy-announcement-test";
            QSqlDatabase database = QSqlDatabase::addDatabase("QSQLITE", connectionName);
            database.setDatabaseName(qEnvironmentVariable("BINGO_DB_PATH"));
            QVERIFY(database.open());
            QJsonObject legacyClaim = validClaim;
            legacyClaim.remove("nickname");
            QSqlQuery update(database);
            update.prepare("UPDATE claims SET claim_json = ? WHERE id = ?");
            update.addBindValue(QJsonDocument(legacyClaim).toJson(QJsonDocument::Compact));
            update.addBindValue(validClaim.value("id").toInt());
            QVERIFY(update.exec());
            database.close();
        }
        QSqlDatabase::removeDatabase("legacy-announcement-test");

        const QByteArray announceBody = QJsonDocument(
            QJsonObject{{"id", validClaim.value("id")}, {"show", true}})
                                           .toJson(QJsonDocument::Compact);
        const QByteArray announceRequest = "POST /claim-announce HTTP/1.1\r\nHost: helium.local\r\nCookie: "
                                           + adminCookie + "\r\nContent-Type: application/json\r\nContent-Length: "
                                           + QByteArray::number(announceBody.size()) + "\r\n\r\n" + announceBody;
        QVERIFY(httpRequest(port, announceRequest).startsWith("HTTP/1.1 200 OK"));
        const QJsonObject tvState = latestEvent(httpRequest(
            port, "GET /events HTTP/1.1\r\nHost: helium.local\r\n\r\n", true));
        QCOMPARE(tvState.value("winnerAnnouncement").toObject().value("nickname").toString(),
                 QString("Player One"));

        QJsonArray secondRowMarks;
        QSet<int> secondRowNumbers;
        for (int column = 0; column < 5; ++column) {
            const int number = secondCard.at(column).toInt();
            secondRowMarks.append(number);
            secondRowNumbers.insert(number);
        }
        const QByteArray secondMarksBody = QJsonDocument(
            QJsonObject{{"marks", secondRowMarks}}).toJson(QJsonDocument::Compact);
        const QByteArray secondMarksRequest = "POST /marks HTTP/1.1\r\nHost: helium.local\r\nCookie: "
                                              + secondPlayerCookie + "\r\nContent-Type: application/json\r\nContent-Length: "
                                              + QByteArray::number(secondMarksBody.size()) + "\r\n\r\n" + secondMarksBody;
        QVERIFY(httpRequest(port, secondMarksRequest).startsWith("HTTP/1.1 200 OK"));
        while (!std::all_of(secondRowNumbers.cbegin(), secondRowNumbers.cend(),
                            [&](int number) { return called.contains(number); })) {
            QVERIFY(backend.drawNumber());
            called.insert(backend.currentLabel().toInt());
        }
        const QByteArray secondClaimRequest = "POST /claim HTTP/1.1\r\nHost: helium.local\r\nCookie: "
                                              + secondPlayerCookie + "\r\nContent-Length: 0\r\n\r\n";
        QVERIFY(httpRequest(port, secondClaimRequest).startsWith("HTTP/1.1 201 Created"));
        const QJsonObject afterSecondClaim = latestEvent(httpRequest(
            port, adminEventsRequest, true));
        const QJsonObject lockedPatternClaim = afterSecondClaim.value("claims").toArray()
                                                  .first().toObject();
        QVERIFY(!lockedPatternClaim.value("valid").toBool());
        QVERIFY(lockedPatternClaim.value("reason").toString().contains("already been won"));
    }

    void upgradesExistingPlayerAndClaimTables() {
        const QString path = m_databaseDir->filePath("legacy.sqlite");
        {
            QSqlDatabase legacy = QSqlDatabase::addDatabase("QSQLITE", "legacy-bingo");
            legacy.setDatabaseName(path);
            QVERIFY(legacy.open());
            {
                QSqlQuery query(legacy);
                QVERIFY(query.exec("CREATE TABLE games (id INTEGER PRIMARY KEY, minimum INTEGER NOT NULL, "
                                   "maximum INTEGER NOT NULL, use_letters INTEGER NOT NULL, "
                                   "remaining_json TEXT NOT NULL, called_json TEXT NOT NULL, pin_salt BLOB NOT NULL, "
                                   "pin_hash BLOB NOT NULL, active INTEGER NOT NULL, created_at TEXT NOT NULL)"));
                QVERIFY(query.exec("CREATE TABLE players (id INTEGER PRIMARY KEY, game_id INTEGER NOT NULL, "
                                   "nickname TEXT NOT NULL, token_hash TEXT NOT NULL UNIQUE, card_json TEXT NOT NULL, "
                                   "marks_json TEXT NOT NULL DEFAULT '[]', created_at TEXT NOT NULL)"));
                QVERIFY(query.exec("CREATE TABLE claims (id INTEGER PRIMARY KEY, game_id INTEGER NOT NULL, "
                                   "player_id INTEGER NOT NULL, claim_json TEXT NOT NULL, valid INTEGER NOT NULL, "
                                   "decision TEXT NOT NULL DEFAULT 'pending', created_at TEXT NOT NULL)"));

                QJsonArray numbers;
                for (int number = 1; number <= 75; ++number)
                    numbers.append(number);
                QJsonArray card;
                for (int index = 0; index < 25; ++index)
                    card.append(index == 12 ? 0 : index + 1);
                const QString timestamp = QStringLiteral("2026-12-10T12:00:00.000Z");
                query.prepare("INSERT INTO games VALUES (1, 1, 75, 0, ?, '[]', 'salt', 'hash', 1, ?)");
                query.addBindValue(QJsonDocument(numbers).toJson(QJsonDocument::Compact));
                query.addBindValue(timestamp);
                QVERIFY(query.exec());
                query.prepare("INSERT INTO players VALUES (1, 1, 'Legacy Player', 'legacy-token', ?, '[1]', ?)");
                query.addBindValue(QJsonDocument(card).toJson(QJsonDocument::Compact));
                query.addBindValue(timestamp);
                QVERIFY(query.exec());
                const QJsonArray row{1, 2, 3, 4, 5};
                const QJsonObject oldClaim{
                    {"nickname", "Legacy Player"},
                    {"card", card},
                    {"winningLines", QJsonArray{row}},
                    {"valid", true}
                };
                query.prepare("INSERT INTO claims VALUES (1, 1, 1, ?, 1, 'confirmed', ?)");
                query.addBindValue(QJsonDocument(oldClaim).toJson(QJsonDocument::Compact));
                query.addBindValue(timestamp);
                QVERIFY(query.exec());
            }
            legacy.close();
            legacy = QSqlDatabase();
            QSqlDatabase::removeDatabase("legacy-bingo");
        }

        GameStore store;
        QString error;
        QVERIFY2(store.open(path, &error), qPrintable(error));
        QJsonObject player;
        QVERIFY2(store.findPlayer("legacy-token", 1, &player, &error), qPrintable(error));
        QCOMPARE(player.value("nickname").toString(), QString("Legacy Player"));
        QVERIFY(player.value("active").toBool());
        QCOMPARE(player.value("marks").toArray().first().toInt(), 1);
        const QJsonArray players = store.players(1, &error);
        QCOMPARE(players.size(), 1);
        QCOMPARE(players.first().toObject().value("createdAt").toString(),
                 QString("2026-12-10T12:00:00.000Z"));
        QVERIFY(store.winningPatterns(1, &error).contains("row-0"));
        QVERIFY(store.setPlayerActive(1, false, &error));
        QVERIFY(!store.players(1, &error).first().toObject().value("active").toBool());
    }

    void activeGameAndDrawHistoryResumeFromDatabase() {
        QString current;
        QByteArray playerCookie;
        int markedNumber = 0;
        {
            Backend backend;
            QVERIFY(backend.startSession(1, 75, true, "test-pin"));
            const QByteArray joinBody = R"({"nickname":"Returning Player"})";
            const QByteArray joinRequest = "POST /join HTTP/1.1\r\nHost: helium.local\r\n"
                                           "Content-Type: application/json\r\nContent-Length: "
                                           + QByteArray::number(joinBody.size()) + "\r\n\r\n" + joinBody;
            const QByteArray joinResponse = httpRequest(quint16(backend.serverPort()), joinRequest);
            QVERIFY(joinResponse.startsWith("HTTP/1.1 200 OK"));
            playerCookie = responseHeader(joinResponse, "Set-Cookie").split(';').first();
            const QJsonArray card = QJsonDocument::fromJson(responseBody(joinResponse))
                                        .object().value("card").toArray();
            markedNumber = card.first().toInt();
            const QJsonArray marks{markedNumber};
            const QByteArray marksBody = QJsonDocument(QJsonObject{{"marks", marks}})
                                             .toJson(QJsonDocument::Compact);
            const QByteArray saveMarksRequest = "POST /marks HTTP/1.1\r\nHost: helium.local\r\nCookie: "
                                                + playerCookie + "\r\nContent-Type: application/json\r\nContent-Length: "
                                                + QByteArray::number(marksBody.size()) + "\r\n\r\n" + marksBody;
            QVERIFY(httpRequest(quint16(backend.serverPort()), saveMarksRequest).startsWith("HTTP/1.1 200 OK"));
            QVERIFY(backend.drawNumber());
            current = backend.currentLabel();
        }

        Backend restored;
        QVERIFY(restored.sessionStarted());
        QCOMPARE(restored.currentLabel(), current);
        QCOMPARE(restored.remainingCount(), 74);
        const QByteArray playerStateResponse = httpRequest(
            quint16(restored.serverPort()), "GET /player-state HTTP/1.1\r\nHost: helium.local\r\nCookie: "
                                                 + playerCookie + "\r\n\r\n");
        QVERIFY(playerStateResponse.startsWith("HTTP/1.1 200 OK"));
        const QJsonObject playerState = QJsonDocument::fromJson(responseBody(playerStateResponse)).object();
        QCOMPARE(playerState.value("nickname").toString(), QString("Returning Player"));
        QCOMPARE(playerState.value("marks").toArray().first().toInt(), markedNumber);

        const QByteArray leaveResponse = httpRequest(
            quint16(restored.serverPort()), "POST /leave HTTP/1.1\r\nHost: helium.local\r\nCookie: "
                                                 + playerCookie + "\r\nContent-Length: 0\r\n\r\n");
        QVERIFY(leaveResponse.startsWith("HTTP/1.1 200 OK"));
        QVERIFY(!QJsonDocument::fromJson(responseBody(leaveResponse)).object().value("active").toBool());
        const QByteArray leftStateResponse = httpRequest(
            quint16(restored.serverPort()), "GET /player-state HTTP/1.1\r\nHost: helium.local\r\nCookie: "
                                                 + playerCookie + "\r\n\r\n");
        QVERIFY(!QJsonDocument::fromJson(responseBody(leftStateResponse)).object().value("active").toBool());
        const QByteArray inactiveMarks = QJsonDocument(QJsonObject{
            {"marks", QJsonArray{markedNumber}}
        }).toJson(QJsonDocument::Compact);
        const QByteArray inactiveMarkRequest = "POST /marks HTTP/1.1\r\nHost: helium.local\r\nCookie: "
                                               + playerCookie + "\r\nContent-Type: application/json\r\nContent-Length: "
                                               + QByteArray::number(inactiveMarks.size()) + "\r\n\r\n" + inactiveMarks;
        QVERIFY(httpRequest(quint16(restored.serverPort()), inactiveMarkRequest)
                    .startsWith("HTTP/1.1 409 Conflict"));
        const QByteArray resumeResponse = httpRequest(
            quint16(restored.serverPort()), "POST /resume HTTP/1.1\r\nHost: helium.local\r\nCookie: "
                                                 + playerCookie + "\r\nContent-Length: 0\r\n\r\n");
        QVERIFY(resumeResponse.startsWith("HTTP/1.1 200 OK"));
        QVERIFY(QJsonDocument::fromJson(responseBody(resumeResponse)).object().value("active").toBool());
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        // Before the first pick there is no ~/.config/omarchy to watch.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        // An untranslated counted string falls back to English, with English rules.
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        // en.json is what translators work from: every text the sources
        // translate is in it, as itself or, when counted, as its English
        // plural forms, and nothing else is.
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        // A catalog may lack a string (it shows in English meanwhile), but what
        // it has translates something in en.json, with the same placeholders,
        // and a counted string has every form its language uses.
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            // Some languages reach a form only at a million ("many" in French).
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    // A form other than "other" may say its number in words.
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void windowLoadsAndAnswersTheKeyboard() {
        // A temp language and theme, so the test never depends on the desktop's.
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        Backend backend;

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.rootContext()->setContextProperty("lookScreenshot", false);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        auto *minimum = item(window->contentItem(), "minimum");
        auto *maximum = item(window->contentItem(), "maximum");
        auto *format = item(window->contentItem(), "callFormat");
        auto *adminPin = item(window->contentItem(), "adminPinInput");
        auto *start = item(window->contentItem(), "startButton");
        QVERIFY(minimum);
        QVERIFY(maximum);
        QVERIFY(format);
        QVERIFY(adminPin);
        QVERIFY(start);
        adminPin->setProperty("text", "test-pin");
        QCOMPARE(minimum->property("value").toInt(), 1);
        QCOMPARE(maximum->property("value").toInt(), 75);
        format->setProperty("currentIndex", 1);
        const QPoint startPoint = start->mapToScene(start->boundingRect().center()).toPoint();
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, startPoint);
        QTRY_VERIFY(backend.sessionStarted());

        auto *current = item(window->contentItem(), "currentNumber");
        QVERIFY(current);
        QTest::keyClick(window, Qt::Key_Space);
        QCOMPARE(backend.remainingCount(), 74);
        QVERIFY(QRegularExpression("^[BINGO] [0-9]+$").match(current->property("text").toString()).hasMatch());
        QVERIFY(!item(window->contentItem(), "calledGrid"));

        // The caption reads on the accent: black on the fallback yellow.
        auto *button = item(window->contentItem(), "drawButton");
        QVERIFY(button);
        QCOMPARE(button->property("contentItem").value<QQuickItem *>()->property("color").value<QColor>(),
                 theme.accentForeground());

        auto *help = window->findChild<QObject *>("help");
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        // A Material popup animates out: `opened` drops at once, `visible` after.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        auto *quitDialog = window->findChild<QObject *>("quitDialog");
        QVERIFY(quitDialog);
        QTest::keyClick(window, Qt::Key_Q);
        QTRY_VERIFY(quitDialog->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!quitDialog->property("visible").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

private:
    std::unique_ptr<QTemporaryDir> m_databaseDir;
};

QTEST_MAIN(BingoCallerTests)
#include "bingo_tests.moc"
