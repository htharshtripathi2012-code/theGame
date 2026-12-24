#include "game_store.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>
#include <cmath>
#include <QSet>

namespace {

QJsonArray numbersToJson(const QList<int> &numbers) {
    QJsonArray array;
    for (int number : numbers)
        array.append(number);
    return array;
}

QList<int> numbersFromJson(const QByteArray &json, bool *ok) {
    QList<int> numbers;
    const QJsonDocument document = QJsonDocument::fromJson(json);
    if (!document.isArray()) {
        *ok = false;
        return numbers;
    }
    for (const QJsonValue &value : document.array()) {
        const double number = value.toDouble(-1);
        if (!value.isDouble() || !std::isfinite(number) || std::floor(number) != number
            || number < 1 || number > 999) {
            *ok = false;
            return {};
        }
        numbers.append(value.toInt());
    }
    *ok = true;
    return numbers;
}

bool execute(QSqlQuery &query, QString *error) {
    if (query.exec())
        return true;
    *error = query.lastError().text();
    return false;
}

QSet<QString> patternKeysForClaim(const QJsonObject &claim) {
    QSet<QString> keys;
    const QJsonArray savedKeys = claim.value("winningPatterns").toArray();
    for (const QJsonValue &value : savedKeys)
        if (value.isString() && !value.toString().isEmpty())
            keys.insert(value.toString());
    if (!keys.isEmpty())
        return keys;

    const QJsonArray card = claim.value("card").toArray();
    const QJsonArray winningLines = claim.value("winningLines").toArray();
    if (card.size() != 25)
        return keys;
    QList<QPair<QString, QList<int>>> patterns;
    for (int row = 0; row < 5; ++row) {
        QList<int> indices;
        for (int column = 0; column < 5; ++column)
            indices.append(row * 5 + column);
        patterns.append({"row-" + QString::number(row), indices});
    }
    for (int column = 0; column < 5; ++column) {
        QList<int> indices;
        for (int row = 0; row < 5; ++row)
            indices.append(row * 5 + column);
        patterns.append({"column-" + QString::number(column), indices});
    }
    QList<int> diagonalA, diagonalB;
    for (int i = 0; i < 5; ++i) {
        diagonalA.append(i * 5 + i);
        diagonalB.append(i * 5 + 4 - i);
    }
    patterns.append({"diagonal-main", diagonalA});
    patterns.append({"diagonal-anti", diagonalB});

    for (const QJsonValue &lineValue : winningLines) {
        QSet<int> winningNumbers;
        for (const QJsonValue &value : lineValue.toArray())
            winningNumbers.insert(value.toInt());
        for (const auto &pattern : patterns) {
            QSet<int> patternNumbers;
            for (int index : pattern.second) {
                const int number = card.at(index).toInt();
                if (number > 0)
                    patternNumbers.insert(number);
            }
            if (patternNumbers == winningNumbers)
                keys.insert(pattern.first);
        }
    }
    return keys;
}

} // namespace

GameStore::GameStore() : m_connectionName("bingo-" + QUuid::createUuid().toString(QUuid::WithoutBraces)) {}

GameStore::~GameStore() {
    if (m_database.isValid()) {
        m_database.close();
        m_database = QSqlDatabase();
        QSqlDatabase::removeDatabase(m_connectionName);
    }
}

