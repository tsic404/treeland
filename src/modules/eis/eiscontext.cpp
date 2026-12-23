// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "eiscontext.h"
#include "eisinputdevice.h"

#include "common/treelandlogging.h"
#include "core/waylandserver.h"
#include "output/output.h"

#include <winputdevice.h>
#include <woutput.h>
#include <woutputlayout.h>
#include <wseat.h>
#include <wcursor.h>
#include <wvirtualinputdevice.h>
#include <wlr_all.h>

#include <QByteArray>
#include <QDateTime>
#include <QSocketNotifier>

#include <algorithm>
#include <cmath>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001U
#endif
#ifndef F_ADD_SEALS
#define F_ADD_SEALS 1033
#define F_GET_SEALS 1034
#define F_SEAL_SEAL 0x0001
#define F_SEAL_SHRINK 0x0002
#define F_SEAL_GROW 0x0004
#endif

WAYLIB_SERVER_USE_NAMESPACE

namespace {

quint32 monotonicMsec()
{
    struct timespec ts {};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<quint32>(ts.tv_sec * 1000ULL + ts.tv_nsec / 1000000ULL);
}

quint32 eventTimeMsec(eis_event *event)
{
    const uint64_t us = eis_event_get_time(event);
    if (us == 0)
        return monotonicMsec();
    return static_cast<quint32>(us / 1000ULL);
}

int createKeymapMemfd(const QByteArray &data)
{
    const int fd = static_cast<int>(::syscall(SYS_memfd_create, "treeland-eis-keymap", MFD_CLOEXEC));
    if (fd < 0)
        return -1;
    const auto size = static_cast<off_t>(data.size());
    if (::ftruncate(fd, size) != 0) {
        ::close(fd);
        return -1;
    }
    ssize_t written = 0;
    while (written < data.size()) {
        const ssize_t n = ::pwrite(fd, data.constData() + written, static_cast<size_t>(data.size() - written), written);
        if (n <= 0) {
            ::close(fd);
            return -1;
        }
        written += n;
    }
    (void)::fcntl(fd, F_ADD_SEALS, F_SEAL_SEAL | F_SEAL_SHRINK | F_SEAL_GROW);
    return fd;
}

bool isPointerKind(EisInputDevice::Kind kind)
{
    return kind == EisInputDevice::Kind::Pointer || kind == EisInputDevice::Kind::AbsolutePointer;
}

} // namespace

EisContext::EisContext(quint32 capabilities, const QString &appId, QObject *parent)
    : QObject(parent)
    , m_capabilities(capabilities)
    , m_appId(appId)
{
    m_eis = eis_new(this);
    if (!m_eis) {
        qCWarning(lcTlEis) << "Failed to create libeis context";
        return;
    }
    if (eis_setup_backend_fd(m_eis) < 0) {
        qCWarning(lcTlEis) << "Failed to set up libeis backend fd:" << qt_error_string(errno);
        eis_unref(m_eis);
        m_eis = nullptr;
        return;
    }
    m_notifier = new QSocketNotifier(eis_get_fd(m_eis), QSocketNotifier::Read, this);
    connect(m_notifier, &QSocketNotifier::activated, this, &EisContext::onSocketActivated);
}

EisContext::~EisContext()
{
    shutdown();
}

int EisContext::addClient()
{
    if (!m_eis)
        return -1;
    return eis_backend_fd_add_client(m_eis);
}

void EisContext::shutdown()
{
    if (m_shutdown)
        return;
    m_shutdown = true;

    if (m_notifier)
        m_notifier->setEnabled(false);

    const auto clients = m_clients.keys();
    for (auto *client : clients)
        disconnectClient(client);

    for (auto *device : std::as_const(m_devices)) {
        delete device;
    }
    m_devices.clear();

    if (m_notifier) {
        delete m_notifier;
        m_notifier = nullptr;
    }
    if (m_eis) {
        eis_unref(m_eis);
        m_eis = nullptr;
    }
}

void EisContext::onSocketActivated()
{
    dispatchEvents();
}

void EisContext::dispatchEvents()
{
    if (!m_eis || m_shutdown)
        return;
    eis_dispatch(m_eis);
    while (eis_event *event = eis_get_event(m_eis)) {
        handleEvent(event);
        eis_event_unref(event);
    }
}

