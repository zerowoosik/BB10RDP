#include "screeninputrouter.hpp"

#include "profilestore.hpp"
#include "rdpcontroller.hpp"

namespace
{
    const float kDigitalTrackpadStep = 8.0f;
    const int kRelativeEventLogModulo = 48;
}

ScreenInputRouter::ScreenInputRouter(const char* logPrefix, bool flipTouchY,
                                     float surfaceWidth, float surfaceHeight)
    : m_logPrefix(QString::fromLatin1(logPrefix)),
      m_flipTouchY(flipTouchY),
      m_surfaceWidth(surfaceWidth),
      m_surfaceHeight(surfaceHeight),
      m_controller(0),
      m_store(0),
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
}

void ScreenInputRouter::setTarget(RdpController* controller, ProfileStore* store)
{
    m_controller = controller;
    m_store = store;
}

void ScreenInputRouter::reset()
{
    m_havePosition = false;
    m_lastButtons = 0;
    clearTouches();
}

void ScreenInputRouter::log(const QString& message) const
{
    if (m_store) {
        m_store->log(message);
    }
}

void ScreenInputRouter::clearTouches()
{
    for (int i = 0; i < kMaxTouches; ++i) {
        m_touches[i].active = false;
        m_touches[i].id = -1;
        m_touches[i].x = 0.0f;
        m_touches[i].y = 0.0f;
    }
    m_singleTouchPointerActive = false;
    m_ignoreSingleTouchUntilRelease = false;
    m_scrollActive = false;
    m_scrollLastX = 0.0f;
    m_scrollLastY = 0.0f;
}

bool ScreenInputRouter::eventPosition(screen_event_t screenEvent, float* x, float* y) const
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

int ScreenInputRouter::eventTouchId(screen_event_t screenEvent) const
{
    int touchId = 0;
    if (screen_get_event_property_iv(screenEvent, SCREEN_PROPERTY_TOUCH_ID,
                                     &touchId) != 0) {
        return 0;
    }
    return touchId;
}

float ScreenInputRouter::touchPointerY(float y) const
{
    return m_flipTouchY ? (m_surfaceHeight - y) : y;
}

int ScreenInputRouter::dpadButtons() const
{
    return SCREEN_DPAD_UP_GAME_BUTTON |
            SCREEN_DPAD_DOWN_GAME_BUTTON |
            SCREEN_DPAD_LEFT_GAME_BUTTON |
            SCREEN_DPAD_RIGHT_GAME_BUTTON;
}

int ScreenInputRouter::primaryButtons(int type, int buttons) const
{
    if (type == SCREEN_EVENT_POINTER) {
        return buttons & (SCREEN_LEFT_MOUSE_BUTTON | SCREEN_RIGHT_MOUSE_BUTTON);
    }

    return buttons & ~dpadButtons();
}

bool ScreenInputRouter::digitalDirectionDelta(int buttons, float* dx, float* dy) const
{
    float x = 0.0f;
    float y = 0.0f;

    if (!dx || !dy) {
        return false;
    }

    if (buttons & SCREEN_DPAD_LEFT_GAME_BUTTON) {
        x -= kDigitalTrackpadStep;
    }
    if (buttons & SCREEN_DPAD_RIGHT_GAME_BUTTON) {
        x += kDigitalTrackpadStep;
    }
    if (buttons & SCREEN_DPAD_UP_GAME_BUTTON) {
        y -= kDigitalTrackpadStep;
    }
    if (buttons & SCREEN_DPAD_DOWN_GAME_BUTTON) {
        y += kDigitalTrackpadStep;
    }

    *dx = x;
    *dy = y;
    return x != 0.0f || y != 0.0f;
}

ScreenInputRouter::TouchPoint* ScreenInputRouter::findTouch(int touchId)
{
    for (int i = 0; i < kMaxTouches; ++i) {
        if (m_touches[i].active && m_touches[i].id == touchId) {
            return &m_touches[i];
        }
    }
    return 0;
}

