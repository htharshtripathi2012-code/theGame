#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QSqlDatabase>
#include <QSet>
#include <QString>

struct SavedGame {
    qint64 id = 0;
    int minimum = 1;
    int maximum = 75;
    bool useLetters = false;
    QList<int> remaining;
    QList<int> called;
    QByteArray pinSalt;
    QByteArray pinHash;
};

class GameStore {
public:
    GameStore();
    ~GameStore();

    bool open(const QString &path, QString *error);
    bool loadActiveGame(SavedGame *game, bool *found, QString *error);
    bool createGame(const SavedGame &game, qint64 *id, QString *error);
    bool updateGame(const SavedGame &game, QString *error);
    bool endGame(qint64 gameId, QString *error);
    bool findPlayer(const QString &tokenHash, qint64 gameId, QJsonObject *player, QString *error);
    bool createPlayer(qint64 gameId, const QString &nickname, const QString &tokenHash,
                      const QJsonArray &card, qint64 *playerId, QString *error);
    bool setPlayerActive(qint64 playerId, bool active, QString *error);
    bool touchPlayer(qint64 playerId, QString *error);
    QJsonArray players(qint64 gameId, QString *error) const;
    bool updateMarks(qint64 playerId, const QJsonArray &marks, QString *error);
    bool createClaim(qint64 gameId, qint64 playerId, const QJsonObject &claim, qint64 *claimId,
                     QString *error);
    QJsonArray claims(qint64 gameId, QString *error) const;
    bool decideClaim(qint64 gameId, qint64 claimId, const QString &decision, QString *error);
    bool setClaimAnnouncement(qint64 gameId, qint64 claimId, bool announce, QString *error);
    QSet<QString> winningPatterns(qint64 gameId, QString *error) const;
    QJsonObject publicAnnouncement(qint64 gameId, QString *error) const;

private:
    QSqlDatabase m_database;
    QString m_connectionName;
};
