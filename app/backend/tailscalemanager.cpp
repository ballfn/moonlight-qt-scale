#include "tailscalemanager.h"

#include <QCoreApplication>
#include <QDir>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutexLocker>
#include <QSettings>
#include <QStandardPaths>
#include <QtDebug>

TailscaleManager* TailscaleManager::instance()
{
    static TailscaleManager s_Instance;
    return &s_Instance;
}

TailscaleManager::TailscaleManager(QObject* parent)
    : QObject(parent)
{
    m_PollTimer.setInterval(1500);
    connect(&m_PollTimer, &QTimer::timeout, this, &TailscaleManager::refreshStatus);
}

TailscaleManager::~TailscaleManager()
{
    m_PollTimer.stop();
    if (m_PluginLoaded && m_FnStop) {
        m_FnStop();
    }
}

bool TailscaleManager::loadPlugin()
{
    if (m_PluginLoaded) {
        return true;
    }

    const QString appDir = QCoreApplication::applicationDirPath();
    QStringList candidates;
#ifdef Q_OS_WIN
    candidates << QDir(appDir).filePath("moonlight_tailscale.dll")
               << QDir(QDir::currentPath()).filePath("moonlight_tailscale.dll");
#elif defined(Q_OS_DARWIN)
    candidates << QDir(appDir).filePath("libmoonlight_tailscale.dylib")
               << QDir(appDir + "/../Frameworks").filePath("libmoonlight_tailscale.dylib")
               << QDir(QDir::currentPath()).filePath("libmoonlight_tailscale.dylib")
               << QStringLiteral("moonlight_tailscale");
#else
    candidates << QDir(appDir).filePath("libmoonlight_tailscale.so")
               << QDir(appDir + "/../lib").filePath("libmoonlight_tailscale.so")
               << QDir(QDir::currentPath()).filePath("libmoonlight_tailscale.so")
               << QStringLiteral("moonlight_tailscale");
#endif

    for (const QString& path : candidates) {
        m_Lib.setFileName(path);
        if (m_Lib.load()) {
            break;
        }
    }

    if (!m_Lib.isLoaded()) {
        qWarning() << "Failed to load Tailscale plugin:" << m_Lib.errorString();
        m_ErrorString = QStringLiteral("Tailscale plugin library not found.");
        return false;
    }

    m_FnInit = reinterpret_cast<FnInit>(m_Lib.resolve("ts_init"));
    m_FnStart = reinterpret_cast<FnStart>(m_Lib.resolve("ts_start"));
    m_FnStop = reinterpret_cast<FnStop>(m_Lib.resolve("ts_stop"));
    m_FnLogout = reinterpret_cast<FnLogout>(m_Lib.resolve("ts_logout"));
    m_FnStatusJson = reinterpret_cast<FnStatusJson>(m_Lib.resolve("ts_status_json"));
    m_FnEnsureTunnel = reinterpret_cast<FnEnsureTunnel>(m_Lib.resolve("ts_ensure_tunnel"));
    m_FnRemoveTunnel = reinterpret_cast<FnRemoveTunnel>(m_Lib.resolve("ts_remove_tunnel"));
    m_FnFreeString = reinterpret_cast<FnFreeString>(m_Lib.resolve("ts_free_string"));

    m_PluginLoaded = m_FnInit && m_FnStart && m_FnStop && m_FnLogout &&
                     m_FnStatusJson && m_FnEnsureTunnel && m_FnRemoveTunnel && m_FnFreeString;

    if (!m_PluginLoaded) {
        qWarning() << "Tailscale plugin missing required symbols";
        m_ErrorString = QStringLiteral("Tailscale plugin is missing required symbols.");
    }
    else {
        qInfo() << "Loaded Tailscale plugin from" << m_Lib.fileName();
    }

    return m_PluginLoaded;
}

void TailscaleManager::initialize(bool portable, const QString& dataDir)
{
    Q_UNUSED(portable);
    if (m_Initialized) {
        return;
    }
    m_Initialized = true;

    QSettings settings;
    const QString savedHost = settings.value("tailscale/hostname").toString().trimmed();
    if (!savedHost.isEmpty()) {
        m_Hostname = savedHost;
    }

    const QString baseDir = !dataDir.isEmpty() ? dataDir : QCoreApplication::applicationDirPath();
    m_StateDir = QDir::toNativeSeparators(QDir(baseDir).filePath(QStringLiteral("tailscale")));
    qInfo() << "Using Tailscale state directory:" << m_StateDir;

    if (!loadPlugin()) {
        emit statusChanged();
        return;
    }

    QByteArray dirBytes = m_StateDir.toUtf8();
    QByteArray hostBytes = m_Hostname.toUtf8();
    if (m_FnInit(dirBytes.constData(), hostBytes.constData()) != 0) {
        refreshStatus();
        return;
    }

    // Auto-start if user previously enabled Tailscale or has an existing state file
    const bool autoStart = settings.value("tailscale/autoStart", false).toBool();
    const bool hasState = QFile::exists(QDir(m_StateDir).filePath("tailscaled.state"));
    if (autoStart || hasState) {
        start();
    }
}

void TailscaleManager::setHostname(const QString& hostname)
{
    const QString trimmed = hostname.trimmed();
    if (trimmed.isEmpty() || trimmed == m_Hostname) {
        return;
    }
    m_Hostname = trimmed;
    QSettings settings;
    settings.setValue("tailscale/hostname", m_Hostname);
    if (m_PluginLoaded && m_FnInit) {
        QByteArray dirBytes = m_StateDir.toUtf8();
        QByteArray hostBytes = m_Hostname.toUtf8();
        m_FnInit(dirBytes.constData(), hostBytes.constData());
    }
    emit hostnameChanged();
}