ScreenInputRouter::TouchPoint* ScreenInputRouter::upsertTouch(int touchId, float x, float y)
{
    TouchPoint* touch = findTouch(touchId);
    if (touch) {
        touch->x = x;
        touch->y = y;
        return touch;
    }

    for (int i = 0; i < kMaxTouches; ++i) {
        if (!m_touches[i].active) {
            m_touches[i].active = true;
            m_touches[i].id = touchId;
            m_touches[i].x = x;
            m_touches[i].y = y;
            return &m_touches[i];
        }
    }

    log(QString::fromLatin1("%1_touch_overflow id=%2 x=%3 y=%4")
        .arg(m_logPrefix)
        .arg(touchId)
        .arg(x, 0, 'f', 2)
        .arg(y, 0, 'f', 2));
    return 0;
}

void ScreenInputRouter::removeTouch(int touchId)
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

int ScreenInputRouter::activeTouchCount() const
{
    int count = 0;
    for (int i = 0; i < kMaxTouches; ++i) {
        if (m_touches[i].active) {
            ++count;
        }
    }
    return count;
}

bool ScreenInputRouter::touchCentroid(float* x, float* y) const
{
    int count = 0;
    float sumX = 0.0f;
    float sumY = 0.0f;

    if (!x || !y) {
        return false;
    }

    for (int i = 0; i < kMaxTouches; ++i) {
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

void ScreenInputRouter::beginScrollIfReady(int type)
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
    log(QString::fromLatin1("%1_touch_scroll_begin touches=%2 centroid=%3,%4")
        .arg(m_logPrefix)
        .arg(count)
        .arg(cx, 0, 'f', 2)
        .arg(cy, 0, 'f', 2));
}

void ScreenInputRouter::updateScroll(int type)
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

void ScreenInputRouter::endScrollIfNeeded(int type)
{
    const int count = activeTouchCount();
    if (!m_scrollActive || count >= 2) {
        return;
    }

    m_controller->screenScrollEnd(count, type);
    m_scrollActive = false;
    m_scrollLastX = 0.0f;
    m_scrollLastY = 0.0f;
    log(QString::fromLatin1("%1_touch_scroll_end touches=%2")
        .arg(m_logPrefix)
        .arg(count));
}

void ScreenInputRouter::handleTouchEvent(screen_event_t screenEvent, int type)
{
    float x = 0.0f;
    float y = 0.0f;
    if (!m_controller || !eventPosition(screenEvent, &x, &y)) {
        return;
    }

    const int touchId = eventTouchId(screenEvent);
    if (type == SCREEN_EVENT_MTOUCH_TOUCH) {
        upsertTouch(touchId, x, y);
        const int count = activeTouchCount();
        if (count >= 2) {
            beginScrollIfReady(type);
        } else if (count == 1 && !m_ignoreSingleTouchUntilRelease) {
            m_controller->pointerDown(x, touchPointerY(y),
                                      m_surfaceWidth, m_surfaceHeight);
            m_singleTouchPointerActive = true;
            log(QString::fromLatin1("%1_touch_pointer_down id=%2 pos=%3,%4")
                .arg(m_logPrefix)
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
            m_controller->pointerMove(x, touchPointerY(y),
                                      m_surfaceWidth, m_surfaceHeight);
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
            m_controller->pointerUp(x, touchPointerY(y),
                                    m_surfaceWidth, m_surfaceHeight);
            log(QString::fromLatin1("%1_touch_pointer_up id=%2 pos=%3,%4")
                .arg(m_logPrefix)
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

void ScreenInputRouter::handleRelativeEvent(screen_event_t screenEvent, int type)
{
    int buttons = m_lastButtons;
    int position[2] = { 0, 0 };
    int displacement[2] = { 0, 0 };
    bool havePosition = false;
    bool haveDisplacement = false;
    float dx = 0.0f;
    float dy = 0.0f;

    if (!m_controller) {
        return;
    }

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
            ((m_eventLogCounter++ % kRelativeEventLogModulo) == 0)) {
        log(QString::fromLatin1("%1_trackpad_event type=%2 dx=%3 dy=%4 buttons=0x%5 disp=%6 pos=%7")
            .arg(m_logPrefix)
            .arg(type)
            .arg(dx, 0, 'f', 2)
            .arg(dy, 0, 'f', 2)
            .arg(buttons, 0, 16)
            .arg(haveDisplacement ? QLatin1String("yes") : QLatin1String("no"))
            .arg(havePosition ? QLatin1String("yes") : QLatin1String("no")));
    }

    m_lastButtons = buttons;
}
