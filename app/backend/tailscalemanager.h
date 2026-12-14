#pragma once

#include <QObject>
#include <QLibrary>
#include <QMutex>
#include <QTimer>
#include <QVariantList>
#include <QMap>

#include "nvaddress.h"

class TailscaleManager : public QObject
{
    Q_OBJECT

    Q_PROPERTY(bool pluginAvailable READ pluginAvailable CONSTANT)
    Q_PROPERTY(QString state READ state NOTIFY statusChanged)
    Q_PROPERTY(bool running READ isRunning NOTIFY statusChanged)
    Q_PROPERTY(QString authUrl READ authUrl NOTIFY statusChanged)
    Q_PROPERTY(QString selfIp READ selfIp NOTIFY statusChanged)
    Q_PROPERTY(QString selfName READ selfName NOTIFY statusChanged)
    Q_PROPERTY(QString errorString READ errorString NOTIFY statusChanged)
    Q_PROPERTY(QString hostname READ hostname WRITE setHostname NOTIFY hostnameChanged)
    Q_PROPERTY(QVariantList peers READ peers NOTIFY statusChanged)

public:
    static TailscaleManager* instance();

    explicit TailscaleManager(QObject* parent = nullptr);
    ~TailscaleManager() override;

    void initialize(bool portable, const QString& dataDir);

    bool pluginAvailable() const { return m_PluginLoaded; }
    QString state() const { return m_State; }
    bool isRunning() const { return m_State == QStringLiteral("Running"); }
    QString authUrl() const { return m_AuthUrl; }
    QString selfIp() const { return m_SelfIp; }
    QString selfName() const { return m_SelfName; }
    QString errorString() const { return m_ErrorString; }
    QString hostname() const { return m_Hostname; }
    void setHostname(const QString& hostname);
    QVariantList peers() const { return m_Peers; }

    Q_INVOKABLE void start(const QString& authKey = QString());
    Q_INVOKABLE void stop();
    Q_INVOKABLE void logout();
    Q_INVOKABLE void refreshStatus();

    static bool isTailscaleAddress(const QString& host);
    NvAddress resolveTunnelAddress(const NvAddress& addr);

signals:
    void statusChanged();
    void hostnameChanged();

private:
    bool loadPlugin();

    using FnInit = int (*)(const char*, const char*);
    using FnStart = int (*)(const char*);
    using FnStop = int (*)();
    using FnLogout = int (*)();
    using FnStatusJson = char* (*)();
    using FnEnsureTunnel = char* (*)(const char*, int);
    using FnRemoveTunnel = int (*)(const char*);
    using FnFreeString = void (*)(char*);

    QLibrary m_Lib;
    bool m_PluginLoaded = false;
    bool m_Initialized = false;
    QString m_StateDir;
    QString m_Hostname = QStringLiteral("moonlight-portable");

    FnInit m_FnInit = nullptr;
    FnStart m_FnStart = nullptr;
    FnStop m_FnStop = nullptr;
    FnLogout m_FnLogout = nullptr;
    FnStatusJson m_FnStatusJson = nullptr;
    FnEnsureTunnel m_FnEnsureTunnel = nullptr;
    FnRemoveTunnel m_FnRemoveTunnel = nullptr;
    FnFreeString m_FnFreeString = nullptr;

    QTimer m_PollTimer;
    QString m_State = QStringLiteral("Stopped");
    QString m_AuthUrl;
    QString m_SelfIp;
    QString m_SelfName;
    QString m_ErrorString;
    QVariantList m_Peers;

    mutable QMutex m_TunnelMutex;
    QMap<QString, QString> m_TunnelCache;
};