void EisContext::handleEvent(eis_event *event)
{
    switch (eis_event_get_type(event)) {
    case EIS_EVENT_CLIENT_CONNECT:
        connectClient(eis_event_get_client(event));
        return;
    case EIS_EVENT_CLIENT_DISCONNECT:
        disconnectClient(eis_event_get_client(event));
        return;
    case EIS_EVENT_SEAT_BIND: {
        auto *seat = eis_event_get_seat(event);
        auto *state = seat ? static_cast<ClientState *>(eis_seat_get_user_data(seat)) : nullptr;
        if (state)
            bindSeat(event, state);
        return;
    }
    case EIS_EVENT_DEVICE_CLOSED: {
        auto *eisDevice = eis_event_get_device(event);
        if (!eisDevice)
            return;
        auto *inputDevice = static_cast<EisInputDevice *>(eis_device_get_user_data(eisDevice));
        if (!inputDevice)
            return;
        auto *seat = eis_device_get_seat(eisDevice);
        auto *state = seat ? static_cast<ClientState *>(eis_seat_get_user_data(seat)) : nullptr;
        if (state)
            destroyDevice(state, inputDevice);
        return;
    }
    default:
        break;
    }

    auto *eisDevice = eis_event_get_device(event);
    auto *device = eisDevice ? static_cast<EisInputDevice *>(eis_device_get_user_data(eisDevice)) : nullptr;
    if (!device)
        return;

    const auto type = eis_event_get_type(event);
    if (type == EIS_EVENT_DEVICE_START_EMULATING) {
        device->setEmulating(true);
        return;
    }
    if (type == EIS_EVENT_DEVICE_STOP_EMULATING) {
        device->setEmulating(false);
        return;
    }

    const quint32 time = eventTimeMsec(event);
    switch (type) {
    case EIS_EVENT_FRAME:
        if (device->kind() == EisInputDevice::Kind::Touch)
            device->touchFrame(time);
        else if (isPointerKind(device->kind()))
            device->pointerFrame(time);
        break;
    case EIS_EVENT_POINTER_MOTION:
        if (device->kind() == EisInputDevice::Kind::Pointer) {
            device->pointerMotion(eis_event_pointer_get_dx(event),
                                  eis_event_pointer_get_dy(event), time);
        }
        break;
    case EIS_EVENT_POINTER_MOTION_ABSOLUTE:
        if (device->kind() == EisInputDevice::Kind::AbsolutePointer) {
            const QPointF point = absToNormalized(eis_event_pointer_get_absolute_x(event),
                                                   eis_event_pointer_get_absolute_y(event));
            device->pointerMotionAbsolute(point.x(), point.y(), time);
        }
        break;
    case EIS_EVENT_BUTTON_BUTTON:
        if (isPointerKind(device->kind())) {
            device->pointerButton(eis_event_button_get_button(event),
                                  eis_event_button_get_is_press(event), time);
        }
        break;
    case EIS_EVENT_SCROLL_DELTA:
        if (isPointerKind(device->kind())) {
            device->pointerScroll(eis_event_scroll_get_dx(event),
                                  eis_event_scroll_get_dy(event), 0, 0, false, time);
        }
        break;
    case EIS_EVENT_SCROLL_DISCRETE:
        if (isPointerKind(device->kind())) {
            device->pointerScroll(0, 0,
                                  eis_event_scroll_get_discrete_dx(event),
                                  eis_event_scroll_get_discrete_dy(event), true, time);
        }
        break;
    case EIS_EVENT_SCROLL_STOP:
        if (isPointerKind(device->kind())) {
            device->pointerScrollStop(eis_event_scroll_get_stop_x(event),
                                      eis_event_scroll_get_stop_y(event), false, time);
        }
        break;
    case EIS_EVENT_SCROLL_CANCEL:
        if (isPointerKind(device->kind())) {
            device->pointerScrollStop(eis_event_scroll_get_stop_x(event),
                                      eis_event_scroll_get_stop_y(event), true, time);
        }
        break;
    case EIS_EVENT_KEYBOARD_KEY:
        if (device->kind() == EisInputDevice::Kind::Keyboard) {
            device->key(eis_event_keyboard_get_key(event),
                        eis_event_keyboard_get_key_is_press(event), time);
        }
        break;
    case EIS_EVENT_TOUCH_DOWN:
        if (device->kind() == EisInputDevice::Kind::Touch) {
            const QPointF point = absToNormalized(eis_event_touch_get_x(event),
                                                  eis_event_touch_get_y(event));
            device->touchDown(eis_event_touch_get_id(event), point.x(), point.y(), time);
        }
        break;
    case EIS_EVENT_TOUCH_MOTION:
        if (device->kind() == EisInputDevice::Kind::Touch) {
            const QPointF point = absToNormalized(eis_event_touch_get_x(event),
                                                  eis_event_touch_get_y(event));
            device->touchMotion(eis_event_touch_get_id(event), point.x(), point.y(), time);
        }
        break;
    case EIS_EVENT_TOUCH_UP:
        if (device->kind() == EisInputDevice::Kind::Touch) {
            device->touchUp(eis_event_touch_get_id(event),
                            eis_event_touch_get_is_cancel(event), time);
        }
        break;
    default:
        break;
    }
}

