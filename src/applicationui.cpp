/*
 * Copyright (c) 2011-2015 BlackBerry Limited.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "applicationui.hpp"
#include "nativerdpview.hpp"
#include "profilestore.hpp"
#include "rdpcontroller.hpp"

#include <bb/cascades/Application>
#include <bb/cascades/AbstractPane>
#include <bb/cascades/Container>
#include <bb/cascades/DeviceShortcut>
#include <bb/cascades/DeviceShortcuts>
#include <bb/cascades/ForeignWindowControl>
#include <bb/cascades/QmlDocument>
#include <bb/cascades/LocaleHandler>
#include <bb/cascades/core/consumetrackpadevent.h>
#include <bb/cascades/core/keylistener.h>
#include <bb/cascades/core/trackpadevent.h>
#include <bb/cascades/core/trackpadhandler.h>
#include <bb/AbstractBpsEventHandler>
#include <bb/system/SystemToast>
#include <QDateTime>
#include <QMetaObject>
#include <QTimer>
#include <QVariant>
#include <bps/bps.h>
#include <bps/navigator.h>
#include <bps/screen.h>
#include <screen/screen.h>
#include <cerrno>
#include <cmath>

using namespace bb::cascades;

namespace
{
    const int kMaxScreenTouches = 8;
    const bool kEnableNativeRdpWindow = true;
    const int kNativeCreateMaxAttempts = 10;
    const int kNativeCreateRetryMs = 150;
    const float kRdpScreenWidth = 720.0f;
    const float kRdpScreenHeight = 720.0f;
    const float kPhysicalTrackpadDigitalStep = 8.0f;
    const float kHomeTrackpadNavThreshold = 6.0f;
    const int kPostRdpBackSuppressMs = 1500;
    // Keep the Cascades/QML input path as the primary Q20 path; the screen
    // bridges are fallback/native-window companions and can double-route input.
    const bool kUseCascadesInputOverlay = true;
    const bool kUseNativeRdpInputBridge = false;
    const bool kEnableNativeRdpViewInputBridge = true;

    class ScreenInputHandler : public QObject, public bb::AbstractBpsEventHandler
    {
    public:
        ScreenInputHandler(RdpController* controller, ProfileStore* store, QObject* parent = 0)
            : QObject(parent),
              m_controller(controller),
              m_store(store),
              m_context(0),
              m_eventsRequested(false),
              m_havePosition(false),
              m_lastX(0),
              m_lastY(0),
              m_lastButtons(0),
              m_singleTouchPointerActive(false),
              m_ignoreSingleTouchUntilRelease(false),
              m_scrollActive(false),
              m_scrollLastX(0.0f),
              m_scrollLastY(0.0f),
              m_eventLogCounter(0)
        {
            clearTouches();
            if (screen_create_context(&m_context, SCREEN_APPLICATION_CONTEXT) != 0) {
                log(QString::fromLatin1("screen_bridge_create_context_failed errno=%1").arg(errno));
                return;
            }

            if (screen_request_events(m_context) != BPS_SUCCESS) {
                log(QString::fromLatin1("screen_bridge_request_events_failed errno=%1").arg(errno));
                screen_destroy_context(m_context);
                m_context = 0;
                return;
            }

            m_eventsRequested = true;
            subscribe(screen_get_domain());
            log(QString::fromLatin1("screen_bridge_ready mode=%1")
                .arg(kUseNativeRdpInputBridge ? QLatin1String("keyboard_native_pointer") :
                     (kUseCascadesInputOverlay ? QLatin1String("keyboard_only") :
                                                  QLatin1String("pointer_and_keyboard"))));
        }

        virtual ~ScreenInputHandler()
        {
            if (m_eventsRequested && m_context) {
                screen_stop_events(m_context);
            }
            if (m_context) {
                screen_destroy_context(m_context);
            }
        }

        virtual void event(bps_event_t* event)
        {
            if (!event || !m_controller || !m_controller->active()) {
                return;
            }

            if (bps_event_get_domain(event) != screen_get_domain()) {
                return;
            }

            if (bps_event_get_code(event) == BPS_SCREEN_FAILURE) {
                log(QString::fromLatin1("screen_bridge_failure errno=%1")
                    .arg(screen_event_get_errno(event)));
                return;
            }

            if (bps_event_get_code(event) != BPS_SCREEN_EVENT) {
                return;
            }

            screen_event_t screenEvent = screen_event_get_event(event);
            if (!screenEvent) {
                return;
            }

            int type = 0;
            if (screen_get_event_property_iv(screenEvent, SCREEN_PROPERTY_TYPE, &type) != 0) {
                return;
            }

            if (type == SCREEN_EVENT_KEYBOARD) {
                handleKeyboardEvent(screenEvent);
                return;
            }

            if (type == SCREEN_EVENT_MTOUCH_TOUCH ||
                    type == SCREEN_EVENT_MTOUCH_MOVE ||
                    type == SCREEN_EVENT_MTOUCH_RELEASE) {
                if (kUseNativeRdpInputBridge) {
                    return;
                }
                if (kUseCascadesInputOverlay) {
                    return;
                }
                handleTouchEvent(screenEvent, type);
                return;
            }

            if (kUseCascadesInputOverlay || kUseNativeRdpInputBridge) {
                return;
            }

            if (type != SCREEN_EVENT_POINTER && type != SCREEN_EVENT_JOG &&
                    type != SCREEN_EVENT_GAMEPAD && type != SCREEN_EVENT_JOYSTICK) {
                return;
            }

            int buttons = m_lastButtons;
            int position[2] = { 0, 0 };
            int displacement[2] = { 0, 0 };
            bool havePosition = false;
            bool haveDisplacement = false;
            float dx = 0.0f;
            float dy = 0.0f;

            screen_get_event_property_iv(screenEvent, SCREEN_PROPERTY_BUTTONS, &buttons);
            haveDisplacement =
                    screen_get_event_property_iv(screenEvent, SCREEN_PROPERTY_DISPLACEMENT,
                                                 displacement) == 0;
            havePosition =
                    screen_get_event_property_iv(screenEvent, SCREEN_PROPERTY_POSITION,
                                                 position) == 0;

            if (haveDisplacement && (displacement[0] != 0 || displacement[1] != 0)) {
                dx = static_cast<float>(displacement[0]);
                dy = static_cast<float>(displacement[1]);
            } else if (type != SCREEN_EVENT_POINTER &&
                       digitalDirectionDelta(buttons, &dx, &dy)) {
                haveDisplacement = true;
            } else if (havePosition && m_havePosition) {
                dx = static_cast<float>(position[0] - m_lastX);
                dy = static_cast<float>(position[1] - m_lastY);
            }

            if (havePosition) {
                m_havePosition = true;
                m_lastX = position[0];
                m_lastY = position[1];
            }

            const bool wasPressed = primaryButtons(type, m_lastButtons) != 0;
            const bool isPressed = primaryButtons(type, buttons) != 0;
            if (wasPressed != isPressed) {
                m_controller->screenTrackpadButton(isPressed, buttons, type);
            }

            if (dx != 0.0f || dy != 0.0f) {
                m_controller->screenTrackpadMove(dx, dy, type);
            }

            if ((dx != 0.0f || dy != 0.0f || wasPressed != isPressed) &&
                    ((m_eventLogCounter++ % 48) == 0)) {
                log(QString::fromLatin1("screen_bridge_event type=%1 dx=%2 dy=%3 buttons=0x%4 disp=%5 pos=%6")
                    .arg(type)
                    .arg(dx, 0, 'f', 2)
                    .arg(dy, 0, 'f', 2)
                    .arg(buttons, 0, 16)
                    .arg(haveDisplacement ? QLatin1String("yes") : QLatin1String("no"))
                    .arg(havePosition ? QLatin1String("yes") : QLatin1String("no")));
            }

            m_lastButtons = buttons;
        }

    private:
        struct TouchPoint
        {
            bool active;
            int id;
            float x;
            float y;
        };

        void log(const QString& message) const
        {
            if (m_store) {
                m_store->log(message);
            }
        }

        void clearTouches()
        {
            for (int i = 0; i < kMaxScreenTouches; ++i) {
                m_touches[i].active = false;
                m_touches[i].id = -1;
                m_touches[i].x = 0.0f;
                m_touches[i].y = 0.0f;
            }
            m_scrollActive = false;
            m_singleTouchPointerActive = false;
            m_ignoreSingleTouchUntilRelease = false;
            m_scrollLastX = 0.0f;
            m_scrollLastY = 0.0f;
        }

        bool eventPosition(screen_event_t screenEvent, float* x, float* y) const
        {
            int position[2] = { 0, 0 };
            if (!x || !y ||
                    screen_get_event_property_iv(screenEvent, SCREEN_PROPERTY_POSITION,
                                                 position) != 0) {
                return false;
            }

            *x = static_cast<float>(position[0]);
            *y = static_cast<float>(position[1]);
            return true;
        }

        float pointerYFromScreen(float y) const
        {
            return kRdpScreenHeight - y;
        }

        int dpadButtons() const
        {
            return SCREEN_DPAD_UP_GAME_BUTTON |
                    SCREEN_DPAD_DOWN_GAME_BUTTON |
                    SCREEN_DPAD_LEFT_GAME_BUTTON |
                    SCREEN_DPAD_RIGHT_GAME_BUTTON;
        }

        int primaryButtons(int type, int buttons) const
        {
            if (type == SCREEN_EVENT_POINTER) {
                return buttons & (SCREEN_LEFT_MOUSE_BUTTON | SCREEN_RIGHT_MOUSE_BUTTON);
            }

            return buttons & ~dpadButtons();
        }

        bool digitalDirectionDelta(int buttons, float* dx, float* dy) const
        {
            float x = 0.0f;
            float y = 0.0f;

            if (!dx || !dy) {
                return false;
            }

            if (buttons & SCREEN_DPAD_LEFT_GAME_BUTTON) {
                x -= kPhysicalTrackpadDigitalStep;
            }
            if (buttons & SCREEN_DPAD_RIGHT_GAME_BUTTON) {
                x += kPhysicalTrackpadDigitalStep;
            }
            if (buttons & SCREEN_DPAD_UP_GAME_BUTTON) {
                y -= kPhysicalTrackpadDigitalStep;
            }
            if (buttons & SCREEN_DPAD_DOWN_GAME_BUTTON) {
                y += kPhysicalTrackpadDigitalStep;
            }

            *dx = x;
            *dy = y;
            return x != 0.0f || y != 0.0f;
        }

        int eventTouchId(screen_event_t screenEvent) const
        {
            int touchId = 0;
            if (screen_get_event_property_iv(screenEvent, SCREEN_PROPERTY_TOUCH_ID,
                                             &touchId) != 0) {
                return 0;
            }
            return touchId;
        }

        TouchPoint* findTouch(int touchId)
        {
            for (int i = 0; i < kMaxScreenTouches; ++i) {
                if (m_touches[i].active && m_touches[i].id == touchId) {
                    return &m_touches[i];
                }
            }
            return 0;
        }

        TouchPoint* upsertTouch(int touchId, float x, float y)
        {
            TouchPoint* touch = findTouch(touchId);
            if (touch) {
                touch->x = x;
                touch->y = y;
                return touch;
            }

            for (int i = 0; i < kMaxScreenTouches; ++i) {
                if (!m_touches[i].active) {
                    m_touches[i].active = true;
                    m_touches[i].id = touchId;
                    m_touches[i].x = x;
                    m_touches[i].y = y;
                    return &m_touches[i];
                }
            }

            log(QString::fromLatin1("screen_touch_overflow id=%1 x=%2 y=%3")
                .arg(touchId)
                .arg(x, 0, 'f', 2)
                .arg(y, 0, 'f', 2));
            return 0;
        }

        void removeTouch(int touchId)
        {
            TouchPoint* touch = findTouch(touchId);
            if (!touch) {
                return;
            }

            touch->active = false;
            touch->id = -1;
            touch->x = 0.0f;
            touch->y = 0.0f;
        }

        int activeTouchCount() const
        {
            int count = 0;
            for (int i = 0; i < kMaxScreenTouches; ++i) {
                if (m_touches[i].active) {
                    ++count;
                }
            }
            return count;
        }

        bool touchCentroid(float* x, float* y) const
        {
            int count = 0;
            float sumX = 0.0f;
            float sumY = 0.0f;

            if (!x || !y) {
                return false;
            }

            for (int i = 0; i < kMaxScreenTouches; ++i) {
                if (!m_touches[i].active) {
                    continue;
                }
                sumX += m_touches[i].x;
                sumY += m_touches[i].y;
                ++count;
            }

            if (count < 2) {
                return false;
            }

            *x = sumX / static_cast<float>(count);
            *y = sumY / static_cast<float>(count);
            return true;
        }

        void beginScrollIfReady(int type)
        {
            float cx = 0.0f;
            float cy = 0.0f;
            const int count = activeTouchCount();
            if (count < 2 || !touchCentroid(&cx, &cy)) {
                return;
            }

            m_controller->pointerCancel();
            m_singleTouchPointerActive = false;
            m_ignoreSingleTouchUntilRelease = true;
            m_controller->screenScrollBegin(count, cx, cy, type);
            m_scrollActive = true;
            m_scrollLastX = cx;
            m_scrollLastY = cy;
            log(QString::fromLatin1("screen_touch_scroll_begin touches=%1 centroid=%2,%3")
                .arg(count)
                .arg(cx, 0, 'f', 2)
                .arg(cy, 0, 'f', 2));
        }

        void updateScroll(int type)
        {
            float cx = 0.0f;
            float cy = 0.0f;
            const int count = activeTouchCount();
            if (count < 2 || !touchCentroid(&cx, &cy)) {
                return;
            }

            if (!m_scrollActive) {
                beginScrollIfReady(type);
                return;
            }

            m_controller->screenScrollMove(cx - m_scrollLastX, cy - m_scrollLastY,
                                           count, type);
            m_scrollLastX = cx;
            m_scrollLastY = cy;
        }

        void endScrollIfNeeded(int type)
        {
            const int count = activeTouchCount();
            if (!m_scrollActive || count >= 2) {
                return;
            }

            m_controller->screenScrollEnd(count, type);
            m_scrollActive = false;
            m_scrollLastX = 0.0f;
            m_scrollLastY = 0.0f;
            log(QString::fromLatin1("screen_touch_scroll_end touches=%1").arg(count));
        }

        void handleTouchEvent(screen_event_t screenEvent, int type)
        {
            float x = 0.0f;
            float y = 0.0f;
            if (!eventPosition(screenEvent, &x, &y)) {
                return;
            }

            const int touchId = eventTouchId(screenEvent);
            if (type == SCREEN_EVENT_MTOUCH_TOUCH) {
                upsertTouch(touchId, x, y);
                const int count = activeTouchCount();
                if (count >= 2) {
                    beginScrollIfReady(type);
                } else if (count == 1 && !m_ignoreSingleTouchUntilRelease) {
                    m_controller->pointerDown(x, pointerYFromScreen(y),
                                              kRdpScreenWidth, kRdpScreenHeight);
                    m_singleTouchPointerActive = true;
                    log(QString::fromLatin1("screen_touch_pointer_down id=%1 pos=%2,%3")
                        .arg(touchId)
                        .arg(x, 0, 'f', 2)
                        .arg(y, 0, 'f', 2));
                }
                return;
            }

            if (type == SCREEN_EVENT_MTOUCH_MOVE) {
                upsertTouch(touchId, x, y);
                const int count = activeTouchCount();
                if (count >= 2) {
                    updateScroll(type);
                } else if (count == 1 && m_singleTouchPointerActive &&
                           !m_ignoreSingleTouchUntilRelease) {
                    m_controller->pointerMove(x, pointerYFromScreen(y),
                                              kRdpScreenWidth, kRdpScreenHeight);
                }
                return;
            }

            if (type == SCREEN_EVENT_MTOUCH_RELEASE) {
                const int countBeforeRelease = activeTouchCount();
                if (m_scrollActive && countBeforeRelease >= 2) {
                    TouchPoint* touch = findTouch(touchId);
                    if (touch) {
                        touch->x = x;
                        touch->y = y;
                        updateScroll(type);
                    }
                } else if (countBeforeRelease == 1 && m_singleTouchPointerActive &&
                           !m_ignoreSingleTouchUntilRelease) {
                    m_controller->pointerUp(x, pointerYFromScreen(y),
                                            kRdpScreenWidth, kRdpScreenHeight);
                    log(QString::fromLatin1("screen_touch_pointer_up id=%1 pos=%2,%3")
                        .arg(touchId)
                        .arg(x, 0, 'f', 2)
                        .arg(y, 0, 'f', 2));
                }
                removeTouch(touchId);
                endScrollIfNeeded(type);
                if (activeTouchCount() == 0) {
                    m_singleTouchPointerActive = false;
                    m_ignoreSingleTouchUntilRelease = false;
                }
            }
        }

        void handleScrollTouchEvent(screen_event_t screenEvent, int type)
        {
            float x = 0.0f;
            float y = 0.0f;
            if (!eventPosition(screenEvent, &x, &y)) {
                return;
            }

            const int touchId = eventTouchId(screenEvent);
            if (type == SCREEN_EVENT_MTOUCH_TOUCH) {
                upsertTouch(touchId, x, y);
                if (activeTouchCount() >= 2) {
                    beginScrollIfReady(type);
                }
                return;
            }

            if (type == SCREEN_EVENT_MTOUCH_MOVE) {
                upsertTouch(touchId, x, y);
                if (activeTouchCount() >= 2) {
                    updateScroll(type);
                }
                return;
            }

            if (type == SCREEN_EVENT_MTOUCH_RELEASE) {
                const int countBeforeRelease = activeTouchCount();
                if (m_scrollActive && countBeforeRelease >= 2) {
                    TouchPoint* touch = findTouch(touchId);
                    if (touch) {
                        touch->x = x;
                        touch->y = y;
                        updateScroll(type);
                    }
                }

                removeTouch(touchId);
                endScrollIfNeeded(type);
                if (activeTouchCount() == 0) {
                    m_singleTouchPointerActive = false;
                    m_ignoreSingleTouchUntilRelease = false;
                }
            }
        }

        void handleKeyboardEvent(screen_event_t screenEvent)
        {
            int keyFlags = 0;
            int keySym = 0;
            int alternateSym = 0;
            bool hasAlternate = false;

            if (screen_get_event_property_iv(screenEvent, SCREEN_PROPERTY_KEY_FLAGS,
                                             &keyFlags) != 0 ||
                    (keyFlags & SCREEN_FLAG_SYM_VALID) == 0 ||
                    screen_get_event_property_iv(screenEvent, SCREEN_PROPERTY_KEY_SYM,
                                                 &keySym) != 0) {
                return;
            }

            hasAlternate =
                    screen_get_event_property_iv(screenEvent,
                                                 SCREEN_PROPERTY_KEY_ALTERNATE_SYM,
                                                 &alternateSym) == 0;
            if (hasAlternate) {
                m_controller->rememberAlternateSymbol(keySym, alternateSym);
            }

            if ((m_eventLogCounter++ % 48) == 0) {
                log(QString::fromLatin1("screen_key_bridge flags=0x%1 sym=0x%2 alt=0x%3 has_alt=%4")
                    .arg(keyFlags, 0, 16)
                    .arg(keySym, 0, 16)
                    .arg(alternateSym, 0, 16)
                    .arg(hasAlternate ? QLatin1String("true") : QLatin1String("false")));
            }
        }

        RdpController* m_controller;
        ProfileStore* m_store;
        screen_context_t m_context;
        bool m_eventsRequested;
        bool m_havePosition;
        int m_lastX;
        int m_lastY;
        int m_lastButtons;
        TouchPoint m_touches[kMaxScreenTouches];
        bool m_singleTouchPointerActive;
        bool m_ignoreSingleTouchUntilRelease;
        bool m_scrollActive;
        float m_scrollLastX;
        float m_scrollLastY;
        int m_eventLogCounter;
    };

    class NavigatorInputHandler : public QObject, public bb::AbstractBpsEventHandler
    {
    public:
        NavigatorInputHandler(RdpController* controller, ProfileStore* store,
                              QObject* parent = 0)
            : QObject(parent),
              m_controller(controller),
              m_store(store),
              m_eventsRequested(false)
        {
            if (navigator_request_events(0) != BPS_SUCCESS) {
                log(QString::fromLatin1("navigator_bridge_request_events_failed errno=%1")
                    .arg(errno));
                return;
            }

            m_eventsRequested = true;
            subscribe(navigator_get_domain());
            log(QString::fromLatin1("navigator_bridge_ready"));
        }

        virtual ~NavigatorInputHandler()
        {
            if (m_eventsRequested) {
                navigator_stop_events(0);
            }
        }

        virtual void event(bps_event_t* event)
        {
            if (!event || !m_controller ||
                    bps_event_get_domain(event) != navigator_get_domain()) {
                return;
            }

            const int navCode = bps_event_get_code(event);
            const bool wantsBack = m_controller->active() || m_controller->viewOpen();
            log(QString::fromLatin1("navigator_event code=%1 active=%2")
                .arg(navCode)
                .arg(m_controller->active() ? QLatin1String("true") : QLatin1String("false")));

            if (navCode == NAVIGATOR_SYSKEY_PRESS) {
                const int syskey = navigator_event_get_syskey_key(event);
                const char* syskeyId = navigator_event_get_syskey_id(event);
                const bool willHandle = (syskey == NAVIGATOR_SYSKEY_BACK && wantsBack);

                log(QString::fromLatin1("navigator_syskey key=%1 id_set=%2 will_handle=%3")
                    .arg(syskey)
                    .arg(syskeyId ? QLatin1String("true") : QLatin1String("false"))
                    .arg(willHandle ? QLatin1String("true") : QLatin1String("false")));

                if (syskeyId) {
                    const int rc = navigator_syskey_press_response(syskeyId, willHandle);
                    log(QString::fromLatin1("navigator_syskey_response rc=%1 errno=%2")
                        .arg(rc)
                        .arg(errno));
                }

                if (willHandle) {
                    m_controller->requestBack();
                }
                return;
            }

            if (navCode == NAVIGATOR_BACK && wantsBack) {
                m_controller->requestBack();
                return;
            }

            if (navCode == NAVIGATOR_EXIT) {
                log(QString::fromLatin1("navigator_exit_disconnect active=%1")
                    .arg(m_controller->active() ? QLatin1String("true") : QLatin1String("false")));
                if (m_controller->active()) {
                    m_controller->disconnectSession();
                }
            }
        }

    private:
        void log(const QString& message) const
        {
            if (m_store) {
                m_store->log(message);
            }
        }

        RdpController* m_controller;
        ProfileStore* m_store;
        bool m_eventsRequested;
    };

    TrackpadHandler* addTrackpadHandler(Container* target, RdpController* controller,
                                        ConsumeTrackpadEvent::Types consumeMode)
    {
        if (!target || !controller) {
            return 0;
        }

        TrackpadHandler* handler = new TrackpadHandler(target);
        handler->setConsumeTrackpadEvents(consumeMode);
        QObject::connect(handler, SIGNAL(trackpad(bb::cascades::TrackpadEvent*)),
                         controller, SLOT(handleTrackpad(bb::cascades::TrackpadEvent*)));
        target->addEventHandler(handler);
        return handler;
    }
}

ApplicationUI::ApplicationUI() :
        QObject(),
        m_pTranslator(0),
        m_pLocaleHandler(0),
        m_profileStore(0),
        m_rdpController(0),
        m_nativeRdpView(0),
        m_nativeWindowControl(0),
        m_nativeCreateAttempts(0),
        m_rootTrackpadHandler(0),
        m_rdpTrackpadHandler(0),
        m_rdpTouchTrackpadHandler(0),
        m_backShortcut(0),
        m_menuShortcut(0),
        m_backToast(0),
        m_lastRdpMode(false),
        m_lastRdpCloseMs(0),
        m_homeTrackpadAccumX(0.0f),
        m_homeTrackpadAccumY(0.0f),
        m_rootObject(0),
        m_screenInputHandler(0),
        m_navigatorInputHandler(0)
{
    // prepare the localization
    m_pTranslator = new QTranslator(this);
    m_pLocaleHandler = new LocaleHandler(this);

    bool res = QObject::connect(m_pLocaleHandler, SIGNAL(systemLanguageChanged()), this, SLOT(onSystemLanguageChanged()));
    // This is only available in Debug builds
    Q_ASSERT(res);
    // Since the variable is not used in the app, this is added to avoid a
    // compiler warning
    Q_UNUSED(res);

    // initial load
    onSystemLanguageChanged();

    // Create scene document from main.qml asset, the parent is set
    // to ensure the document gets destroyed properly at shut down.
    QmlDocument *qml = QmlDocument::create("asset:///main.qml").parent(this);
    m_profileStore = new ProfileStore(this);
    m_rdpController = new RdpController(this);
    m_screenInputHandler = new ScreenInputHandler(m_rdpController, m_profileStore, this);
    m_navigatorInputHandler =
            new NavigatorInputHandler(m_rdpController, m_profileStore, this);
    QObject::connect(m_rdpController, SIGNAL(activeChanged()), this, SLOT(onRdpActiveChanged()));
    QObject::connect(m_rdpController, SIGNAL(viewOpenChanged()), this, SLOT(onRdpActiveChanged()));
    QObject::connect(m_rdpController, SIGNAL(nativeViewReadyChanged()), this, SLOT(onRdpActiveChanged()));
    QObject::connect(m_rdpController, SIGNAL(backPromptChanged()),
                     this, SLOT(updateBackPromptToast()));
    QObject::connect(m_rdpController, SIGNAL(backPromptRequested(QString)),
                     this, SLOT(showBackPromptToast(QString)));
    qml->setContextProperty("profileStore", m_profileStore);
    qml->setContextProperty("rdpController", m_rdpController);

    // Create root object for the UI
    AbstractPane *root = qml->createRootObject<AbstractPane>();
    if (root) {
        m_rootObject = root;

        KeyListener* keyListener = new KeyListener(root);
        QObject::connect(keyListener, SIGNAL(keyPressed(bb::cascades::KeyEvent*)),
                         m_rdpController, SLOT(handleKeyPressed(bb::cascades::KeyEvent*)));
        QObject::connect(keyListener, SIGNAL(keyReleased(bb::cascades::KeyEvent*)),
                         m_rdpController, SLOT(handleKeyReleased(bb::cascades::KeyEvent*)));
        root->addKeyListener(keyListener);

        m_backShortcut = new DeviceShortcut(DeviceShortcuts::BackTap, root);
        m_backShortcut->setEnabled(false);
        QObject::connect(m_backShortcut, SIGNAL(triggered()),
                         this, SLOT(onDeviceBackShortcut()));
        root->addShortcut(m_backShortcut);

        m_menuShortcut = new DeviceShortcut(DeviceShortcuts::MenuTap, root);
        m_menuShortcut->setEnabled(true);
        QObject::connect(m_menuShortcut, SIGNAL(triggered()),
                         this, SLOT(onDeviceMenuShortcut()));
        root->addShortcut(m_menuShortcut);

        Container* rootContainer = root->findChild<Container*>(QLatin1String("rootContainer"));
        if (rootContainer && kUseCascadesInputOverlay) {
            m_rootTrackpadHandler = addTrackpadHandler(rootContainer, m_rdpController,
                                                       ConsumeTrackpadEvent::None);
            if (m_rootTrackpadHandler) {
                QObject::connect(m_rootTrackpadHandler,
                                 SIGNAL(trackpad(bb::cascades::TrackpadEvent*)),
                                 this,
                                 SLOT(onRootTrackpad(bb::cascades::TrackpadEvent*)));
            }
        }

        Container* rdpView = root->findChild<Container*>(QLatin1String("rdpView"));
        Container* rdpFocusSink = root->findChild<Container*>(QLatin1String("rdpFocusSink"));
        Container* rdpTouchSurface =
                root->findChild<Container*>(QLatin1String("rdpTouchSurface"));
        if (rdpView && kUseCascadesInputOverlay) {
            // Hardware trackpad focus can land on the RDP container, the touch
            // overlay, or the invisible key sink depending on native-window focus.
            m_rdpTrackpadHandler = addTrackpadHandler(rdpView, m_rdpController,
                                                      ConsumeTrackpadEvent::Any);
            const bool focusTrackpad = addTrackpadHandler(rdpFocusSink, m_rdpController,
                                                          ConsumeTrackpadEvent::Any) != 0;
            m_rdpTouchTrackpadHandler = addTrackpadHandler(rdpTouchSurface, m_rdpController,
                                                           ConsumeTrackpadEvent::Any);
            m_profileStore->log(QString::fromLatin1("input_handlers_ready key=yes root_trackpad=%1 rdp_trackpad=yes touch_trackpad=%2 focus_trackpad=%3 navigation=yes back_shortcut=yes")
                                .arg(rootContainer ? QLatin1String("yes") : QLatin1String("no"))
                                .arg(m_rdpTouchTrackpadHandler ? QLatin1String("yes") : QLatin1String("no"))
                                .arg(focusTrackpad ? QLatin1String("yes") : QLatin1String("no")));
        } else {
            m_profileStore->log(QString::fromLatin1("input_handlers_ready key=yes input_mode=%1 root_trackpad=%2 rdp_trackpad=no navigation=yes back_shortcut=yes")
                                .arg(kUseCascadesInputOverlay ? QLatin1String("cascades") :
                                                                 QLatin1String("screen"))
                                .arg(m_rootTrackpadHandler ? QLatin1String("yes") :
                                                             QLatin1String("no")));
        }
        onRdpActiveChanged();
    }

    // Set created root object as the application scene
    Application::instance()->setScene(root);

    if (root) {
        m_nativeWindowControl =
                root->findChild<ForeignWindowControl*>(QLatin1String("rdpNativeWindow"));
        if (m_nativeWindowControl) {
            createNativeRdpView();
        } else {
            m_profileStore->log(QString::fromLatin1("native_rdp_view_missing_foreign_window_control"));
        }
    }
}

void ApplicationUI::createNativeRdpView()
{
    if (!m_nativeWindowControl || !m_rdpController) {
        return;
    }
    if (!kEnableNativeRdpWindow) {
        if (m_nativeRdpView) {
            m_nativeRdpView->destroyWindow();
        }
        m_rdpController->setNativeView(0);
        if (m_profileStore) {
            m_profileStore->log(QString::fromLatin1(
                                    "native_rdp_view_disabled reason=build_flag"));
        }
        return;
    }
    if (m_nativeRdpView && m_nativeRdpView->isReady()) {
        return;
    }

    const QString group = m_nativeWindowControl->windowGroup();
    const QString id = m_nativeWindowControl->windowId();
    if (group.isEmpty() || id.isEmpty()) {
        ++m_nativeCreateAttempts;
        if (m_profileStore) {
            m_profileStore->log(QString::fromLatin1("native_rdp_view_deferred attempt=%1 group_set=%2 id_set=%3")
                                .arg(m_nativeCreateAttempts)
                                .arg(group.isEmpty() ? QLatin1String("false") : QLatin1String("true"))
                                .arg(id.isEmpty() ? QLatin1String("false") : QLatin1String("true")));
        }
        if (m_nativeCreateAttempts < kNativeCreateMaxAttempts) {
            QTimer::singleShot(kNativeCreateRetryMs, this, SLOT(createNativeRdpView()));
        } else if (m_profileStore) {
            m_profileStore->log(QString::fromLatin1("native_rdp_view_fallback reason=window_group_unavailable"));
        }
        return;
    }

    if (!m_nativeRdpView) {
        m_nativeRdpView = new NativeRdpView(this);
    }
    m_nativeRdpView->setInputTarget(m_rdpController, m_profileStore);
    m_nativeRdpView->setInputBridgeEnabled(kEnableNativeRdpViewInputBridge);

    ++m_nativeCreateAttempts;
    const bool created = m_nativeRdpView->createWindow(group, id, 720, 720);
    m_rdpController->setNativeView(created ? m_nativeRdpView : 0);
    if (m_profileStore) {
        m_profileStore->log(QString::fromLatin1("native_rdp_view_create ok=%1 attempt=%2 group=\"%3\" id=\"%4\" error=\"%5\"")
                            .arg(created ? QLatin1String("true") : QLatin1String("false"))
                            .arg(m_nativeCreateAttempts)
                            .arg(group)
                            .arg(id)
                            .arg(m_nativeRdpView->lastError()));
    }
}

void ApplicationUI::onSystemLanguageChanged()
{
    QCoreApplication::instance()->removeTranslator(m_pTranslator);
    // Initiate, load and install the application translation files.
    QString locale_string = QLocale().name();
    QString file_name = QString("BB10RDP_%1").arg(locale_string);
    if (m_pTranslator->load(file_name, "app/native/qm")) {
        QCoreApplication::instance()->installTranslator(m_pTranslator);
    }
}

void ApplicationUI::onRdpActiveChanged()
{
    if (!m_rdpController) {
        return;
    }

    const bool active = m_rdpController->active();
    const bool rdpMode = active || m_rdpController->viewOpen();
    const bool backEnabled = true;

    if (m_lastRdpMode && !rdpMode) {
        m_lastRdpCloseMs = QDateTime::currentMSecsSinceEpoch();
        m_homeTrackpadAccumX = 0.0f;
        m_homeTrackpadAccumY = 0.0f;
        if (m_profileStore) {
            m_profileStore->log(QString::fromLatin1("rdp_mode_closed back_suppress_ms=%1")
                                .arg(kPostRdpBackSuppressMs));
        }
    }
    m_lastRdpMode = rdpMode;

    if (m_rootTrackpadHandler) {
        m_rootTrackpadHandler->setConsumeTrackpadEvents(
                    rdpMode ? ConsumeTrackpadEvent::Any :
                              ConsumeTrackpadEvent::None);
    }
    if (m_rdpTrackpadHandler) {
        m_rdpTrackpadHandler->setConsumeTrackpadEvents(
                    rdpMode ? ConsumeTrackpadEvent::Any :
                              ConsumeTrackpadEvent::None);
    }
    if (m_rdpTouchTrackpadHandler) {
        m_rdpTouchTrackpadHandler->setConsumeTrackpadEvents(
                    rdpMode ? ConsumeTrackpadEvent::Any :
                              ConsumeTrackpadEvent::None);
    }

    if (m_backShortcut) {
        m_backShortcut->setEnabled(backEnabled);
    }
    if (m_menuShortcut) {
        m_menuShortcut->setEnabled(!rdpMode);
    }

    if (m_profileStore) {
        m_profileStore->log(QString::fromLatin1("trackpad_consume root=%1 active=%2 back_shortcut=%3 menu_shortcut=%4 native_ready=%5")
                            .arg(kUseCascadesInputOverlay ?
                                 (rdpMode ? QLatin1String("any") : QLatin1String("none")) :
                                 QLatin1String("screen"))
                            .arg(active ? QLatin1String("true") : QLatin1String("false"))
                            .arg(backEnabled ? QLatin1String("enabled") : QLatin1String("disabled"))
                            .arg(!rdpMode ? QLatin1String("enabled") : QLatin1String("disabled"))
                            .arg(m_rdpController->nativeViewReady() ? QLatin1String("true") :
                                                                       QLatin1String("false")));
    }
}

void ApplicationUI::onRootTrackpad(bb::cascades::TrackpadEvent* event)
{
    if (!event || !m_rootObject || !m_rdpController) {
        return;
    }
    if (m_rdpController->active() || m_rdpController->viewOpen() ||
            m_rootObject->property("profileMenuOpen").toBool() ||
            m_rootObject->property("rdpViewVisible").toBool()) {
        m_homeTrackpadAccumX = 0.0f;
        m_homeTrackpadAccumY = 0.0f;
        return;
    }
    if (!event->isMove()) {
        return;
    }

    m_homeTrackpadAccumX += event->deltaX();
    m_homeTrackpadAccumY += event->deltaY();

    const float absX = std::fabs(m_homeTrackpadAccumX);
    const float absY = std::fabs(m_homeTrackpadAccumY);
    if (absX < kHomeTrackpadNavThreshold && absY < kHomeTrackpadNavThreshold) {
        return;
    }

    int deltaColumns = 0;
    int deltaRows = 0;
    if (absX > absY) {
        deltaColumns = (m_homeTrackpadAccumX > 0.0f) ? 1 : -1;
    } else {
        deltaRows = (m_homeTrackpadAccumY > 0.0f) ? 1 : -1;
    }

    m_homeTrackpadAccumX = 0.0f;
    m_homeTrackpadAccumY = 0.0f;

    QMetaObject::invokeMethod(m_rootObject, "moveProfileFocus",
                              Q_ARG(QVariant, QVariant(deltaColumns)),
                              Q_ARG(QVariant, QVariant(deltaRows)));
    if (m_profileStore) {
        m_profileStore->log(QString::fromLatin1("home_trackpad_focus_move dc=%1 dr=%2")
                            .arg(deltaColumns)
                            .arg(deltaRows));
    }
}

void ApplicationUI::onDeviceBackShortcut()
{
    if (m_profileStore && m_rdpController) {
        m_profileStore->log(QString::fromLatin1("device_back_shortcut active=%1 view_open=%2")
                            .arg(m_rdpController->active() ? QLatin1String("true") : QLatin1String("false"))
                            .arg(m_rdpController->viewOpen() ? QLatin1String("true") : QLatin1String("false")));
    }

    if (m_rootObject && m_rootObject->property("profileMenuOpen").toBool()) {
        QMetaObject::invokeMethod(m_rootObject, "handleDeviceBack");
        return;
    }

    if (m_rdpController && !m_rdpController->active() && !m_rdpController->viewOpen() &&
            m_lastRdpCloseMs > 0) {
        const qint64 deltaMs = QDateTime::currentMSecsSinceEpoch() - m_lastRdpCloseMs;
        if (deltaMs >= 0 && deltaMs < kPostRdpBackSuppressMs) {
            if (m_profileStore) {
                m_profileStore->log(QString::fromLatin1(
                                        "device_back_ignored_after_rdp_close delta_ms=%1")
                                    .arg(deltaMs));
            }
            return;
        }
    }

    if (m_rdpController && m_rdpController->requestBack()) {
        return;
    }

    Application::instance()->quit();
}

void ApplicationUI::onDeviceMenuShortcut()
{
    if (m_profileStore && m_rdpController) {
        m_profileStore->log(QString::fromLatin1("device_menu_shortcut active=%1 view_open=%2")
                            .arg(m_rdpController->active() ? QLatin1String("true") : QLatin1String("false"))
                            .arg(m_rdpController->viewOpen() ? QLatin1String("true") : QLatin1String("false")));
    }

    if (!m_rootObject || !m_rdpController || m_rdpController->viewOpen()) {
        return;
    }

    QMetaObject::invokeMethod(m_rootObject, "openProfileMenu");
}

void ApplicationUI::showBackPromptToast(const QString& text)
{
    if (text.isEmpty()) {
        return;
    }
    if (text == m_lastBackToastText) {
        return;
    }

    if (!m_backToast) {
        m_backToast = new bb::system::SystemToast(this);
        m_backToast->setAutoUpdateEnabled(true);
    }

    const bool firstShow = m_lastBackToastText.isEmpty();
    m_lastBackToastText = text;
    m_backToast->setBody(text);
    if (firstShow) {
        m_backToast->show();
    } else {
        m_backToast->update();
    }
    if (m_profileStore) {
        m_profileStore->log(QString::fromLatin1("back_prompt_toast_shown text=\"%1\"")
                            .arg(text));
    }
}

void ApplicationUI::updateBackPromptToast()
{
    if (!m_rdpController || !m_rdpController->backPromptVisible()) {
        if (m_backToast && !m_lastBackToastText.isEmpty()) {
            m_backToast->cancel();
            if (m_profileStore) {
                m_profileStore->log(QString::fromLatin1("back_prompt_toast_cancelled"));
            }
        }
        m_lastBackToastText.clear();
        return;
    }

    showBackPromptToast(m_rdpController->backPrompt());
}