void TailscaleManager::start(const QString& authKey)
{
    if (!m_PluginLoaded || !m_FnStart) {
        return;
    }

    QSettings settings;
    settings.setValue("tailscale/autoStart", true);

    QByteArray keyBytes = authKey.trimmed().toUtf8();
    m_FnStart(keyBytes.constData());
    m_PollTimer.start();
    refreshStatus();
}

void TailscaleManager::stop()
{
    m_PollTimer.stop();
    {
        QMutexLocker locker(&m_TunnelMutex);
        m_TunnelCache.clear();
    }

    QSettings settings;
    settings.setValue("tailscale/autoStart", false);

    if (m_PluginLoaded && m_FnStop) {
        m_FnStop();
    }

    m_State = QStringLiteral("Stopped");
    m_AuthUrl.clear();
    m_SelfIp.clear();
    m_SelfName.clear();
    m_Peers.clear();
    emit statusChanged();
}

void TailscaleManager::logout()
{
    m_PollTimer.stop();
    {
        QMutexLocker locker(&m_TunnelMutex);
        m_TunnelCache.clear();
    }

    QSettings settings;
    settings.setValue("tailscale/autoStart", false);

    if (m_PluginLoaded && m_FnLogout) {
        m_FnLogout();
    }

    m_State = QStringLiteral("Stopped");
    m_AuthUrl.clear();
    m_SelfIp.clear();
    m_SelfName.clear();
    m_Peers.clear();
    emit statusChanged();
}

void TailscaleManager::refreshStatus()
{
    if (!m_PluginLoaded || !m_FnStatusJson) {
        return;
    }

    char* raw = m_FnStatusJson();
    if (!raw) {
        return;
    }
    const QByteArray jsonBytes(raw);
    m_FnFreeString(raw);

    const QJsonDocument doc = QJsonDocument::fromJson(jsonBytes);
    if (!doc.isObject()) {
        return;
    }

    const QJsonObject obj = doc.object();
    m_State = obj.value("state").toString(QStringLiteral("Stopped"));
    m_AuthUrl = obj.value("authUrl").toString();
    m_SelfIp = obj.value("selfIp").toString();
    m_SelfName = obj.value("selfName").toString();
    m_ErrorString = obj.value("error").toString();

    QVariantList newPeers;
    const QJsonArray peersArr = obj.value("peers").toArray();
    for (const QJsonValue& val : peersArr) {
        const QJsonObject p = val.toObject();
        QVariantMap map;
        map.insert(QStringLiteral("name"), p.value("name").toString());
        map.insert(QStringLiteral("dnsName"), p.value("dnsName").toString());
        map.insert(QStringLiteral("ip"), p.value("ip").toString());
        map.insert(QStringLiteral("os"), p.value("os").toString());
        map.insert(QStringLiteral("online"), p.value("online").toBool());
        newPeers.append(map);
    }
    m_Peers = newPeers;

    // Slow down polling once connected
    if (isRunning()) {
        if (m_PollTimer.interval() != 5000) {
            m_PollTimer.setInterval(5000);
        }
    }
    else if (m_State == QStringLiteral("Stopped")) {
        m_PollTimer.stop();
    }
    else {
        if (m_PollTimer.interval() != 1500) {
            m_PollTimer.setInterval(1500);
        }
    }

    emit statusChanged();
}

bool TailscaleManager::isTailscaleAddress(const QString& host)
{
    const QString trimmed = host.trimmed().toLower();
    if (trimmed.isEmpty()) {
        return false;
    }

    if (trimmed.endsWith(QStringLiteral(".ts.net")) || trimmed.endsWith(QStringLiteral(".ts.net."))) {
        return true;
    }

    QHostAddress addr;
    if (addr.setAddress(trimmed) && addr.protocol() == QAbstractSocket::IPv4Protocol) {
        // CGNAT range 100.64.0.0/10 used by Tailscale
        const quint32 ip = addr.toIPv4Address();
        return (ip & 0xFFC00000U) == 0x64400000U;
    }

    return false;
}

NvAddress TailscaleManager::resolveTunnelAddress(const NvAddress& addr)
{
    if (!m_PluginLoaded || !m_FnEnsureTunnel || !isRunning()) {
        return addr;
    }

    const QString host = addr.address();
    if (!isTailscaleAddress(host)) {
        return addr;
    }

    const uint16_t port = addr.port();
    const QString key = QStringLiteral("%1:%2").arg(host.toLower()).arg(port);

    {
        QMutexLocker locker(&m_TunnelMutex);
        auto it = m_TunnelCache.constFind(key);
        if (it != m_TunnelCache.constEnd()) {
            return NvAddress(it.value(), port);
        }
    }

    const QByteArray hostBytes = host.toUtf8();
    char* rawLocalIp = m_FnEnsureTunnel(hostBytes.constData(), static_cast<int>(port));
    if (!rawLocalIp) {
        return addr;
    }
    const QString localIp = QString::fromUtf8(rawLocalIp);
    m_FnFreeString(rawLocalIp);

    if (localIp.isEmpty()) {
        return addr;
    }

    {
        QMutexLocker locker(&m_TunnelMutex);
        m_TunnelCache.insert(key, localIp);
    }

    qInfo() << "Tailscale tunnel active:" << host << ":" << port << "->" << localIp;
    return NvAddress(localIp, port);
}