void EisContext::connectClient(eis_client *client)
{
    if (!client)
        return;
    if (!eis_client_is_sender(client)) {
        qCDebug(lcTlEis) << "Rejecting receiving EIS client";
        eis_client_disconnect(client);
        return;
    }
    if (m_clients.contains(client))
        return;

    eis_client_connect(client);
    auto *seat = eis_client_new_seat(client, "seat0");
    if (!seat) {
        qCWarning(lcTlEis) << "Failed to create EIS seat for client";
        eis_client_disconnect(client);
        return;
    }

    if (m_capabilities & Keyboard)
        eis_seat_configure_capability(seat, EIS_DEVICE_CAP_KEYBOARD);
    if (m_capabilities & Pointer) {
        eis_seat_configure_capability(seat, EIS_DEVICE_CAP_POINTER);
        eis_seat_configure_capability(seat, EIS_DEVICE_CAP_POINTER_ABSOLUTE);
        eis_seat_configure_capability(seat, EIS_DEVICE_CAP_SCROLL);
        eis_seat_configure_capability(seat, EIS_DEVICE_CAP_BUTTON);
    }
    if (m_capabilities & TouchScreen)
        eis_seat_configure_capability(seat, EIS_DEVICE_CAP_TOUCH);
    eis_seat_add(seat);

    auto *state = new ClientState;
    state->client = client;
    state->seat = seat;
    eis_client_set_user_data(client, state);
    eis_seat_set_user_data(seat, state);
    m_clients.insert(client, state);

    qCDebug(lcTlEis) << "Accepted sender EIS client for app" << m_appId;
}

void EisContext::disconnectClient(eis_client *client)
{
    auto *state = static_cast<ClientState *>(eis_client_get_user_data(client));
    if (!state)
        return;
    m_clients.remove(client);
    eis_client_set_user_data(client, nullptr);

    auto destroy = [this](std::unique_ptr<EisInputDevice> &device) {
        if (!device)
            return;
        m_devices.remove(device->handle());
        device.reset();
    };
    destroy(state->pointer);
    destroy(state->absolutePointer);
    destroy(state->keyboard);
    destroy(state->touch);

    if (state->seat) {
        eis_seat_set_user_data(state->seat, nullptr);
        eis_seat_unref(state->seat);
        state->seat = nullptr;
    }
    state->client = nullptr;
    delete state;
}

void EisContext::bindSeat(eis_event *event, ClientState *state)
{
    updateDevices(state, event);
}

void EisContext::updateDevices(ClientState *state, eis_event *event)
{
    if (!state || !state->seat)
        return;
    const bool wantsPointer = (m_capabilities & Pointer)
        && eis_event_seat_has_capability(event, EIS_DEVICE_CAP_POINTER);
    const bool wantsAbsolute = (m_capabilities & Pointer)
        && eis_event_seat_has_capability(event, EIS_DEVICE_CAP_POINTER_ABSOLUTE);
    const bool wantsKeyboard = (m_capabilities & Keyboard)
        && eis_event_seat_has_capability(event, EIS_DEVICE_CAP_KEYBOARD);
    const bool wantsTouch = (m_capabilities & TouchScreen)
        && eis_event_seat_has_capability(event, EIS_DEVICE_CAP_TOUCH);

    if (wantsPointer && !state->pointer) {
        state->pointer = createPointer(state);
        if (state->pointer)
            state->pointer->attach();
    } else if (!wantsPointer && state->pointer) {
        destroyDevice(state, state->pointer.get());
    }

    if (wantsAbsolute && !state->absolutePointer) {
        state->absolutePointer = createAbsolutePointer(state);
        if (state->absolutePointer)
            state->absolutePointer->attach();
    } else if (!wantsAbsolute && state->absolutePointer) {
        destroyDevice(state, state->absolutePointer.get());
    }

    if (wantsKeyboard && !state->keyboard) {
        state->keyboard = createKeyboard(state);
        if (state->keyboard)
            state->keyboard->attach();
    } else if (!wantsKeyboard && state->keyboard) {
        destroyDevice(state, state->keyboard.get());
    }

    if (wantsTouch && !state->touch) {
        state->touch = createTouch(state);
        if (state->touch)
            state->touch->attach();
    } else if (!wantsTouch && state->touch) {
        destroyDevice(state, state->touch.get());
    }
}

