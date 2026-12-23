// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <QObject>
#include <QSet>
#include <QTimer>

#include "wvirtualinputdevice.h"

struct eis_device;

class EisInputDevice : public QObject
{
    Q_OBJECT
public:
    enum class Kind {
        Pointer,
        AbsolutePointer,
        Keyboard,
        Touch,
    };

    EisInputDevice(Kind kind, eis_device *device,
                   WAYLIB_SERVER_NAMESPACE::WVirtualInputDevice *virtualDevice,
                   QObject *parent = nullptr);
    ~EisInputDevice() override;

    Kind kind() const;
    eis_device *handle() const;
    WAYLIB_SERVER_NAMESPACE::WVirtualInputDevice *virtualDevice() const;

    void attach();
    void setEmulating(bool emulating);
    bool isEmulating() const;

    void pointerMotion(double dx, double dy, quint32 timeMsec);
    void pointerMotionAbsolute(double x, double y, quint32 timeMsec);
    void pointerButton(quint32 button, bool pressed, quint32 timeMsec);
    void pointerScroll(double dx, double dy, qint32 discreteX, qint32 discreteY,
                       bool wheel, quint32 timeMsec);
    void pointerScrollStop(bool stopX, bool stopY, bool cancel, quint32 timeMsec);
    void pointerFrame(quint32 timeMsec);

    void key(quint32 keycode, bool pressed, quint32 timeMsec);
    QByteArray keymapString() const;

    void touchDown(quint32 id, double x, double y, quint32 timeMsec);
    void touchMotion(quint32 id, double x, double y, quint32 timeMsec);
    void touchUp(quint32 id, bool cancelled, quint32 timeMsec);
    void touchFrame(quint32 timeMsec);

    void releasePressed();

private:
    Kind m_kind;
    eis_device *m_device = nullptr;
    WAYLIB_SERVER_NAMESPACE::WVirtualInputDevice *m_virtualDevice = nullptr;
    QSet<quint32> m_pressedButtons;
    QSet<quint32> m_pressedKeys;
    QList<quint32> m_activeTouches;
    QTimer *m_releaseTimer = nullptr;
    bool m_emulating = false;
};
