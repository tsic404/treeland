// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <wglobal.h>
#include <QObject>
#include <QPointF>
#include <QByteArray>

QT_BEGIN_NAMESPACE
class QString;
QT_END_NAMESPACE

WAYLIB_SERVER_BEGIN_NAMESPACE

class WSeat;
class WInputDevice;

class WAYLIB_SERVER_EXPORT WVirtualInputDevice : public QObject
{
    Q_OBJECT
public:
    enum class Type {
        Pointer,
        Keyboard,
        Touch,
    };
    Q_ENUM(Type)

    WVirtualInputDevice(WSeat *seat, Type type, const QString &name, QObject *parent = nullptr);
    ~WVirtualInputDevice() override;

    Type type() const;
    WInputDevice *device() const;
    WSeat *seat() const;
    void detach();

    // Pointer: motion is in logical pixels; absolute positions are normalized
    // 0..1 across the output layout bounding box.
    void pointerMotion(const QPointF &delta, quint32 timeMsec);
    void pointerMotionAbsolute(double xNorm, double yNorm, quint32 timeMsec);
    void pointerButton(quint32 button, bool pressed, quint32 timeMsec);
    void pointerScroll(double deltaX, double deltaY,
                       qint32 discreteX, qint32 discreteY, bool wheel, quint32 timeMsec);
    void pointerScrollStop(bool stopX, bool stopY, bool cancel, quint32 timeMsec);
    void pointerFrame(quint32 timeMsec);

    // Keyboard: keycode is an evdev keycode (without the XKB +8 offset).
    void key(quint32 keycode, bool pressed, quint32 timeMsec);
    QByteArray keymapString() const;

    // Touch positions are normalized 0..1 across the output layout bounding box.
    void touchDown(quint32 id, double xNorm, double yNorm, quint32 timeMsec);
    void touchMotion(quint32 id, double xNorm, double yNorm, quint32 timeMsec);
    void touchUp(quint32 id, bool cancelled, quint32 timeMsec);
    void touchFrame(quint32 timeMsec);

Q_SIGNALS:
    void keymapChanged();

private:
    struct Private;
    Private *d;
};

WAYLIB_SERVER_END_NAMESPACE
