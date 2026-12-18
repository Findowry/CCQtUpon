#include "api/CoolerControlClient.h"

#include <QByteArray>
#include <QHostAddress>
#include <QObject>
#include <QPointer>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <QTimer>

#include <functional>

namespace {

struct MockResponse {
    int statusCode = 200;
    QByteArray body = "{}";
    QByteArray extraHeaders;
    int delayMs = 0;
};

class MockHttpServer : public QObject {
    Q_OBJECT

public:
    using Handler = std::function<MockResponse(const QByteArray& method, const QByteArray& path)>;

    explicit MockHttpServer(QObject* parent = nullptr)
        : QObject(parent)
    {
        connect(&m_server, &QTcpServer::newConnection, this, &MockHttpServer::onNewConnection);
    }

    bool start()
    {
        return m_server.listen(QHostAddress::LocalHost, 0);
    }

    QString baseUrl() const
    {
        return QStringLiteral("http://127.0.0.1:%1").arg(m_server.serverPort());
    }

    void setHandler(Handler handler)
    {
        m_handler = std::move(handler);
    }

private slots:
    void onNewConnection()
    {
        while (QTcpSocket* sock = m_server.nextPendingConnection()) {
            auto* buf = new QByteArray();
            connect(sock, &QTcpSocket::disconnected, sock, [sock, buf]() {
                delete buf;
                sock->deleteLater();
            });
            connect(sock, &QTcpSocket::readyRead, this, [this, sock, buf]() {
                buf->append(sock->readAll());
                const int headerEnd = buf->indexOf("\r\n\r\n");
                if (headerEnd < 0) {
                    return;
                }
                const int lineEnd = buf->indexOf("\r\n");
                const QList<QByteArray> parts = buf->left(lineEnd).split(' ');
                const QByteArray method = parts.size() >= 1 ? parts.at(0) : QByteArrayLiteral("GET");
                const QByteArray path = parts.size() >= 2 ? parts.at(1) : QByteArrayLiteral("/");
                buf->clear();

                MockResponse resp;
                if (m_handler) {
                    resp = m_handler(method, path);
                }

                auto sendReply = [sockPtr = QPointer<QTcpSocket>(sock), resp]() {
                    if (!sockPtr || sockPtr->state() != QAbstractSocket::ConnectedState) {
                        return;
                    }
                    QByteArray raw;
                    raw += "HTTP/1.1 " + QByteArray::number(resp.statusCode) + " OK\r\n";
                    raw += "Content-Type: application/json\r\n";
                    raw += "Content-Length: " + QByteArray::number(resp.body.size()) + "\r\n";
                    raw += "Connection: close\r\n";
                    if (!resp.extraHeaders.isEmpty()) {
                        raw += resp.extraHeaders;
                        if (!resp.extraHeaders.endsWith("\r\n")) {
                            raw += "\r\n";
                        }
                    }
                    raw += "\r\n";
                    raw += resp.body;
                    sockPtr->write(raw);
                    sockPtr->flush();
                    sockPtr->disconnectFromHost();
                };

                if (resp.delayMs > 0) {
                    QTimer::singleShot(resp.delayMs, this, sendReply);
                } else {
                    sendReply();
                }
            });
        }
    }

private:
    QTcpServer m_server;
    Handler m_handler;
};

const QByteArray kValidHealthJson =
    R"({"status":"Runnable","details":{"uptime":"00:01:00","version":"5.1.1","warnings":0,"errors":0},"system":{"name":"mock"}})";

MockResponse defaultConnectedMetadata(const QByteArray& path, quint32 rpm = 2000)
{
    if (path == "/handshake") {
        return {200, R"({"shake":true})", {}, 0};
    }
    if (path == "/health") {
        return {200, kValidHealthJson, {}, 0};
    }
    if (path == "/devices") {
        return {200, R"({"devices":[]})", {}, 0};
    }
    if (path == "/modes") {
        return {200, R"({"modes":[]})", {}, 0};
    }
    if (path == "/modes-active") {
        return {200, R"({"current_mode_uid":null,"previous_mode_uid":null})", {}, 0};
    }
    if (path == "/profiles") {
        return {200, R"({"profiles":[]})", {}, 0};
    }
    if (path == "/functions") {
        return {200, R"({"functions":[]})", {}, 0};
    }
    if (path == "/settings/overrides") {
        return {200, R"({"devices":{}})", {}, 0};
    }
    if (path == "/status") {
        const QByteArray body =
            QByteArrayLiteral(R"({"devices":[{"type":"Hwmon","type_index":1,"uid":"dev1","status_history":[{"timestamp":"2026-12-18T00:00:00Z","channels":[{"name":"fan1","rpm":)")
            + QByteArray::number(rpm)
            + QByteArrayLiteral(R"(,"duty":40.0}]}]}]})");
        return {200, body, {}, 0};
    }
    return {404, R"({"error":"not found"})", {}, 0};
}

} // namespace

