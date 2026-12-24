#pragma once

#include <QObject>
#include <QHostAddress>
#include <QHash>
#include <QSet>
#include <QStringList>
#include <QTcpServer>
#include <QTcpSocket>

#include "game_store.h"

class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool sessionStarted READ sessionStarted NOTIFY sessionStartedChanged)
    Q_PROPERTY(int serverPort READ serverPort NOTIFY sessionStartedChanged)
    Q_PROPERTY(QStringList clientUrls READ clientUrls NOTIFY sessionStartedChanged)
    Q_PROPERTY(bool playerCardsAvailable READ playerCardsAvailable NOTIFY sessionStartedChanged)
    Q_PROPERTY(QString currentLabel READ currentLabel NOTIFY gameChanged)
    Q_PROPERTY(QString previousLabel READ previousLabel NOTIFY gameChanged)
    Q_PROPERTY(QString nextLabel READ nextLabel NOTIFY gameChanged)
    Q_PROPERTY(int totalCount READ totalCount NOTIFY gameChanged)
    Q_PROPERTY(int remainingCount READ remainingCount NOTIFY gameChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)

public:
    explicit Backend(QObject *parent = nullptr);
    ~Backend() override;

    bool sessionStarted() const { return m_sessionStarted; }
    int serverPort() const { return m_server.serverPort(); }
    QString serverAddress() const { return m_server.serverAddress().toString(); }
    QStringList clientUrls() const { return m_clientUrls; }
    bool playerCardsAvailable() const { return m_sessionStarted && m_minimum == 1 && m_maximum == 75; }
    QString currentLabel() const { return m_currentLabel; }
    QString previousLabel() const { return m_previousLabel; }
    QString nextLabel() const { return m_remaining.isEmpty() ? QString() : formatNumber(m_remaining.first()); }
    int totalCount() const { return m_totalCount; }
    int remainingCount() const { return m_remaining.size(); }
    QString error() const { return m_error; }

    QString formatNumber(int number) const;
    Q_INVOKABLE bool startSession(int minimum, int maximum, bool useLetters, const QString &adminPin);
    Q_INVOKABLE bool drawNumber();
    Q_INVOKABLE void stopSession();

signals:
    void sessionStartedChanged();
    void gameChanged();
    void errorChanged();

private:
    bool initializeStore();
    bool restoreActiveGame();
    bool updateClientUrls();
    bool authenticateAdmin(const QByteArray &request) const;
    QString cookieValue(const QByteArray &request, const QByteArray &name) const;
    bool findPlayer(const QByteArray &request, QJsonObject *player, QString *error);
    QJsonArray newPlayerCard() const;
    bool checkClaim(const QJsonObject &player, QJsonObject *claim, QString *error) const;
    void acceptConnections();
    void readRequest(QTcpSocket *socket);
    void handleRequest(QTcpSocket *socket, const QByteArray &request, const QByteArray &body);
    void sendPublicState(QTcpSocket *socket);
    void sendAdminState(QTcpSocket *socket);
    void broadcastState();
    QByteArray publicStateJson() const;
    QByteArray adminStateJson() const;
    void respond(QTcpSocket *socket, int status, const QByteArray &reason, const QByteArray &contentType,
                 const QByteArray &body, const QByteArray &corsHeaders = {},
                 const QByteArray &extraHeaders = {});

    QTcpServer m_server;
    QHostAddress m_bindAddress;
    GameStore m_store;
    QList<QTcpSocket *> m_publicEventClients;
    QList<QTcpSocket *> m_adminEventClients;
    QList<int> m_remaining;
    QList<int> m_called;
    QStringList m_clientUrls;
    QString m_currentLabel;
    QString m_previousLabel;
    QString m_error;
    QSet<QString> m_adminTokens;
    QHash<QString, QPair<int, qint64>> m_loginAttempts;
    QByteArray m_pinSalt;
    QByteArray m_pinHash;
    int m_minimum = 1;
    int m_maximum = 75;
    int m_totalCount = 0;
    qint64 m_gameId = 0;
    bool m_useLetters = false;
    bool m_sessionStarted = false;
    bool m_storeReady = false;
};
