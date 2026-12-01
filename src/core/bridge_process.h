#pragma once

#include "settings.h"

#include <QObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTimer>

namespace leansip {

// Runs a profile's [bridge] helper (settings::Bridge): a tunnel or gateway the account
// registers through. leansipd starts it before baresip and stops it with the daemon.
//
// - Environment: the daemon's, plus LEANSIP_* from the profile, plus bridge.env.
// - A stdout line beginning with "READY" emits ready(line); the bridge may print it again
//   after reconnecting.
// - stdout and stderr go out line by line through output() (for the daemon log).
// - When it exits on its own it is started again after 1, 2, 5, 10, 30, 60 s; the series
//   restarts once a run lasted a minute.
class BridgeProcess : public QObject {
    Q_OBJECT
public:
    explicit BridgeProcess(QObject *parent = nullptr);
    ~BridgeProcess() override;

    // The LEANSIP_* variables for `profile`; `password` is the resolved password (may be empty).
    static QProcessEnvironment environment(const settings::Profile &profile, const QString &password,
                                           const QString &runtimeDir,
                                           const QProcessEnvironment &base = QProcessEnvironment::systemEnvironment());

    // Starts `bridge.command` with `env`. False (and lastError()) if it cannot be executed.
    bool start(const settings::Bridge &bridge, const QProcessEnvironment &env);
    // SIGTERM, then SIGKILL after `graceMs`. No restart afterwards. Blocks at most graceMs + 1 s.
    void stop(int graceMs = 3000);
    // Blocks (with an event loop) until READY, exit, stop() or `timeoutMs`; true on READY.
    bool waitForReady(int timeoutMs);

    bool isRunning() const { return m_proc.state() != QProcess::NotRunning; }
    bool isReady() const { return m_ready; }
    QString lastError() const { return m_error; }

    // For tests: restart delays in ms (default 1 s .. 60 s).
    void setRestartDelays(const QList<int> &ms) { m_delays = ms; }

signals:
    void ready(const QString &line);
    void output(const QString &line);
    void exited(int code);
    void stopped(); // stop() was called

private:
    void launch();
    void readLines(QProcess::ProcessChannel channel);
    void onFinished(int code, QProcess::ExitStatus status);

    QProcess m_proc;
    settings::Bridge m_bridge;
    QProcessEnvironment m_env;
    QByteArray m_buf[2];
    bool m_ready = false;
    bool m_stopping = false;
    QString m_error;
    QList<int> m_delays{1000, 2000, 5000, 10000, 30000, 60000};
    int m_attempt = 0;
    QTimer m_restart;
    QTimer m_stable;
};

} // namespace leansip
