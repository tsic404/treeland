// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "wvirtualinputdevice.h"
#include "winputdevice.h"
#include "wseat.h"

#include <wlr_all.h>


WAYLIB_SERVER_BEGIN_NAMESPACE

struct KeymapListener {
    struct wl_listener listener;
    WVirtualInputDevice *self;
};

struct WVirtualInputDevice::Private {
    WSeat *seat = nullptr;
    WInputDevice *device = nullptr;
    Type type;
    wlr_pointer *pointer = nullptr;
    wlr_keyboard *keyboard = nullptr;
    wlr_touch *touch = nullptr;
    KeymapListener keymapListener{};
    bool keymapListening = false;
};

static void handleKeymapChanged(wl_listener *listener, void *)
{
    auto *entry = reinterpret_cast<KeymapListener *>(listener);
    if (entry->self)
        Q_EMIT entry->self->keymapChanged();
}

WVirtualInputDevice::WVirtualInputDevice(WSeat *seat, Type type, const QString &name, QObject *parent)
    : QObject(parent)
    , d(new Private)
{
    d->seat = seat;
    d->type = type;
    const QByteArray utf8Name = name.toUtf8();

    switch (type) {
    case Type::Pointer: {
        static const wlr_pointer_impl impl{"waylib-virtual-pointer"};
        d->pointer = new wlr_pointer{};
        wlr_pointer_init(d->pointer, &impl, utf8Name.constData());
        d->device = new WInputDevice(&d->pointer->base, true);
        break;
    }
    case Type::Keyboard: {
        static const wlr_keyboard_impl impl{"waylib-virtual-keyboard", nullptr};
        d->keyboard = new wlr_keyboard{};
        wlr_keyboard_init(d->keyboard, &impl, utf8Name.constData());
        d->device = new WInputDevice(&d->keyboard->base, true);
        break;
    }
    case Type::Touch: {
        static const wlr_touch_impl impl{"waylib-virtual-touch"};
        d->touch = new wlr_touch{};
        wlr_touch_init(d->touch, &impl, utf8Name.constData());
        d->device = new WInputDevice(&d->touch->base, true);
        break;
    }
    }

    if (d->seat)
        d->seat->attachInputDevice(d->device);

    if (d->keyboard && d->device) {
        d->keymapListener.self = this;
        d->keymapListener.listener.notify = handleKeymapChanged;
        wl_signal_add(&d->keyboard->events.keymap, &d->keymapListener.listener);
        d->keymapListening = true;
    }
}

WVirtualInputDevice::~WVirtualInputDevice()
{
    detach();

    if (d->pointer) {
        wlr_pointer_finish(d->pointer);
        delete d->pointer;
        d->pointer = nullptr;
    }
    if (d->keyboard) {
        wlr_keyboard_finish(d->keyboard);
        delete d->keyboard;
        d->keyboard = nullptr;
    }
    if (d->touch) {
        wlr_touch_finish(d->touch);
        delete d->touch;
        d->touch = nullptr;
    }

    delete d;
    d = nullptr;
}

WVirtualInputDevice::Type WVirtualInputDevice::type() const
{
    return d->type;
}

WInputDevice *WVirtualInputDevice::device() const
{
    return d->device;
}

WSeat *WVirtualInputDevice::seat() const
{
    return d->seat;
}

void WVirtualInputDevice::detach()
{
    if (d->keymapListening) {
        wl_list_remove(&d->keymapListener.listener.link);
        d->keymapListening = false;
    }
    if (d->device) {
        if (d->seat && d->device->seat())
            d->seat->detachInputDevice(d->device);
        delete d->device;
        d->device = nullptr;
    }
}

void WVirtualInputDevice::pointerMotion(const QPointF &delta, quint32 timeMsec)
{
    if (!d->pointer)
        return;
    wlr_pointer_motion_event event{};
    event.pointer = d->pointer;
    event.time_msec = timeMsec;
    event.delta_x = delta.x();
    event.delta_y = delta.y();
    event.unaccel_dx = delta.x();
    event.unaccel_dy = delta.y();
    wl_signal_emit_mutable(&d->pointer->events.motion, &event);
}

void WVirtualInputDevice::pointerMotionAbsolute(double xNorm, double yNorm, quint32 timeMsec)
{
    if (!d->pointer)
        return;
    wlr_pointer_motion_absolute_event event{};
    event.pointer = d->pointer;
    event.time_msec = timeMsec;
    event.x = xNorm;
    event.y = yNorm;
    wl_signal_emit_mutable(&d->pointer->events.motion_absolute, &event);
}

void WVirtualInputDevice::pointerButton(quint32 button, bool pressed, quint32 timeMsec)
{
    if (!d->pointer)
        return;
    wlr_pointer_button_event event{};
    event.pointer = d->pointer;
    event.time_msec = timeMsec;
    event.button = button;
    event.state = pressed ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED;
    wlr_pointer_notify_button(d->pointer, &event);
}

