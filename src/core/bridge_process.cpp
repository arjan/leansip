#include "bridge_process.h"

#include <QEventLoop>

namespace leansip {

BridgeProcess::BridgeProcess(QObject *parent) : QObject(parent)
{
    m_restart.setSingleShot(true);
    m_stable.setSingleShot(true);
    connect(&m_restart, &QTimer::timeout, this, &BridgeProcess::launch);
    connect(&m_stable, &QTimer::timeout, this, [this] { m_attempt = 0; });
    connect(&m_proc, &QProcess::readyReadStandardOutput, this, [this] { readLines(QProcess::StandardOutput); });
    connect(&m_proc, &QProcess::readyReadStandardError, this, [this] { readLines(QProcess::StandardError); });
    connect(&m_proc, &QProcess::finished, this, &BridgeProcess::onFinished);
    connect(&m_proc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart) {
            m_error = m_proc.errorString();
            emit output(QStringLiteral("bridge: cannot start: %1").arg(m_error));
            onFinished(-1, QProcess::CrashExit);
        }
    });
}

BridgeProcess::~BridgeProcess()
{
    stop(1000);
}

QProcessEnvironment BridgeProcess::environment(const settings::Profile &profile, const QString &password,
                                               const QString &runtimeDir, const QProcessEnvironment &base)
{
    QProcessEnvironment env = base;
    env.insert(QStringLiteral("LEANSIP_PROFILE"), profile.name);
    env.insert(QStringLiteral("LEANSIP_AOR"), profile.aor);
    env.insert(QStringLiteral("LEANSIP_AUTH_USER"), profile.authUser);
    env.insert(QStringLiteral("LEANSIP_PASSWORD"), password);
    env.insert(QStringLiteral("LEANSIP_OUTBOUND"), profile.outbound);
    env.insert(QStringLiteral("LEANSIP_RUNTIME_DIR"), runtimeDir);
    if (profile.bridge)
        for (auto it = profile.bridge->env.cbegin(); it != profile.bridge->env.cend(); ++it)
            env.insert(it.key(), it.value());
    return env;
}

bool BridgeProcess::start(const settings::Bridge &bridge, const QProcessEnvironment &env)
{
    stop();
    m_bridge = bridge;
    m_env = env;
    m_attempt = 0;
    m_stopping = false;
    m_error.clear();
    launch();
    if (!m_proc.waitForStarted(5000)) {
        m_error = m_proc.errorString();
        return false;
    }
    return true;
}

void BridgeProcess::launch()
{
    if (m_stopping || m_bridge.command.isEmpty())
        return;
    m_ready = false;
    m_buf[0].clear();
    m_buf[1].clear();
    m_proc.setProcessEnvironment(m_env);
    m_proc.setProgram(m_bridge.command.first());
    m_proc.setArguments(m_bridge.command.mid(1));
    // Arguments are not secret by contract (secrets go in env); log the program only.
    emit output(QStringLiteral("bridge: starting %1").arg(m_bridge.command.first()));
    m_proc.start();
    m_stable.start(60000);
}

void BridgeProcess::readLines(QProcess::ProcessChannel channel)
{
    m_proc.setReadChannel(channel);
    QByteArray &buf = m_buf[channel == QProcess::StandardOutput ? 0 : 1];
    buf.append(m_proc.readAll());
    qsizetype nl;
    while ((nl = buf.indexOf('\n')) >= 0) {
        const QString line = QString::fromUtf8(buf.left(nl)).trimmed();
        buf.remove(0, nl + 1);
        if (line.isEmpty())
            continue;
        emit output(QStringLiteral("bridge: ") + line);
        if (channel == QProcess::StandardOutput && line.startsWith(QLatin1String("READY"))) {
            m_ready = true;
            emit ready(line);
        }
    }
}

void BridgeProcess::onFinished(int code, QProcess::ExitStatus)
{
    // A last line without a newline still belongs in the log.
    readLines(QProcess::StandardOutput);
    readLines(QProcess::StandardError);
    for (QByteArray &rest : m_buf) {
        if (const QString line = QString::fromUtf8(rest).trimmed(); !line.isEmpty())
            emit output(QStringLiteral("bridge: ") + line);
        rest.clear();
    }
    m_ready = false;
    m_stable.stop();
    emit exited(code);
    if (m_stopping)
        return;
    const int delay = m_delays.isEmpty() ? 1000 : m_delays[std::min<qsizetype>(m_attempt, m_delays.size() - 1)];
    ++m_attempt;
    emit output(QStringLiteral("bridge: exited (code %1), restarting in %2 s").arg(code).arg(delay / 1000.0));
    m_restart.start(delay);
}

void BridgeProcess::stop(int graceMs)
{
    m_stopping = true;
    m_restart.stop();
    m_stable.stop();
    if (m_proc.state() != QProcess::NotRunning) {
        m_proc.terminate();
        if (!m_proc.waitForFinished(graceMs)) {
            m_proc.kill();
            m_proc.waitForFinished(1000);
        }
    }
    emit stopped();
}

bool BridgeProcess::waitForReady(int timeoutMs)
{
    if (m_ready)
        return true;
    if (!isRunning() && !m_restart.isActive())
        return false;
    QEventLoop loop;
    QTimer t;
    t.setSingleShot(true);
    connect(&t, &QTimer::timeout, &loop, &QEventLoop::quit);
    connect(this, &BridgeProcess::ready, &loop, &QEventLoop::quit);
    connect(this, &BridgeProcess::exited, &loop, &QEventLoop::quit);
    connect(this, &BridgeProcess::stopped, &loop, &QEventLoop::quit);
    t.start(timeoutMs);
    loop.exec();
    return m_ready;
}

} // namespace leansip
