// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "eismanager.h"
#include "eiscontext.h"

#include "common/treelandlogging.h"
#include "core/waylandserver.h"
#include "qwayland-server-treeland-eis-unstable-v1.h"
#include "session/session.h"
#include "session/sessionmanager.h"

#include <wsocket.h>
#include <wserver.h>

#include <QFile>
#include <QFileInfo>

#include <algorithm>
#include <unistd.h>

WAYLIB_SERVER_USE_NAMESPACE

namespace {

bool isAllowedClient(wl_client *client)
{
    auto *wclient = WClient::get(client);
    auto *server = WaylandServer::instance();
    if (!wclient || !server || !server->sessionManager())
        return false;

    const auto creds = wclient->credentials();
    if (!creds || creds->pid <= 0)
        return false;

    // treeland may run as the "dde" service user while the portal runs as
    // the logged-in session user, so compare against the owning session's
    // uid instead of the compositor's own uid.
    const auto session = server->sessionManager()->sessionForClient(wclient);
    if (!session || session->uid() != creds->uid) {
        qCWarning(lcTlEis) << "Rejecting EIS request from pid:" << creds->pid
                           << "uid:" << creds->uid
                           << "session uid:" << (session ? session->uid() : uid_t(-1));
        return false;
    }

    const pid_t pid = creds->pid;
    // /proc/<pid>/exe is only readable with same-uid/ptrace access. Prefer it
    // when available, then fall back to the kernel-provided cmdline for the
    // cross-user treeland(dde) <-> portal(session user) case.
    const QString exe = QFileInfo(QStringLiteral("/proc/%1/exe").arg(pid)).canonicalFilePath();
    if (!exe.isEmpty()) {
        const QString baseName = QFileInfo(exe).fileName();
        if (baseName != QStringLiteral("xdg-desktop-portal-dde")) {
            qCWarning(lcTlEis) << "Rejecting EIS request from" << exe << "pid:" << pid;
            return false;
        }
        return true;
    }

    QFile cmdline(QStringLiteral("/proc/%1/cmdline").arg(pid));
    if (!cmdline.open(QIODevice::ReadOnly))
        return false;
    const QByteArray data = cmdline.readAll();
    const qsizetype nullPos = data.indexOf('\0');
    const QByteArray argv0 = nullPos >= 0 ? data.left(nullPos) : data;
    const QString baseName = QFileInfo(QString::fromUtf8(argv0)).fileName();
    if (baseName != QStringLiteral("xdg-desktop-portal-dde")) {
        qCWarning(lcTlEis) << "Rejecting EIS request from cmdline" << argv0 << "pid:" << pid;
        return false;
    }
    return true;
}

} // namespace

class EisSessionResource
    : public QObject
    , public QtWaylandServer::treeland_eis_session_v1
{
public:
    EisSessionResource(EisManager *manager,
                       wl_resource *resource,
                       quint32 capabilities,
                       const QString &appId)
        : QObject(manager)
        , QtWaylandServer::treeland_eis_session_v1(resource)
    {
        m_context = manager->createContext(capabilities, appId, this);
        const int fd = m_context ? m_context->addClient() : -1;
        if (fd < 0) {
            qCWarning(lcTlEis) << "Failed to create EIS connection for" << appId;
            send_failed(TREELAND_EIS_SESSION_V1_ERROR_NOT_AVAILABLE);
            return;
        }
        wl_client *client = wl_resource_get_client(resource);
        send_connected(fd);
        // Flush the event (including SCM_RIGHTS fd) before closing our copy.
        wl_client_flush(client);
        ::close(fd);
        qCDebug(lcTlEis) << "EIS session connected for" << appId;
    }

    ~EisSessionResource() override
    {
        if (m_context)
            m_context->shutdown();
    }

protected:
    void destroy(Resource *resource) override
    {
        wl_resource_destroy(resource->handle);
    }

    void destroy_resource(Resource *) override
    {
        // Covers explicit destroy and client crash/disconnect.
        if (m_context)
            m_context->shutdown();
        delete this;
    }

private:
    EisContext *m_context = nullptr;
};

class EisManagerPrivate : public QtWaylandServer::treeland_eis_manager_v1
{
public:
    explicit EisManagerPrivate(EisManager *manager)
        : q(manager)
    {
    }

    wl_global *globalHandle() const
    {
        return m_global;
    }

protected:
    void bind_resource(Resource *resource) override
    {
        // Only the portal backend may bind the manager global.
        if (!isAllowedClient(resource->client())) {
            wl_resource_post_error(resource->handle,
                                   TREELAND_EIS_MANAGER_V1_ERROR_PERMISSION_DENIED,
                                   "only xdg-desktop-portal-dde may bind the EIS manager");
            wl_client_flush(resource->client());
        }
    }

    void destroy(Resource *resource) override
    {
        wl_resource_destroy(resource->handle);
    }

    void connect_to_eis(Resource *resource,
                        uint32_t id,
                        uint32_t capabilities,
                        const QString &app_id) override
    {
        wl_client *client = resource->client();
        if (!isAllowedClient(client)) {
            wl_resource_post_error(resource->handle,
                                   TREELAND_EIS_MANAGER_V1_ERROR_PERMISSION_DENIED,
                                   "only xdg-desktop-portal-dde may connect to EIS");
            wl_client_flush(resource->client());
            return;
        }

        // 0x1 keyboard, 0x2 pointer, 0x4 touchscreen.
        if (capabilities == 0 || (capabilities & ~0x7u) != 0) {
            wl_resource_post_error(resource->handle,
                                   TREELAND_EIS_MANAGER_V1_ERROR_INVALID_CAPABILITIES,
                                   "invalid EIS capability mask");
            wl_client_flush(resource->client());
            return;
        }

        auto *sessionResource = wl_resource_create(client,
                                                   &treeland_eis_session_v1_interface,
                                                   wl_resource_get_version(resource->handle),
                                                   id);
        if (!sessionResource) {
            wl_client_post_no_memory(client);
            return;
        }
        new EisSessionResource(q, sessionResource, capabilities, app_id);
    }

private:
    EisManager *q;
};

EisManager::EisManager(QObject *parent)
    : QObject(parent)
    , d(new EisManagerPrivate(this))
{
}

EisManager::~EisManager() = default;

QByteArrayView EisManager::interfaceName() const
{
    return QtWaylandServer::treeland_eis_manager_v1::interfaceName();
}

EisContext *EisManager::createContext(quint32 capabilities, const QString &appId, QObject *parent)
{
    auto *context = new EisContext(capabilities, appId, parent);
    m_contexts.append(context);
    connect(context, &QObject::destroyed, this, [this, context] {
        m_contexts.removeAll(context);
    });
    return context;
}

void EisManager::updateScreens()
{
    for (auto *context : std::as_const(m_contexts))
        context->updateScreens();
}

void EisManager::create(WServer *server)
{
    d->init(server->handle(), InterfaceVersion);
}

void EisManager::destroy(WServer *server)
{
    Q_UNUSED(server);
    d->globalRemove();
}

wl_global *EisManager::global() const
{
    return d->globalHandle();
}
