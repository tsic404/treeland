// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <wayland-server-core.h>
#include <wglobal.h>
#include <wserver.h>

#include <QByteArrayView>
#include <QList>
#include <QObject>

#include <memory>

class EisContext;
class EisManagerPrivate;

class EisManager
    : public QObject
    , public WAYLIB_SERVER_NAMESPACE::WServerInterface
{
    Q_OBJECT
public:
    explicit EisManager(QObject *parent = nullptr);
    ~EisManager() override;

    static constexpr int InterfaceVersion = 1;

    EisContext *createContext(quint32 capabilities, const QString &appId, QObject *parent);
    void updateScreens();

    QByteArrayView interfaceName() const override;

protected: // WServerInterface
    void create(WAYLIB_SERVER_NAMESPACE::WServer *server) override;
    void destroy(WAYLIB_SERVER_NAMESPACE::WServer *server) override;
    wl_global *global() const override;

private:
    std::unique_ptr<EisManagerPrivate> d;
    QList<EisContext *> m_contexts;
};
