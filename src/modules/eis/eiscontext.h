// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <QObject>
#include <QHash>
#include <QList>
#include <QPointer>
#include <QSocketNotifier>
#include <QString>
#include <QRectF>
#include <QPointF>

#include <libeis.h>

#include <memory>

class EisInputDevice;

class EisContext : public QObject
{
    Q_OBJECT
public:
    enum PortalDeviceType : quint32 {
        Keyboard = 1 << 0,
        Pointer = 1 << 1,
        TouchScreen = 1 << 2,
    };

    EisContext(quint32 capabilities, const QString &appId, QObject *parent = nullptr);
    ~EisContext() override;

    int addClient();
    void shutdown();
    void updateScreens();

private:
    struct ClientState {
        eis_client *client = nullptr;
        eis_seat *seat = nullptr;
        std::unique_ptr<EisInputDevice> pointer;
        std::unique_ptr<EisInputDevice> absolutePointer;
        std::unique_ptr<EisInputDevice> keyboard;
        std::unique_ptr<EisInputDevice> touch;
    };

    void onSocketActivated();
    void dispatchEvents();
    void handleEvent(eis_event *event);
    void connectClient(eis_client *client);
    void disconnectClient(eis_client *client);
    void bindSeat(eis_event *event, ClientState *state);
    void updateDevices(ClientState *state, eis_event *event);
    void destroyDevice(ClientState *state, EisInputDevice *device);

    eis_device *newDevice(eis_seat *seat, const QString &name, quint32 capabilities);
    std::unique_ptr<EisInputDevice> createPointer(ClientState *state);
    std::unique_ptr<EisInputDevice> createAbsolutePointer(ClientState *state);
    std::unique_ptr<EisInputDevice> createKeyboard(ClientState *state);
    std::unique_ptr<EisInputDevice> createTouch(ClientState *state);
    bool addOutputRegions(eis_device *device) const;

    QRectF layoutBox() const;
    double coordinateShiftX() const;
    double coordinateShiftY() const;
    QPointF absToNormalized(double x, double y) const;

    eis *m_eis = nullptr;
    QSocketNotifier *m_notifier = nullptr;
    quint32 m_capabilities = 0;
    QString m_appId;
    QHash<eis_client *, ClientState *> m_clients;
    QHash<eis_device *, EisInputDevice *> m_devices;
    bool m_shutdown = false;
};