bool GameStore::open(const QString &path, QString *error) {
    const QFileInfo fileInfo(path);
    if (!QDir().mkpath(fileInfo.absolutePath())) {
        *error = "Could not create the database directory.";
        return false;
    }
    if (!qEnvironmentVariableIsSet("BINGO_DB_PATH")
        && !QFile::setPermissions(fileInfo.absolutePath(),
                                  QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner)) {
        *error = "Could not secure the application database directory.";
        return false;
    }
    m_database = QSqlDatabase::addDatabase("QSQLITE", m_connectionName);
    m_database.setDatabaseName(path);
    if (!m_database.open()) {
        *error = m_database.lastError().text();
        return false;
    }
    if (!QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner)) {
        *error = "Could not secure the SQLite database file.";
        return false;
    }

    QSqlQuery query(m_database);
    if (!query.exec("PRAGMA foreign_keys = ON") || !query.exec("PRAGMA busy_timeout = 5000")) {
        *error = query.lastError().text();
        return false;
    }
    const QStringList schema = {
        "CREATE TABLE IF NOT EXISTS games ("
        "id INTEGER PRIMARY KEY AUTOINCREMENT, minimum INTEGER NOT NULL, maximum INTEGER NOT NULL, "
        "use_letters INTEGER NOT NULL, remaining_json TEXT NOT NULL, called_json TEXT NOT NULL, "
        "pin_salt BLOB NOT NULL, pin_hash BLOB NOT NULL, active INTEGER NOT NULL, created_at TEXT NOT NULL)",
        "CREATE UNIQUE INDEX IF NOT EXISTS one_active_game ON games(active) WHERE active = 1",
        "CREATE TABLE IF NOT EXISTS players ("
        "id INTEGER PRIMARY KEY AUTOINCREMENT, game_id INTEGER NOT NULL REFERENCES games(id), "
        "nickname TEXT NOT NULL, token_hash TEXT NOT NULL UNIQUE, card_json TEXT NOT NULL, "
        "marks_json TEXT NOT NULL DEFAULT '[]', created_at TEXT NOT NULL, "
        "active INTEGER NOT NULL DEFAULT 1, last_active_at TEXT NOT NULL DEFAULT '', "
        "UNIQUE(game_id, card_json))",
        "CREATE TABLE IF NOT EXISTS claims ("
        "id INTEGER PRIMARY KEY AUTOINCREMENT, game_id INTEGER NOT NULL REFERENCES games(id), "
        "player_id INTEGER NOT NULL REFERENCES players(id), claim_json TEXT NOT NULL, "
        "valid INTEGER NOT NULL, decision TEXT NOT NULL DEFAULT 'pending', "
        "announced INTEGER NOT NULL DEFAULT 0, created_at TEXT NOT NULL)",
        "CREATE TABLE IF NOT EXISTS winning_patterns ("
        "game_id INTEGER NOT NULL REFERENCES games(id), pattern_key TEXT NOT NULL, "
        "claim_id INTEGER NOT NULL REFERENCES claims(id), player_id INTEGER NOT NULL REFERENCES players(id), "
        "PRIMARY KEY(game_id, pattern_key))"
    };
    for (const QString &statement : schema) {
        if (!query.exec(statement)) {
            *error = query.lastError().text();
            return false;
        }
    }

    QSet<QString> playerColumns;
    if (!query.exec("PRAGMA table_info(players)")) {
        *error = query.lastError().text();
        return false;
    }
    while (query.next())
        playerColumns.insert(query.value(1).toString());
    if (!playerColumns.contains("active") && !query.exec(
            "ALTER TABLE players ADD COLUMN active INTEGER NOT NULL DEFAULT 1")) {
        *error = query.lastError().text();
        return false;
    }
    if (!playerColumns.contains("last_active_at") && !query.exec(
            "ALTER TABLE players ADD COLUMN last_active_at TEXT NOT NULL DEFAULT ''")) {
        *error = query.lastError().text();
        return false;
    }
    if (!query.exec("UPDATE players SET last_active_at = created_at WHERE last_active_at = ''")) {
        *error = query.lastError().text();
        return false;
    }
    QSet<QString> claimColumns;
    if (!query.exec("PRAGMA table_info(claims)")) {
        *error = query.lastError().text();
        return false;
    }
    while (query.next())
        claimColumns.insert(query.value(1).toString());
    if (!claimColumns.contains("announced") && !query.exec(
            "ALTER TABLE claims ADD COLUMN announced INTEGER NOT NULL DEFAULT 0")) {
        *error = query.lastError().text();
        return false;
    }

    QSqlQuery confirmedClaims(m_database);
    if (!confirmedClaims.exec("SELECT id, game_id, player_id, claim_json FROM claims "
                              "WHERE valid = 1 AND decision = 'confirmed'")) {
        *error = confirmedClaims.lastError().text();
        return false;
    }
    while (confirmedClaims.next()) {
        const QJsonDocument claimDocument =
            QJsonDocument::fromJson(confirmedClaims.value(3).toByteArray());
        if (!claimDocument.isObject()) {
            *error = "A previously confirmed claim is invalid.";
            return false;
        }
        const QSet<QString> patterns = patternKeysForClaim(claimDocument.object());
        if (patterns.isEmpty()) {
            *error = "A previously confirmed claim has no winning pattern to restore.";
            return false;
        }
        for (const QString &pattern : patterns) {
            QSqlQuery insertPattern(m_database);
            insertPattern.prepare("INSERT OR IGNORE INTO winning_patterns "
                                  "(game_id, pattern_key, claim_id, player_id) VALUES (?, ?, ?, ?)");
            insertPattern.addBindValue(confirmedClaims.value(1));
            insertPattern.addBindValue(pattern);
            insertPattern.addBindValue(confirmedClaims.value(0));
            insertPattern.addBindValue(confirmedClaims.value(2));
            if (!execute(insertPattern, error))
                return false;
        }
    }
    return true;
}