void EisContext::updateScreens()
{
    for (auto *state : std::as_const(m_clients)) {
        if (state->absolutePointer) {
            m_devices.remove(state->absolutePointer->handle());
            state->absolutePointer.reset();
            state->absolutePointer = createAbsolutePointer(state);
            if (state->absolutePointer)
                state->absolutePointer->attach();
        }
        if (state->touch) {
            m_devices.remove(state->touch->handle());
            state->touch.reset();
            state->touch = createTouch(state);
            if (state->touch)
                state->touch->attach();
        }
    }
}

void EisContext::destroyDevice(ClientState *state, EisInputDevice *device)
{
    if (!state || !device)
        return;
    m_devices.remove(device->handle());
    if (state->pointer.get() == device)
        state->pointer.reset();
    else if (state->absolutePointer.get() == device)
        state->absolutePointer.reset();
    else if (state->keyboard.get() == device)
        state->keyboard.reset();
    else if (state->touch.get() == device)
        state->touch.reset();
}

eis_device *EisContext::newDevice(eis_seat *seat, const QString &name, quint32 capabilities)
{
    if (!seat)
        return nullptr;
    auto *device = eis_seat_new_device(seat);
    if (!device)
        return nullptr;
    auto *client = eis_seat_get_client(seat);
    const char *clientName = client ? eis_client_get_name(client) : nullptr;
    QByteArray fullName = QByteArray(clientName ? clientName : "eis") + " " + name.toUtf8();
    eis_device_configure_name(device, fullName.constData());

    static const eis_device_capability allCaps[] = {
        EIS_DEVICE_CAP_POINTER,
        EIS_DEVICE_CAP_POINTER_ABSOLUTE,
        EIS_DEVICE_CAP_KEYBOARD,
        EIS_DEVICE_CAP_TOUCH,
        EIS_DEVICE_CAP_SCROLL,
        EIS_DEVICE_CAP_BUTTON,
    };
    for (const auto cap : allCaps) {
        if (capabilities & static_cast<quint32>(cap))
            eis_device_configure_capability(device, cap);
    }
    return device;
}

std::unique_ptr<EisInputDevice> EisContext::createPointer(ClientState *state)
{
    auto *server = WaylandServer::instance();
    if (!state || !state->seat || !server || !server->seat())
        return {};
    auto *virtualDevice = new WVirtualInputDevice(server->seat(), WVirtualInputDevice::Type::Pointer,
                                                   QStringLiteral("eis-pointer"));
    auto *device = newDevice(state->seat, QStringLiteral("eis pointer"),
                             EIS_DEVICE_CAP_POINTER | EIS_DEVICE_CAP_SCROLL | EIS_DEVICE_CAP_BUTTON);
    if (!device) {
        delete virtualDevice;
        return {};
    }
    auto obj = std::unique_ptr<EisInputDevice>(new EisInputDevice(EisInputDevice::Kind::Pointer, device,
                                                                  virtualDevice, this));
    m_devices.insert(device, obj.get());
    return obj;
}

std::unique_ptr<EisInputDevice> EisContext::createAbsolutePointer(ClientState *state)
{
    auto *server = WaylandServer::instance();
    if (!state || !state->seat || !server || !server->seat())
        return {};
    auto *virtualDevice = new WVirtualInputDevice(server->seat(), WVirtualInputDevice::Type::Pointer,
                                                   QStringLiteral("eis-absolute-pointer"));
    auto *device = newDevice(state->seat, QStringLiteral("eis absolute pointer"),
                             EIS_DEVICE_CAP_POINTER_ABSOLUTE | EIS_DEVICE_CAP_SCROLL | EIS_DEVICE_CAP_BUTTON);
    if (!device) {
        delete virtualDevice;
        return {};
    }
    if (!addOutputRegions(device)) {
        delete virtualDevice;
        eis_device_unref(device);
        return {};
    }
    auto obj = std::unique_ptr<EisInputDevice>(new EisInputDevice(EisInputDevice::Kind::AbsolutePointer, device,
                                                                  virtualDevice, this));
    m_devices.insert(device, obj.get());
    return obj;
}