class ClientTests : public QObject {
    Q_OBJECT

private slots:
    void test401StopsAuthThrottleSpam()
    {
        MockHttpServer server;
        QVERIFY(server.start());

        int healthHits = 0;
        int handshakeHits = 0;
        server.setHandler([&](const QByteArray&, const QByteArray& path) -> MockResponse {
            if (path == "/health") {
                ++healthHits;
                return {401, R"({"error":"unauthorized"})", {}, 0};
            }
            if (path == "/handshake") {
                ++handshakeHits;
                return {200, R"({"shake":true})", {}, 0};
            }
            return {404, "{}", {}, 0};
        });

        ccqt::CoolerControlClient client;
        client.setPollingIntervals(40, 40);
        QSignalSpy authSpy(&client, &ccqt::CoolerControlClient::authenticationRequired);

        ccqt::ConnectionConfig cfg;
        cfg.baseUrl = server.baseUrl();
        cfg.accessToken = QStringLiteral("cc_bad_token");
        client.setConfig(cfg, true);

        QTRY_VERIFY_WITH_TIMEOUT(client.state() == ccqt::ConnectionState::AuthError, 2000);
        QTRY_VERIFY_WITH_TIMEOUT(handshakeHits >= 2, 2000);
        QCOMPARE(healthHits, 1);
        QVERIFY(!authSpy.isEmpty());
        QVERIFY(authSpy.first().first().toString().contains(QStringLiteral("401")));
    }

    void test403ReadStopsInfiniteLoopAndReports403()
    {
        MockHttpServer server;
        QVERIFY(server.start());

        int healthHits = 0;
        int handshakeHits = 0;
        server.setHandler([&](const QByteArray&, const QByteArray& path) -> MockResponse {
            if (path == "/health") {
                ++healthHits;
                return {403, R"({"error":"forbidden"})", {}, 0};
            }
            if (path == "/handshake") {
                ++handshakeHits;
                return {200, R"({"shake":true})", {}, 0};
            }
            return {404, "{}", {}, 0};
        });

        ccqt::CoolerControlClient client;
        client.setPollingIntervals(40, 40);
        QSignalSpy authSpy(&client, &ccqt::CoolerControlClient::authenticationRequired);

        ccqt::ConnectionConfig cfg;
        cfg.baseUrl = server.baseUrl();
        cfg.accessToken = QStringLiteral("cc_restricted_token");
        client.setConfig(cfg, true);

        QTRY_VERIFY_WITH_TIMEOUT(client.state() == ccqt::ConnectionState::AuthError, 2000);
        QTRY_VERIFY_WITH_TIMEOUT(handshakeHits >= 2, 2000);
        QCOMPARE(healthHits, 1);
        QVERIFY(!authSpy.isEmpty());
        const QString msg = authSpy.first().first().toString();
        QVERIFY(msg.contains(QStringLiteral("403")));
        QVERIFY(!msg.contains(QStringLiteral("401")));
    }