void WVirtualInputDevice::pointerScroll(double deltaX, double deltaY,
                                        qint32 discreteX, qint32 discreteY, bool wheel, quint32 timeMsec)
{
    if (!d->pointer)
        return;
    auto sendAxis = [this, wheel, timeMsec](double delta, qint32 discrete, wl_pointer_axis orientation) {
        if (delta == 0.0 && discrete == 0)
            return;
        wlr_pointer_axis_event event{};
        event.pointer = d->pointer;
        event.time_msec = timeMsec;
        event.source = wheel ? WL_POINTER_AXIS_SOURCE_WHEEL : WL_POINTER_AXIS_SOURCE_CONTINUOUS;
        event.orientation = orientation;
        event.relative_direction = WL_POINTER_AXIS_RELATIVE_DIRECTION_IDENTICAL;
        event.delta = delta;
        event.delta_discrete = discrete;
        wl_signal_emit_mutable(&d->pointer->events.axis, &event);
    };
    sendAxis(deltaX, discreteX, WL_POINTER_AXIS_HORIZONTAL_SCROLL);
    sendAxis(deltaY, discreteY, WL_POINTER_AXIS_VERTICAL_SCROLL);
}

void WVirtualInputDevice::pointerScrollStop(bool stopX, bool stopY, bool cancel, quint32 timeMsec)
{
    if (!d->pointer)
        return;
    auto sendStop = [this, cancel, timeMsec](wl_pointer_axis orientation) {
        wlr_pointer_axis_event event{};
        event.pointer = d->pointer;
        event.time_msec = timeMsec;
        event.source = cancel ? WL_POINTER_AXIS_SOURCE_CONTINUOUS : WL_POINTER_AXIS_SOURCE_FINGER;
        event.orientation = orientation;
        event.relative_direction = WL_POINTER_AXIS_RELATIVE_DIRECTION_IDENTICAL;
        event.delta = 0.0;
        event.delta_discrete = 0;
        wl_signal_emit_mutable(&d->pointer->events.axis, &event);
    };
    if (stopX)
        sendStop(WL_POINTER_AXIS_HORIZONTAL_SCROLL);
    if (stopY)
        sendStop(WL_POINTER_AXIS_VERTICAL_SCROLL);
}

void WVirtualInputDevice::pointerFrame(quint32 timeMsec)
{
    Q_UNUSED(timeMsec);
    if (!d->pointer)
        return;
    wl_signal_emit_mutable(&d->pointer->events.frame, nullptr);
}

void WVirtualInputDevice::key(quint32 keycode, bool pressed, quint32 timeMsec)
{
    if (!d->keyboard)
        return;
    wlr_keyboard_key_event event{};
    event.time_msec = timeMsec;
    event.keycode = keycode;
    event.state = pressed ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED;
    event.update_state = true;
    wlr_keyboard_notify_key(d->keyboard, &event);
}

QByteArray WVirtualInputDevice::keymapString() const
{
    if (!d->keyboard || !d->keyboard->keymap)
        return QByteArray();
    if (d->keyboard->keymap_string && d->keyboard->keymap_size > 0)
        return QByteArray(d->keyboard->keymap_string, static_cast<qsizetype>(d->keyboard->keymap_size));
    char *str = xkb_keymap_get_as_string(d->keyboard->keymap, XKB_KEYMAP_FORMAT_TEXT_V1);
    if (!str)
        return QByteArray();
    QByteArray result(str);
    free(str);
    return result;
}

void WVirtualInputDevice::touchDown(quint32 id, double xNorm, double yNorm, quint32 timeMsec)
{
    if (!d->touch)
        return;
    wlr_touch_down_event event{};
    event.touch = d->touch;
    event.time_msec = timeMsec;
    event.touch_id = static_cast<int32_t>(id);
    event.x = xNorm;
    event.y = yNorm;
    wl_signal_emit_mutable(&d->touch->events.down, &event);
}

void WVirtualInputDevice::touchMotion(quint32 id, double xNorm, double yNorm, quint32 timeMsec)
{
    if (!d->touch)
        return;
    wlr_touch_motion_event event{};
    event.touch = d->touch;
    event.time_msec = timeMsec;
    event.touch_id = static_cast<int32_t>(id);
    event.x = xNorm;
    event.y = yNorm;
    wl_signal_emit_mutable(&d->touch->events.motion, &event);
}

void WVirtualInputDevice::touchUp(quint32 id, bool cancelled, quint32 timeMsec)
{
    if (!d->touch)
        return;
    Q_UNUSED(cancelled);
    wlr_touch_up_event event{};
    event.touch = d->touch;
    event.time_msec = timeMsec;
    event.touch_id = static_cast<int32_t>(id);
    wl_signal_emit_mutable(&d->touch->events.up, &event);
}

void WVirtualInputDevice::touchFrame(quint32 timeMsec)
{
    Q_UNUSED(timeMsec);
    if (!d->touch)
        return;
    wl_signal_emit_mutable(&d->touch->events.frame, nullptr);
}

WAYLIB_SERVER_END_NAMESPACE