std::unique_ptr<EisInputDevice> EisContext::createKeyboard(ClientState *state)
{
    auto *server = WaylandServer::instance();
    if (!state || !state->seat || !server || !server->seat())
        return {};
    auto *virtualDevice = new WVirtualInputDevice(server->seat(), WVirtualInputDevice::Type::Keyboard,
                                                   QStringLiteral("eis-keyboard"));
    auto *device = newDevice(state->seat, QStringLiteral("eis keyboard"), EIS_DEVICE_CAP_KEYBOARD);
    if (!device) {
        delete virtualDevice;
        return {};
    }
    const QByteArray keymapData = virtualDevice->keymapString();
    if (!keymapData.isEmpty()) {
        const int fd = createKeymapMemfd(keymapData);
        if (fd >= 0) {
            auto *keymap = eis_device_new_keymap(device, EIS_KEYMAP_TYPE_XKB, fd,
                                                 static_cast<size_t>(keymapData.size()));
            ::close(fd);
            if (keymap) {
                eis_keymap_add(keymap);
                eis_keymap_unref(keymap);
            }
        }
    }
    auto obj = std::unique_ptr<EisInputDevice>(new EisInputDevice(EisInputDevice::Kind::Keyboard, device,
                                                                  virtualDevice, this));
    m_devices.insert(device, obj.get());
    return obj;
}

std::unique_ptr<EisInputDevice> EisContext::createTouch(ClientState *state)
{
    auto *server = WaylandServer::instance();
    if (!state || !state->seat || !server || !server->seat())
        return {};
    auto *virtualDevice = new WVirtualInputDevice(server->seat(), WVirtualInputDevice::Type::Touch,
                                                   QStringLiteral("eis-touch"));
    auto *device = newDevice(state->seat, QStringLiteral("eis touch"), EIS_DEVICE_CAP_TOUCH);
    if (!device) {
        delete virtualDevice;
        return {};
    }
    if (!addOutputRegions(device)) {
        delete virtualDevice;
        eis_device_unref(device);
        return {};
    }
    auto obj = std::unique_ptr<EisInputDevice>(new EisInputDevice(EisInputDevice::Kind::Touch, device,
                                                                  virtualDevice, this));
    m_devices.insert(device, obj.get());
    return obj;
}

bool EisContext::addOutputRegions(eis_device *device) const
{
    auto *server = WaylandServer::instance();
    if (!server || !server->seat() || !server->seat()->cursor())
        return false;
    auto *cursor = server->seat()->cursor();
    if (!cursor || !cursor->layout() || !cursor->layout()->handle())
        return false;
    auto *layout = cursor->layout()->handle();

    const QRectF fullBox = layoutBox();
    if (fullBox.isEmpty())
        return false;
    const double shiftX = coordinateShiftX();
    const double shiftY = coordinateShiftY();

    bool added = false;
    for (auto *output : server->outputs()) {
        if (!output || !output->output())
            continue;
        auto *woutput = output->output();
        auto *wlrOutput = woutput->handle();
        if (!wlrOutput)
            continue;
        struct wlr_box box {};
        wlr_output_layout_get_box(layout, wlrOutput, &box);
        if (box.width <= 0 || box.height <= 0)
            continue;
        auto *region = eis_device_new_region(device);
        if (!region)
            continue;
        eis_region_set_offset(region,
                              static_cast<uint32_t>(std::lround(box.x + shiftX)),
                              static_cast<uint32_t>(std::lround(box.y + shiftY)));
        eis_region_set_size(region, static_cast<uint32_t>(box.width), static_cast<uint32_t>(box.height));
        eis_region_set_physical_scale(region, woutput->scale());
        const QByteArray outputName = woutput->name().toUtf8();
        eis_region_set_mapping_id(region, outputName.constData());
        eis_region_add(region);
        eis_region_unref(region);
        added = true;
    }
    return added;
}

QRectF EisContext::layoutBox() const
{
    auto *server = WaylandServer::instance();
    if (!server || !server->seat() || !server->seat()->cursor())
        return {};
    auto *cursor = server->seat()->cursor();
    if (!cursor || !cursor->layout() || !cursor->layout()->handle())
        return {};
    struct wlr_box box {};
    wlr_output_layout_get_box(cursor->layout()->handle(), nullptr, &box);
    return QRectF(box.x, box.y, box.width, box.height);
}

double EisContext::coordinateShiftX() const
{
    const QRectF box = layoutBox();
    return box.x() < 0 ? -box.x() : 0.0;
}

double EisContext::coordinateShiftY() const
{
    const QRectF box = layoutBox();
    return box.y() < 0 ? -box.y() : 0.0;
}

QPointF EisContext::absToNormalized(double x, double y) const
{
    const QRectF box = layoutBox();
    if (box.isEmpty())
        return QPointF(0.5, 0.5);
    const double layoutX = x - coordinateShiftX();
    const double layoutY = y - coordinateShiftY();
    const double nx = std::clamp((layoutX - box.x()) / box.width(), 0.0, 1.0);
    const double ny = std::clamp((layoutY - box.y()) / box.height(), 0.0, 1.0);
    return QPointF(nx, ny);
}