    void test429RetryAfterPausesAndRecovers()
    {
        MockHttpServer server;
        QVERIFY(server.start());

        int healthHits = 0;
        server.setHandler([&](const QByteArray&, const QByteArray& path) -> MockResponse {
            if (path == "/health") {
                ++healthHits;
                if (healthHits == 1) {
                    return {429, R"({"error":"too many requests"})", "Retry-After: 1\r\n", 0};
                }
            }
            return defaultConnectedMetadata(path);
        });

        ccqt::CoolerControlClient client;
        client.setPollingIntervals(80, 80);
        QSignalSpy rateSpy(&client, &ccqt::CoolerControlClient::rateLimited);

        ccqt::ConnectionConfig cfg;
        cfg.baseUrl = server.baseUrl();
        cfg.accessToken = QStringLiteral("cc_valid_token");
        client.setConfig(cfg, true);

        QTRY_VERIFY_WITH_TIMEOUT(client.state() == ccqt::ConnectionState::RateLimited, 2000);
        QCOMPARE(rateSpy.count(), 1);
        QCOMPARE(rateSpy.first().first().toInt(), 1);

        QTRY_VERIFY_WITH_TIMEOUT(client.state() == ccqt::ConnectionState::Connected, 3000);
        QVERIFY(healthHits >= 2);
    }

    void testGenerationRaceOnReconnect()
    {
        MockHttpServer server;
        QVERIFY(server.start());

        int statusHits = 0;
        bool slowFirstStatus = true;
        server.setHandler([&](const QByteArray&, const QByteArray& path) -> MockResponse {
            if (path == "/status") {
                ++statusHits;
                if (slowFirstStatus) {
                    slowFirstStatus = false;
                    // Simulate slow stale session reply that would fail or clear in-flight flag
                    return {500, R"({"error":"stale session error"})", {}, 220};
                }
                return defaultConnectedMetadata(path, 3333);
            }
            return defaultConnectedMetadata(path, 3333);
        });

        ccqt::CoolerControlClient client;
        client.setPollingIntervals(50, 50);
        QSignalSpy statusSpy(&client, &ccqt::CoolerControlClient::statusUpdated);

        ccqt::ConnectionConfig cfg;
        cfg.baseUrl = server.baseUrl();
        cfg.accessToken = QStringLiteral("cc_valid_token");
        client.setConfig(cfg, true);

        // Wait until the first (slow) /status request has reached the server.
        QTRY_VERIFY_WITH_TIMEOUT(statusHits >= 1, 2000);

        // Reconnect while session 1's /status is still in flight (bumping m_sessionGen).
        client.connectToDaemon();

        QTRY_VERIFY_WITH_TIMEOUT(client.state() == ccqt::ConnectionState::Connected, 2000);
        QTRY_VERIFY_WITH_TIMEOUT(statusSpy.count() >= 2, 2000);

        // Wait past the delayed stale reply and ensure session 2 remains Connected and polling.
        QTest::qWait(300);
        QCOMPARE(client.state(), ccqt::ConnectionState::Connected);
        const auto lastStatuses = statusSpy.last().first().value<QVector<ccqt::DeviceStatus>>();
        QVERIFY(!lastStatuses.isEmpty());
        QCOMPARE(lastStatuses.first().channels.first().rpm.value_or(0), 3333u);
    }

    void testWrite401DoesNotEmitGenericOverwrite()
    {
        MockHttpServer server;
        QVERIFY(server.start());

        server.setHandler([&](const QByteArray& method, const QByteArray& path) -> MockResponse {
            if (method == "PUT" && path == "/devices/dev1/settings/fan1/manual") {
                return {401, R"({"error":"expired token"})", {}, 0};
            }
            return defaultConnectedMetadata(path);
        });

        ccqt::CoolerControlClient client;
        client.setPollingIntervals(200, 200);
        QSignalSpy authSpy(&client, &ccqt::CoolerControlClient::authenticationRequired);
        QSignalSpy writeFailSpy(&client, &ccqt::CoolerControlClient::writeOperationFailed);

        ccqt::ConnectionConfig cfg;
        cfg.baseUrl = server.baseUrl();
        cfg.accessToken = QStringLiteral("cc_valid_token");
        client.setConfig(cfg, true);

        QTRY_VERIFY_WITH_TIMEOUT(client.state() == ccqt::ConnectionState::Connected, 2000);

        client.setChannelManual(QStringLiteral("dev1"), QStringLiteral("fan1"), 55);

        QTRY_VERIFY_WITH_TIMEOUT(client.state() == ccqt::ConnectionState::AuthError, 2000);
        QVERIFY(!authSpy.isEmpty());
        QCOMPARE(writeFailSpy.count(), 0);
    }
};

QTEST_GUILESS_MAIN(ClientTests)
#include "ClientTests.moc"