bool GameStore::loadActiveGame(SavedGame *game, bool *found, QString *error) {
    QSqlQuery query(m_database);
    query.prepare("SELECT id, minimum, maximum, use_letters, remaining_json, called_json, pin_salt, pin_hash "
                  "FROM games WHERE active = 1 ORDER BY id DESC LIMIT 1");
    if (!execute(query, error))
        return false;
    *found = query.next();
    if (!*found)
        return true;

    game->id = query.value(0).toLongLong();
    game->minimum = query.value(1).toInt();
    game->maximum = query.value(2).toInt();
    game->useLetters = query.value(3).toBool();
    game->remaining = numbersFromJson(query.value(4).toByteArray(), found);
    if (!*found) {
        *error = "The saved remaining draw order is invalid.";
        return false;
    }
    game->called = numbersFromJson(query.value(5).toByteArray(), found);
    if (!*found) {
        *error = "The saved called-number history is invalid.";
        return false;
    }
    game->pinSalt = query.value(6).toByteArray();
    game->pinHash = query.value(7).toByteArray();
    return true;
}

bool GameStore::createGame(const SavedGame &game, qint64 *id, QString *error) {
    QSqlQuery query(m_database);
    query.prepare("INSERT INTO games (minimum, maximum, use_letters, remaining_json, called_json, "
                  "pin_salt, pin_hash, active, created_at) VALUES (?, ?, ?, ?, ?, ?, ?, 1, ?)");
    query.addBindValue(game.minimum);
    query.addBindValue(game.maximum);
    query.addBindValue(game.useLetters);
    query.addBindValue(QJsonDocument(numbersToJson(game.remaining)).toJson(QJsonDocument::Compact));
    query.addBindValue(QJsonDocument(numbersToJson(game.called)).toJson(QJsonDocument::Compact));
    query.addBindValue(game.pinSalt);
    query.addBindValue(game.pinHash);
    query.addBindValue(QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    if (!execute(query, error))
        return false;
    *id = query.lastInsertId().toLongLong();
    return true;
}

bool GameStore::updateGame(const SavedGame &game, QString *error) {
    QSqlQuery query(m_database);
    query.prepare("UPDATE games SET remaining_json = ?, called_json = ? WHERE id = ? AND active = 1");
    query.addBindValue(QJsonDocument(numbersToJson(game.remaining)).toJson(QJsonDocument::Compact));
    query.addBindValue(QJsonDocument(numbersToJson(game.called)).toJson(QJsonDocument::Compact));
    query.addBindValue(game.id);
    if (!execute(query, error))
        return false;
    if (query.numRowsAffected() != 1) {
        *error = "The active game could not be saved.";
        return false;
    }
    return true;
}

bool GameStore::endGame(qint64 gameId, QString *error) {
    if (gameId == 0)
        return true;
    QSqlQuery query(m_database);
    query.prepare("UPDATE games SET active = 0 WHERE id = ? AND active = 1");
    query.addBindValue(gameId);
    if (!execute(query, error))
        return false;
    if (query.numRowsAffected() != 1) {
        *error = "The active game could not be closed in the database.";
        return false;
    }
    return true;
}

bool GameStore::findPlayer(const QString &tokenHash, qint64 gameId, QJsonObject *player, QString *error) {
    QSqlQuery query(m_database);
    query.prepare("SELECT id, nickname, card_json, marks_json, active, created_at, last_active_at "
                  "FROM players WHERE token_hash = ? AND game_id = ?");
    query.addBindValue(tokenHash);
    query.addBindValue(gameId);
    if (!execute(query, error))
        return false;
    if (!query.next())
        return true;
    const QJsonDocument card = QJsonDocument::fromJson(query.value(2).toByteArray());
    const QJsonDocument marks = QJsonDocument::fromJson(query.value(3).toByteArray());
    if (!card.isArray() || !marks.isArray() || card.array().size() != 25 || card.array().at(12).toInt() != 0) {
        *error = "The saved player card is invalid.";
        return false;
    }
    QSet<int> cardNumbers;
    for (qsizetype i = 0; i < card.array().size(); ++i) {
        const QJsonValue value = card.array().at(i);
        const double number = value.toDouble(-1);
        if (!value.isDouble() || !std::isfinite(number) || std::floor(number) != number
            || (i == 12 ? number != 0 : number < 1 || number > 75)
            || (number != 0 && cardNumbers.contains(int(number)))) {
            *error = "The saved player card is invalid.";
            return false;
        }
        if (number != 0)
            cardNumbers.insert(int(number));
    }
    QSet<int> markedNumbers;
    for (const QJsonValue &value : marks.array()) {
        const double number = value.toDouble(-1);
        if (!value.isDouble() || !std::isfinite(number) || std::floor(number) != number
            || number < 1 || number > 75 || !cardNumbers.contains(int(number))
            || markedNumbers.contains(int(number))) {
            *error = "The saved player marks are invalid.";
            return false;
        }
        markedNumbers.insert(int(number));
    }
    player->insert("id", query.value(0).toLongLong());
    player->insert("nickname", query.value(1).toString());
    player->insert("card", card.array());
    player->insert("marks", marks.array());
    player->insert("active", query.value(4).toBool());
    player->insert("createdAt", query.value(5).toString());
    player->insert("lastActiveAt", query.value(6).toString());
    return true;
}

bool GameStore::createPlayer(qint64 gameId, const QString &nickname, const QString &tokenHash,
                             const QJsonArray &card, qint64 *playerId, QString *error) {
    QSqlQuery query(m_database);
    query.prepare("INSERT INTO players (game_id, nickname, token_hash, card_json, marks_json, created_at, "
                  "active, last_active_at) VALUES (?, ?, ?, ?, '[]', ?, 1, ?)");
    query.addBindValue(gameId);
    query.addBindValue(nickname);
    query.addBindValue(tokenHash);
    query.addBindValue(QJsonDocument(card).toJson(QJsonDocument::Compact));
    const QString now = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    query.addBindValue(now);
    query.addBindValue(now);
    if (!execute(query, error))
        return false;
    *playerId = query.lastInsertId().toLongLong();
    return true;
}

bool GameStore::setPlayerActive(qint64 playerId, bool active, QString *error) {
    QSqlQuery query(m_database);
    query.prepare("UPDATE players SET active = ?, last_active_at = ? WHERE id = ?");
    query.addBindValue(active);
    query.addBindValue(QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    query.addBindValue(playerId);
    if (!execute(query, error))
        return false;
    if (query.numRowsAffected() != 1) {
        *error = "The player session could not be updated.";
        return false;
    }
    return true;
}

bool GameStore::touchPlayer(qint64 playerId, QString *error) {
    QSqlQuery query(m_database);
    query.prepare("UPDATE players SET last_active_at = ? WHERE id = ? AND active = 1");
    query.addBindValue(QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    query.addBindValue(playerId);
    return execute(query, error);
}

QJsonArray GameStore::players(qint64 gameId, QString *error) const {
    QJsonArray result;
    QSqlQuery query(m_database);
    query.prepare("SELECT id, nickname, card_json, marks_json, active, created_at, last_active_at "
                  "FROM players WHERE game_id = ? ORDER BY id");
    query.addBindValue(gameId);
    if (!execute(query, error))
        return {};
    while (query.next()) {
        const QJsonDocument card = QJsonDocument::fromJson(query.value(2).toByteArray());
        const QJsonDocument marks = QJsonDocument::fromJson(query.value(3).toByteArray());
        if (!card.isArray() || card.array().size() != 25 || !marks.isArray()) {
            *error = "A saved player session is invalid.";
            return {};
        }
        result.append(QJsonObject{
            {"id", query.value(0).toLongLong()},
            {"nickname", query.value(1).toString()},
            {"card", card.array()},
            {"marks", marks.array()},
            {"active", query.value(4).toBool()},
            {"createdAt", query.value(5).toString()},
            {"lastActiveAt", query.value(6).toString()}
        });
    }
    return result;
}

bool GameStore::updateMarks(qint64 playerId, const QJsonArray &marks, QString *error) {
    QSqlQuery query(m_database);
    query.prepare("UPDATE players SET marks_json = ? WHERE id = ?");
    query.addBindValue(QJsonDocument(marks).toJson(QJsonDocument::Compact));
    query.addBindValue(playerId);
    if (!execute(query, error))
        return false;
    if (query.numRowsAffected() != 1) {
        *error = "The player's marks could not be saved.";
        return false;
    }
    return true;
}

bool GameStore::createClaim(qint64 gameId, qint64 playerId, const QJsonObject &claim, qint64 *claimId,
                            QString *error) {
    QSqlQuery query(m_database);
    query.prepare("INSERT INTO claims (game_id, player_id, claim_json, valid, created_at) "
                  "VALUES (?, ?, ?, ?, ?)");
    query.addBindValue(gameId);
    query.addBindValue(playerId);
    query.addBindValue(QJsonDocument(claim).toJson(QJsonDocument::Compact));
    query.addBindValue(claim.value("valid").toBool());
    query.addBindValue(QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    if (!execute(query, error))
        return false;
    *claimId = query.lastInsertId().toLongLong();
    return true;
}

QJsonArray GameStore::claims(qint64 gameId, QString *error) const {
    QJsonArray result;
    QSqlQuery query(m_database);
    query.prepare("SELECT id, player_id, claim_json, valid, decision, created_at, announced FROM claims "
                  "WHERE game_id = ? ORDER BY id DESC");
    query.addBindValue(gameId);
    if (!execute(query, error))
        return {};
    while (query.next()) {
        const QJsonDocument document = QJsonDocument::fromJson(query.value(2).toByteArray());
        if (!document.isObject()) {
            *error = "A saved claim is invalid.";
            return {};
        }
        QJsonObject claim = document.object();
        claim.insert("id", query.value(0).toLongLong());
        claim.insert("playerId", query.value(1).toLongLong());
        claim.insert("valid", query.value(3).toBool());
        claim.insert("decision", query.value(4).toString());
        claim.insert("createdAt", query.value(5).toString());
        claim.insert("announced", query.value(6).toBool());
        result.append(claim);
    }
    return result;
}

bool GameStore::decideClaim(qint64 gameId, qint64 claimId, const QString &decision, QString *error) {
    if (!m_database.transaction()) {
        *error = m_database.lastError().text();
        return false;
    }
    QSqlQuery query(m_database);
    query.prepare("SELECT claim_json, valid FROM claims WHERE id = ? AND game_id = ? AND decision = 'pending'");
    query.addBindValue(claimId);
    query.addBindValue(gameId);
    if (!execute(query, error) || !query.next()) {
        if (error->isEmpty())
            *error = "That claim is no longer awaiting review.";
        m_database.rollback();
        return false;
    }
    const QJsonObject claim = QJsonDocument::fromJson(query.value(0).toByteArray()).object();
    const bool valid = query.value(1).toBool();
    if (decision == "confirmed") {
        if (!valid) {
            *error = "Only a valid claim can be confirmed.";
            m_database.rollback();
            return false;
        }
        const QSet<QString> patterns = patternKeysForClaim(claim);
        if (patterns.isEmpty()) {
            *error = "This claim does not contain a winning pattern to lock.";
            m_database.rollback();
            return false;
        }
        int inserted = 0;
        for (const QString &pattern : patterns) {
            QSqlQuery insert(m_database);
            insert.prepare("INSERT OR IGNORE INTO winning_patterns "
                           "(game_id, pattern_key, claim_id, player_id) "
                           "SELECT ?, ?, ?, player_id FROM claims WHERE id = ? AND game_id = ?");
            insert.addBindValue(gameId);
            insert.addBindValue(pattern);
            insert.addBindValue(claimId);
            insert.addBindValue(claimId);
            insert.addBindValue(gameId);
            if (!execute(insert, error)) {
                m_database.rollback();
                return false;
            }
            inserted += insert.numRowsAffected();
        }
        if (inserted == 0) {
            *error = "Another confirmed winner has already claimed this pattern.";
            m_database.rollback();
            return false;
        }
    }

    query.prepare("UPDATE claims SET decision = ? WHERE id = ? AND game_id = ? AND decision = 'pending'");
    query.addBindValue(decision);
    query.addBindValue(claimId);
    query.addBindValue(gameId);
    if (!execute(query, error) || query.numRowsAffected() != 1) {
        *error = "That claim is no longer awaiting review.";
        m_database.rollback();
        return false;
    }
    if (!m_database.commit()) {
        *error = m_database.lastError().text();
        m_database.rollback();
        return false;
    }
    return true;
}

bool GameStore::setClaimAnnouncement(qint64 gameId, qint64 claimId, bool announce, QString *error) {
    if (!m_database.transaction()) {
        *error = m_database.lastError().text();
        return false;
    }
    QSqlQuery query(m_database);
    if (!announce) {
        query.prepare("UPDATE claims SET announced = 0 WHERE game_id = ? AND announced = 1");
        query.addBindValue(gameId);
        if (!execute(query, error)) {
            m_database.rollback();
            return false;
        }
    } else {
        query.prepare("SELECT 1 FROM claims WHERE id = ? AND game_id = ? "
                      "AND decision = 'confirmed' AND valid = 1");
        query.addBindValue(claimId);
        query.addBindValue(gameId);
        if (!execute(query, error) || !query.next()) {
            if (error->isEmpty())
                *error = "Only a confirmed valid winner can be shown on the TV.";
            m_database.rollback();
            return false;
        }
        QSqlQuery clear(m_database);
        clear.prepare("UPDATE claims SET announced = 0 WHERE game_id = ?");
        clear.addBindValue(gameId);
        if (!execute(clear, error)) {
            m_database.rollback();
            return false;
        }
        query.prepare("UPDATE claims SET announced = 1 WHERE id = ? AND game_id = ?");
        query.addBindValue(claimId);
        query.addBindValue(gameId);
        if (!execute(query, error) || query.numRowsAffected() != 1) {
            if (error->isEmpty())
                *error = "The winner announcement could not be saved.";
            m_database.rollback();
            return false;
        }
    }
    if (!m_database.commit()) {
        *error = m_database.lastError().text();
        m_database.rollback();
        return false;
    }
    return true;
}

QSet<QString> GameStore::winningPatterns(qint64 gameId, QString *error) const {
    QSet<QString> result;
    QSqlQuery query(m_database);
    query.prepare("SELECT pattern_key FROM winning_patterns WHERE game_id = ?");
    query.addBindValue(gameId);
    if (!execute(query, error))
        return {};
    while (query.next())
        result.insert(query.value(0).toString());
    return result;
}

QJsonObject GameStore::publicAnnouncement(qint64 gameId, QString *error) const {
    QSqlQuery query(m_database);
    query.prepare("SELECT players.nickname FROM claims "
                  "JOIN players ON players.id = claims.player_id AND players.game_id = claims.game_id "
                  "WHERE claims.game_id = ? AND claims.announced = 1 "
                  "AND claims.decision = 'confirmed' AND claims.valid = 1 "
                  "ORDER BY claims.id DESC LIMIT 1");
    query.addBindValue(gameId);
    if (!execute(query, error) || !query.next())
        return {};
    return {{"nickname", query.value(0).toString()}};
}
