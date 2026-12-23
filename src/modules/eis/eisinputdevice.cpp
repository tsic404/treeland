// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "eisinputdevice.h"

#include <libeis.h>

#include <QTimer>

#include <time.h>
#include <utility>

static quint32 monotonicTimeMsec()
{
    struct timespec ts {};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<quint32>(ts.tv_sec * 1000ULL + ts.tv_nsec / 1000000ULL);
}

EisInputDevice::EisInputDevice(Kind kind, eis_device *device,
                               WAYLIB_SERVER_NAMESPACE::WVirtualInputDevice *virtualDevice,
                               QObject *parent)
    : QObject(parent)
    , m_kind(kind)
    , m_device(device)
    , m_virtualDevice(virtualDevice)
{
    Q_ASSERT(m_device);
    Q_ASSERT(m_virtualDevice);
    eis_device_set_user_data(m_device, this);

    m_releaseTimer = new QTimer(this);
    m_releaseTimer->setSingleShot(true);
    m_releaseTimer->setInterval(1000);
    connect(m_releaseTimer, &QTimer::timeout, this, &EisInputDevice::releasePressed);
}

EisInputDevice::~EisInputDevice()
{
    if (m_releaseTimer)
        m_releaseTimer->stop();
    releasePressed();
    if (m_device) {
        eis_device_remove(m_device);
        eis_device_set_user_data(m_device, nullptr);
    }
    delete m_virtualDevice;
    m_virtualDevice = nullptr;
    if (m_device) {
        eis_device_unref(m_device);
        m_device = nullptr;
    }
}

EisInputDevice::Kind EisInputDevice::kind() const
{
    return m_kind;
}

eis_device *EisInputDevice::handle() const
{
    return m_device;
}

WAYLIB_SERVER_NAMESPACE::WVirtualInputDevice *EisInputDevice::virtualDevice() const
{
    return m_virtualDevice;
}

void EisInputDevice::attach()
{
    if (!m_device)
        return;
    eis_device_add(m_device);
    eis_device_resume(m_device);
}

void EisInputDevice::setEmulating(bool emulating)
{
    if (m_emulating == emulating)
        return;
    m_emulating = emulating;
    if (!m_emulating) {
        if (m_releaseTimer)
            m_releaseTimer->start();
    } else {
        if (m_releaseTimer)
            m_releaseTimer->stop();
    }
}

bool EisInputDevice::isEmulating() const
{
    return m_emulating;
}

void EisInputDevice::pointerMotion(double dx, double dy, quint32 timeMsec)
{
    if (!m_virtualDevice)
        return;
    m_virtualDevice->pointerMotion(QPointF(dx, dy), timeMsec);
}

void EisInputDevice::pointerMotionAbsolute(double x, double y, quint32 timeMsec)
{
    if (!m_virtualDevice)
        return;
    m_virtualDevice->pointerMotionAbsolute(x, y, timeMsec);
}

void EisInputDevice::pointerButton(quint32 button, bool pressed, quint32 timeMsec)
{
    if (!m_virtualDevice)
        return;
    if (pressed) {
        if (m_pressedButtons.contains(button))
            return;
        m_pressedButtons.insert(button);
    } else {
        if (!m_pressedButtons.remove(button))
            return;
    }
    m_virtualDevice->pointerButton(button, pressed, timeMsec);
}

void EisInputDevice::pointerScroll(double dx, double dy, qint32 discreteX, qint32 discreteY,
                                   bool wheel, quint32 timeMsec)
{
    if (!m_virtualDevice)
        return;
    m_virtualDevice->pointerScroll(dx, dy, discreteX, discreteY, wheel, timeMsec);
}

void EisInputDevice::pointerScrollStop(bool stopX, bool stopY, bool cancel, quint32 timeMsec)
{
    if (!m_virtualDevice)
        return;
    m_virtualDevice->pointerScrollStop(stopX, stopY, cancel, timeMsec);
}

void EisInputDevice::pointerFrame(quint32 timeMsec)
{
    if (!m_virtualDevice)
        return;
    m_virtualDevice->pointerFrame(timeMsec);
}

void EisInputDevice::key(quint32 keycode, bool pressed, quint32 timeMsec)
{
    if (!m_virtualDevice)
        return;
    if (pressed) {
        if (m_pressedKeys.contains(keycode))
            return;
        m_pressedKeys.insert(keycode);
    } else {
        if (!m_pressedKeys.remove(keycode))
            return;
    }
    m_virtualDevice->key(keycode, pressed, timeMsec);
}

QByteArray EisInputDevice::keymapString() const
{
    return m_virtualDevice ? m_virtualDevice->keymapString() : QByteArray();
}

void EisInputDevice::touchDown(quint32 id, double x, double y, quint32 timeMsec)
{
    if (!m_virtualDevice)
        return;
    if (!m_activeTouches.contains(id))
        m_activeTouches.append(id);
    m_virtualDevice->touchDown(id, x, y, timeMsec);
}

void EisInputDevice::touchMotion(quint32 id, double x, double y, quint32 timeMsec)
{
    if (!m_virtualDevice)
        return;
    m_virtualDevice->touchMotion(id, x, y, timeMsec);
}

void EisInputDevice::touchUp(quint32 id, bool cancelled, quint32 timeMsec)
{
    if (!m_virtualDevice)
        return;
    m_activeTouches.removeAll(id);
    m_virtualDevice->touchUp(id, cancelled, timeMsec);
}

void EisInputDevice::touchFrame(quint32 timeMsec)
{
    if (!m_virtualDevice)
        return;
    m_virtualDevice->touchFrame(timeMsec);
}

void EisInputDevice::releasePressed()
{
    if (!m_virtualDevice)
        return;
    const quint32 time = monotonicTimeMsec();
    const auto buttons = std::exchange(m_pressedButtons, {});
    for (quint32 button : buttons)
        m_virtualDevice->pointerButton(button, false, time);
    if (!buttons.isEmpty())
        m_virtualDevice->pointerFrame(time);

    const auto keys = std::exchange(m_pressedKeys, {});
    for (quint32 key : keys)
        m_virtualDevice->key(key, false, time);

    const auto touches = std::exchange(m_activeTouches, {});
    for (quint32 id : touches)
        m_virtualDevice->touchUp(id, false, time);
    if (!touches.isEmpty())
        m_virtualDevice->touchFrame(time);
}
