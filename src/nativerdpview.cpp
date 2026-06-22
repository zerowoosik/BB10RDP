#include "nativerdpview.hpp"
#include "bbutil.h"
#include "profilestore.hpp"
#include "rdpcontroller.hpp"

#include <bb/AbstractBpsEventHandler>
#include <QDateTime>
#include <QDebug>
#include <QtGlobal>

#include <bps/bps.h>
#include <bps/screen.h>
#include <cerrno>
#include <cstring>

namespace
{
    const int kNativeMaxTouches = 8;
    const float kNativeRdpWidth = 720.0f;
    const float kNativeRdpHeight = 720.0f;
    const float kNativeTrackpadDigitalStep = 8.0f;
    const float kModifierIndicatorSize = 36.0f;
    const float kModifierIndicatorGap = 6.0f;
    const float kModifierIndicatorMargin = 10.0f;
    const int kUiFontPointSize = 15;
    const int kUiFontDpi = 96;
    const int kPointerRenderMinIntervalMs = 8;

    struct NativeTouchPoint
    {
        bool active;
        int id;
        float x;
        float y;
    };
}

class NativeRdpInputBridge : public QObject, public bb::AbstractBpsEventHandler
{
public:
    explicit NativeRdpInputBridge(QObject* parent = 0)
        : QObject(parent),
          m_controller(0),
          m_store(0),
          m_enabled(false),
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
        subscribe(screen_get_domain());
    }

    void setTarget(RdpController* controller, ProfileStore* store)
    {
        m_controller = controller;
        m_store = store;
    }

    void setEnabled(bool enabled)
    {
        if (m_enabled == enabled) {
            return;
        }

        m_enabled = enabled;
        m_havePosition = false;
        m_lastButtons = 0;
        clearTouches();
        log(QString::fromLatin1("native_input_bridge_enabled=%1 target=%2")
            .arg(enabled ? QLatin1String("true") : QLatin1String("false"))
            .arg(m_controller ? QLatin1String("yes") : QLatin1String("no")));
    }

    virtual void event(bps_event_t* event)
    {
        if (!event || bps_event_get_domain(event) != screen_get_domain()) {
            return;
        }

        if (bps_event_get_code(event) == BPS_SCREEN_FAILURE) {
            log(QString::fromLatin1("native_input_screen_failure errno=%1")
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

        if (!m_enabled || !m_controller || !m_controller->active()) {
            return;
        }

        if ((m_eventLogCounter++ % 64) == 0) {
            log(QString::fromLatin1("native_input_event_seen type=%1 active=true")
                .arg(type));
        }

        if (type == SCREEN_EVENT_MTOUCH_TOUCH ||
                type == SCREEN_EVENT_MTOUCH_MOVE ||
                type == SCREEN_EVENT_MTOUCH_RELEASE) {
            handleTouchEvent(screenEvent, type);
            return;
        }

        if (type == SCREEN_EVENT_POINTER || type == SCREEN_EVENT_JOG ||
                type == SCREEN_EVENT_GAMEPAD || type == SCREEN_EVENT_JOYSTICK) {
            handleRelativeEvent(screenEvent, type);
        }
    }

private:
    void log(const QString& message) const
    {
        if (m_store) {
            m_store->log(message);
        }
    }

    void clearTouches()
    {
        for (int i = 0; i < kNativeMaxTouches; ++i) {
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

    int eventTouchId(screen_event_t screenEvent) const
    {
        int touchId = 0;
        if (screen_get_event_property_iv(screenEvent, SCREEN_PROPERTY_TOUCH_ID,
                                         &touchId) != 0) {
            return 0;
        }
        return touchId;
    }

    float pointerYFromScreen(float y) const
    {
        return kNativeRdpHeight - y;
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
            x -= kNativeTrackpadDigitalStep;
        }
        if (buttons & SCREEN_DPAD_RIGHT_GAME_BUTTON) {
            x += kNativeTrackpadDigitalStep;
        }
        if (buttons & SCREEN_DPAD_UP_GAME_BUTTON) {
            y -= kNativeTrackpadDigitalStep;
        }
        if (buttons & SCREEN_DPAD_DOWN_GAME_BUTTON) {
            y += kNativeTrackpadDigitalStep;
        }

        *dx = x;
        *dy = y;
        return x != 0.0f || y != 0.0f;
    }

    NativeTouchPoint* findTouch(int touchId)
    {
        for (int i = 0; i < kNativeMaxTouches; ++i) {
            if (m_touches[i].active && m_touches[i].id == touchId) {
                return &m_touches[i];
            }
        }
        return 0;
    }

    NativeTouchPoint* upsertTouch(int touchId, float x, float y)
    {
        NativeTouchPoint* touch = findTouch(touchId);
        if (touch) {
            touch->x = x;
            touch->y = y;
            return touch;
        }

        for (int i = 0; i < kNativeMaxTouches; ++i) {
            if (!m_touches[i].active) {
                m_touches[i].active = true;
                m_touches[i].id = touchId;
                m_touches[i].x = x;
                m_touches[i].y = y;
                return &m_touches[i];
            }
        }

        log(QString::fromLatin1("native_touch_overflow id=%1 x=%2 y=%3")
            .arg(touchId)
            .arg(x, 0, 'f', 2)
            .arg(y, 0, 'f', 2));
        return 0;
    }

    void removeTouch(int touchId)
    {
        NativeTouchPoint* touch = findTouch(touchId);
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
        for (int i = 0; i < kNativeMaxTouches; ++i) {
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

        for (int i = 0; i < kNativeMaxTouches; ++i) {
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
        log(QString::fromLatin1("native_touch_scroll_begin touches=%1 centroid=%2,%3")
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
        log(QString::fromLatin1("native_touch_scroll_end touches=%1").arg(count));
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
                m_controller->pointerDown(x, y, kNativeRdpWidth, kNativeRdpHeight);
                m_singleTouchPointerActive = true;
                log(QString::fromLatin1("native_touch_pointer_down id=%1 pos=%2,%3")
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
                m_controller->pointerMove(x, y, kNativeRdpWidth, kNativeRdpHeight);
            }
            return;
        }

        if (type == SCREEN_EVENT_MTOUCH_RELEASE) {
            const int countBeforeRelease = activeTouchCount();
            if (m_scrollActive && countBeforeRelease >= 2) {
                NativeTouchPoint* touch = findTouch(touchId);
                if (touch) {
                    touch->x = x;
                    touch->y = y;
                    updateScroll(type);
                }
            } else if (countBeforeRelease == 1 && m_singleTouchPointerActive &&
                       !m_ignoreSingleTouchUntilRelease) {
                m_controller->pointerUp(x, y, kNativeRdpWidth, kNativeRdpHeight);
                log(QString::fromLatin1("native_touch_pointer_up id=%1 pos=%2,%3")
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

    void handleRelativeEvent(screen_event_t screenEvent, int type)
    {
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

        if (dx != 0.0f || dy != 0.0f || wasPressed != isPressed) {
            log(QString::fromLatin1("native_trackpad_event type=%1 dx=%2 dy=%3 buttons=0x%4 disp=%5 pos=%6")
                .arg(type)
                .arg(dx, 0, 'f', 2)
                .arg(dy, 0, 'f', 2)
                .arg(buttons, 0, 16)
                .arg(haveDisplacement ? QLatin1String("yes") : QLatin1String("no"))
                .arg(havePosition ? QLatin1String("yes") : QLatin1String("no")));
        }

        m_lastButtons = buttons;
    }

    RdpController* m_controller;
    ProfileStore* m_store;
    bool m_enabled;
    bool m_havePosition;
    int m_lastX;
    int m_lastY;
    int m_lastButtons;
    NativeTouchPoint m_touches[kNativeMaxTouches];
    bool m_singleTouchPointerActive;
    bool m_ignoreSingleTouchUntilRelease;
    bool m_scrollActive;
    float m_scrollLastX;
    float m_scrollLastY;
    int m_eventLogCounter;
};

NativeRdpView::NativeRdpView(QObject* parent)
    : QObject(parent),
      m_screenContext(0),
      m_screenWindow(0),
      m_inputBridge(0),
      m_inputController(0),
      m_inputStore(0),
      m_inputBridgeEnabled(false),
      m_eventsRequested(false),
      m_eglDisplay(EGL_NO_DISPLAY),
      m_eglConfig(0),
      m_eglContext(EGL_NO_CONTEXT),
      m_eglSurface(EGL_NO_SURFACE),
      m_texture(0),
      m_textureProgram(0),
      m_texturePositionLoc(-1),
      m_textureCoordLoc(-1),
      m_textureSamplerLoc(-1),
      m_rectProgram(0),
      m_rectPositionLoc(-1),
      m_rectColorLoc(-1),
      m_frameWidth(0),
      m_frameHeight(0),
      m_textureWidth(0),
      m_textureHeight(0),
      m_uploadedGeneration(0),
      m_pendingGeneration(0),
      m_frameDirty(false),
      m_hasFrame(false),
      m_ready(false),
      m_lastRenderMs(0),
      m_pointerX(0),
      m_pointerY(0),
      m_pointerVisible(false),
      m_modifierShiftVisible(false),
      m_modifierSymVisible(false),
      m_modifierAltVisible(false),
      m_modifierIndicatorLast('\0'),
      m_modifierFont(0)
{
}

NativeRdpView::~NativeRdpView()
{
    destroyWindow();
}

void NativeRdpView::setInputTarget(RdpController* controller, ProfileStore* store)
{
    m_inputController = controller;
    m_inputStore = store;
    if (m_inputBridge) {
        m_inputBridge->setTarget(controller, store);
    }
}

void NativeRdpView::setInputBridgeEnabled(bool enabled)
{
    m_inputBridgeEnabled = enabled;
    if (!enabled && m_inputBridge) {
        m_inputBridge->setEnabled(false);
    }
}

bool NativeRdpView::fail(const QString& message)
{
    m_lastError = message;
    qWarning() << "NativeRdpView:" << message;
    return false;
}

bool NativeRdpView::failAndDestroy(const QString& message)
{
    fail(message);
    destroyWindow();
    m_lastError = message;
    return false;
}

QString NativeRdpView::lastError() const
{
    return m_lastError;
}

bool NativeRdpView::isReady() const
{
    return m_ready;
}

bool NativeRdpView::createWindow(const QString& windowGroup, const QString& windowId,
                                 int width, int height)
{
    destroyWindow();

    if (windowGroup.isEmpty() || windowId.isEmpty()) {
        return failAndDestroy(QString::fromLatin1("missing foreign window group/id"));
    }

    if (width <= 0) {
        width = 720;
    }
    if (height <= 0) {
        height = 720;
    }

    if (screen_create_context(&m_screenContext, SCREEN_APPLICATION_CONTEXT) != 0) {
        return failAndDestroy(QString::fromLatin1("screen_create_context failed errno=%1").arg(errno));
    }

    if (screen_create_window_type(&m_screenWindow, m_screenContext, SCREEN_CHILD_WINDOW) != 0) {
        return failAndDestroy(QString::fromLatin1("screen_create_window_type failed errno=%1").arg(errno));
    }

    const QByteArray groupBytes = windowGroup.toUtf8();
    if (screen_join_window_group(m_screenWindow, groupBytes.constData()) != 0) {
        return failAndDestroy(QString::fromLatin1("screen_join_window_group failed errno=%1").arg(errno));
    }

    const QByteArray idBytes = windowId.toUtf8();
    if (screen_set_window_property_cv(m_screenWindow, SCREEN_PROPERTY_ID_STRING,
                                      idBytes.size(), idBytes.constData()) != 0) {
        return failAndDestroy(QString::fromLatin1("set window id failed errno=%1").arg(errno));
    }

    const int format = SCREEN_FORMAT_RGBA8888;
    const int usage = SCREEN_USAGE_OPENGL_ES2;
    const int sensitivity = SCREEN_SENSITIVITY_NEVER;
    int size[2] = { width, height };
    int position[2] = { 0, 0 };
    int visible = 0;

    if (screen_set_window_property_iv(m_screenWindow, SCREEN_PROPERTY_FORMAT, &format) != 0) {
        return failAndDestroy(QString::fromLatin1("set window format failed errno=%1").arg(errno));
    }
    if (screen_set_window_property_iv(m_screenWindow, SCREEN_PROPERTY_USAGE, &usage) != 0) {
        return failAndDestroy(QString::fromLatin1("set window usage failed errno=%1").arg(errno));
    }
    if (screen_set_window_property_iv(m_screenWindow, SCREEN_PROPERTY_SENSITIVITY,
                                      &sensitivity) != 0) {
        return failAndDestroy(QString::fromLatin1("set window sensitivity failed errno=%1").arg(errno));
    }
    if (screen_set_window_property_iv(m_screenWindow, SCREEN_PROPERTY_BUFFER_SIZE, size) != 0) {
        return failAndDestroy(QString::fromLatin1("set buffer size failed errno=%1").arg(errno));
    }
    if (screen_set_window_property_iv(m_screenWindow, SCREEN_PROPERTY_SOURCE_SIZE, size) != 0) {
        return failAndDestroy(QString::fromLatin1("set source size failed errno=%1").arg(errno));
    }
    if (screen_set_window_property_iv(m_screenWindow, SCREEN_PROPERTY_SIZE, size) != 0) {
        return failAndDestroy(QString::fromLatin1("set window size failed errno=%1").arg(errno));
    }
    if (screen_set_window_property_iv(m_screenWindow, SCREEN_PROPERTY_POSITION, position) != 0) {
        return failAndDestroy(QString::fromLatin1("set window position failed errno=%1").arg(errno));
    }
    if (screen_set_window_property_iv(m_screenWindow, SCREEN_PROPERTY_VISIBLE, &visible) != 0) {
        return failAndDestroy(QString::fromLatin1("set initial visibility failed errno=%1").arg(errno));
    }

    if (screen_create_window_buffers(m_screenWindow, 2) != 0) {
        return failAndDestroy(QString::fromLatin1("screen_create_window_buffers failed errno=%1").arg(errno));
    }

    if (m_inputBridgeEnabled) {
        if (screen_request_events(m_screenContext) != BPS_SUCCESS) {
            return failAndDestroy(QString::fromLatin1("screen_request_events(native) failed errno=%1").arg(errno));
        }
        m_eventsRequested = true;
        if (!m_inputBridge) {
            m_inputBridge = new NativeRdpInputBridge(this);
        }
        m_inputBridge->setTarget(m_inputController, m_inputStore);
        m_inputBridge->setEnabled(true);
    }

    if (!initializeEgl(width, height)) {
        const QString error = m_lastError;
        destroyWindow();
        m_lastError = error;
        return false;
    }

    m_ready = true;
    render();
    return true;
}

void NativeRdpView::destroyWindow()
{
    if (m_eglDisplay != EGL_NO_DISPLAY) {
        if (m_eglContext != EGL_NO_CONTEXT && m_eglSurface != EGL_NO_SURFACE) {
            eglMakeCurrent(m_eglDisplay, m_eglSurface, m_eglSurface, m_eglContext);
        }
        if (m_texture) {
            glDeleteTextures(1, &m_texture);
            m_texture = 0;
        }
        if (m_modifierFont) {
            bbutil_destroy_font(m_modifierFont);
            m_modifierFont = 0;
        }
        if (m_textureProgram) {
            glDeleteProgram(m_textureProgram);
            m_textureProgram = 0;
        }
        if (m_rectProgram) {
            glDeleteProgram(m_rectProgram);
            m_rectProgram = 0;
        }
        bbutil_use_existing_egl(EGL_NO_DISPLAY, EGL_NO_SURFACE);
        eglMakeCurrent(m_eglDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (m_eglSurface != EGL_NO_SURFACE) {
            eglDestroySurface(m_eglDisplay, m_eglSurface);
            m_eglSurface = EGL_NO_SURFACE;
        }
        if (m_eglContext != EGL_NO_CONTEXT) {
            eglDestroyContext(m_eglDisplay, m_eglContext);
            m_eglContext = EGL_NO_CONTEXT;
        }
        eglTerminate(m_eglDisplay);
        m_eglDisplay = EGL_NO_DISPLAY;
    }

    if (m_eventsRequested && m_screenContext) {
        if (m_inputBridge) {
            m_inputBridge->setEnabled(false);
        }
        screen_stop_events(m_screenContext);
        m_eventsRequested = false;
    }

    if (m_screenWindow) {
        screen_destroy_window(m_screenWindow);
        m_screenWindow = 0;
    }
    if (m_screenContext) {
        screen_destroy_context(m_screenContext);
        m_screenContext = 0;
    }

    m_ready = false;
    m_hasFrame = false;
    m_frameDirty = false;
    m_frameWidth = 0;
    m_frameHeight = 0;
    m_textureWidth = 0;
    m_textureHeight = 0;
    m_uploadedGeneration = 0;
    m_pendingGeneration = 0;
    m_framePixels.clear();
    m_lastRenderMs = 0;
}

bool NativeRdpView::initializeEgl(int width, int height)
{
    Q_UNUSED(width);
    Q_UNUSED(height);

    const EGLint configAttrs[] = {
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_NONE
    };
    const EGLint contextAttrs[] = {
        EGL_CONTEXT_CLIENT_VERSION, 2,
        EGL_NONE
    };
    EGLint numConfigs = 0;

    m_eglDisplay = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (m_eglDisplay == EGL_NO_DISPLAY) {
        return fail(QString::fromLatin1("eglGetDisplay failed"));
    }
    if (eglInitialize(m_eglDisplay, 0, 0) != EGL_TRUE) {
        return fail(QString::fromLatin1("eglInitialize failed error=0x%1")
                    .arg(static_cast<unsigned int>(eglGetError()), 0, 16));
    }
    if (eglBindAPI(EGL_OPENGL_ES_API) != EGL_TRUE) {
        return fail(QString::fromLatin1("eglBindAPI failed error=0x%1")
                    .arg(static_cast<unsigned int>(eglGetError()), 0, 16));
    }
    if (eglChooseConfig(m_eglDisplay, configAttrs, &m_eglConfig, 1, &numConfigs) != EGL_TRUE ||
            numConfigs <= 0) {
        return fail(QString::fromLatin1("eglChooseConfig failed error=0x%1")
                    .arg(static_cast<unsigned int>(eglGetError()), 0, 16));
    }

    m_eglContext = eglCreateContext(m_eglDisplay, m_eglConfig,
                                    EGL_NO_CONTEXT, contextAttrs);
    if (m_eglContext == EGL_NO_CONTEXT) {
        return fail(QString::fromLatin1("eglCreateContext failed error=0x%1")
                    .arg(static_cast<unsigned int>(eglGetError()), 0, 16));
    }

    m_eglSurface = eglCreateWindowSurface(m_eglDisplay, m_eglConfig,
                                          m_screenWindow, 0);
    if (m_eglSurface == EGL_NO_SURFACE) {
        return fail(QString::fromLatin1("eglCreateWindowSurface failed error=0x%1")
                    .arg(static_cast<unsigned int>(eglGetError()), 0, 16));
    }
    if (eglMakeCurrent(m_eglDisplay, m_eglSurface, m_eglSurface,
                       m_eglContext) != EGL_TRUE) {
        return fail(QString::fromLatin1("eglMakeCurrent failed error=0x%1")
                    .arg(static_cast<unsigned int>(eglGetError()), 0, 16));
    }
    eglSwapInterval(m_eglDisplay, 0);

    return initializeGlResources();
}

GLuint NativeRdpView::compileShader(GLenum type, const char* source)
{
    GLuint shader = glCreateShader(type);
    GLint status = GL_FALSE;
    if (!shader) {
        return 0;
    }

    glShaderSource(shader, 1, &source, 0);
    glCompileShader(shader);
    glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
    if (status == GL_FALSE) {
        GLchar log[512];
        glGetShaderInfoLog(shader, sizeof(log), 0, log);
        fail(QString::fromLatin1("shader compile failed: %1").arg(QString::fromLatin1(log)));
        glDeleteShader(shader);
        return 0;
    }

    return shader;
}

GLuint NativeRdpView::createProgram(const char* vertexSource, const char* fragmentSource)
{
    GLuint vertexShader = compileShader(GL_VERTEX_SHADER, vertexSource);
    GLuint fragmentShader = compileShader(GL_FRAGMENT_SHADER, fragmentSource);
    GLuint program = 0;
    GLint status = GL_FALSE;

    if (!vertexShader || !fragmentShader) {
        if (vertexShader) {
            glDeleteShader(vertexShader);
        }
        if (fragmentShader) {
            glDeleteShader(fragmentShader);
        }
        return 0;
    }

    program = glCreateProgram();
    if (!program) {
        glDeleteShader(vertexShader);
        glDeleteShader(fragmentShader);
        return 0;
    }

    glAttachShader(program, vertexShader);
    glAttachShader(program, fragmentShader);
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &status);
    glDeleteShader(vertexShader);
    glDeleteShader(fragmentShader);

    if (status == GL_FALSE) {
        GLchar log[512];
        glGetProgramInfoLog(program, sizeof(log), 0, log);
        fail(QString::fromLatin1("program link failed: %1").arg(QString::fromLatin1(log)));
        glDeleteProgram(program);
        return 0;
    }

    return program;
}

bool NativeRdpView::initializeGlResources()
{
    const char* textureVertex =
            "attribute vec2 a_position;"
            "attribute vec2 a_texcoord;"
            "varying vec2 v_texcoord;"
            "void main() {"
            "  gl_Position = vec4(a_position, 0.0, 1.0);"
            "  v_texcoord = a_texcoord;"
            "}";
    const char* textureFragment =
            "precision mediump float;"
            "varying vec2 v_texcoord;"
            "uniform sampler2D u_texture;"
            "void main() {"
            "  gl_FragColor = texture2D(u_texture, v_texcoord);"
            "}";
    const char* rectVertex =
            "attribute vec2 a_position;"
            "void main() {"
            "  gl_Position = vec4(a_position, 0.0, 1.0);"
            "}";
    const char* rectFragment =
            "precision mediump float;"
            "uniform vec4 u_color;"
            "void main() {"
            "  gl_FragColor = u_color;"
            "}";

    m_textureProgram = createProgram(textureVertex, textureFragment);
    if (!m_textureProgram) {
        return false;
    }
    m_texturePositionLoc = glGetAttribLocation(m_textureProgram, "a_position");
    m_textureCoordLoc = glGetAttribLocation(m_textureProgram, "a_texcoord");
    m_textureSamplerLoc = glGetUniformLocation(m_textureProgram, "u_texture");

    m_rectProgram = createProgram(rectVertex, rectFragment);
    if (!m_rectProgram) {
        return false;
    }
    m_rectPositionLoc = glGetAttribLocation(m_rectProgram, "a_position");
    m_rectColorLoc = glGetUniformLocation(m_rectProgram, "u_color");

    glGenTextures(1, &m_texture);
    if (!m_texture) {
        return fail(QString::fromLatin1("glGenTextures failed"));
    }
    glBindTexture(GL_TEXTURE_2D, m_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    bbutil_use_existing_egl(m_eglDisplay, m_eglSurface);
    ensureModifierFont();
    return true;
}

bool NativeRdpView::updateFrame(const unsigned char* pixels, int width, int height,
                                int stride, unsigned int generation)
{
    if (!m_ready || !pixels || width <= 0 || height <= 0 || stride < width * 4) {
        return false;
    }

    const int rowBytes = width * 4;
    const int needed = rowBytes * height;
    if (m_framePixels.size() != needed) {
        m_framePixels.resize(needed);
    }

    unsigned char* target = reinterpret_cast<unsigned char*>(m_framePixels.data());
    for (int row = 0; row < height; ++row) {
        std::memcpy(target + (row * rowBytes),
                    pixels + (row * stride), rowBytes);
    }

    m_frameWidth = width;
    m_frameHeight = height;
    m_pendingGeneration = generation;
    m_frameDirty = true;
    m_hasFrame = true;
    return render();
}

void NativeRdpView::clearFrame()
{
    m_hasFrame = false;
    m_frameDirty = false;
    m_frameWidth = 0;
    m_frameHeight = 0;
    m_uploadedGeneration = 0;
    m_pendingGeneration = 0;
    render();
}

void NativeRdpView::setPointer(int x, int y, bool visible)
{
    const bool changed =
            m_pointerX != x || m_pointerY != y || m_pointerVisible != visible;
    const bool visibilityChanged = m_pointerVisible != visible;

    if (!changed) {
        return;
    }

    m_pointerX = x;
    m_pointerY = y;
    m_pointerVisible = visible;
    if (m_ready) {
        const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
        if (visibilityChanged || m_lastRenderMs == 0 ||
                (nowMs - m_lastRenderMs) >= kPointerRenderMinIntervalMs) {
            render();
        }
    }
}

void NativeRdpView::setModifiers(bool shift, bool sym, bool alt, char lastIndicator)
{
    if (m_modifierShiftVisible == shift &&
            m_modifierSymVisible == sym &&
            m_modifierAltVisible == alt &&
            m_modifierIndicatorLast == lastIndicator) {
        return;
    }

    m_modifierShiftVisible = shift;
    m_modifierSymVisible = sym;
    m_modifierAltVisible = alt;
    m_modifierIndicatorLast = lastIndicator;
    if (m_ready) {
        render();
    }
}

bool NativeRdpView::uploadFrameIfNeeded()
{
    if (!m_hasFrame || !m_frameDirty || m_framePixels.isEmpty()) {
        return m_hasFrame;
    }

    if (eglMakeCurrent(m_eglDisplay, m_eglSurface, m_eglSurface,
                       m_eglContext) != EGL_TRUE) {
        return fail(QString::fromLatin1("eglMakeCurrent(upload) failed error=0x%1")
                    .arg(static_cast<unsigned int>(eglGetError()), 0, 16));
    }

    glBindTexture(GL_TEXTURE_2D, m_texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    const unsigned char* data =
            reinterpret_cast<const unsigned char*>(m_framePixels.constData());
    if (m_textureWidth != m_frameWidth || m_textureHeight != m_frameHeight) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, m_frameWidth, m_frameHeight, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, data);
        m_textureWidth = m_frameWidth;
        m_textureHeight = m_frameHeight;
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, m_frameWidth, m_frameHeight,
                        GL_RGBA, GL_UNSIGNED_BYTE, data);
    }

    const GLenum error = glGetError();
    if (error != GL_NO_ERROR) {
        m_ready = false;
        m_hasFrame = false;
        return fail(QString::fromLatin1("OpenGL frame upload failed error=0x%1")
                    .arg(static_cast<unsigned int>(error), 0, 16));
    }

    m_uploadedGeneration = m_pendingGeneration;
    m_frameDirty = false;
    return true;
}

void NativeRdpView::querySurfaceSize(int* width, int* height) const
{
    EGLint eglWidth = 0;
    EGLint eglHeight = 0;
    eglQuerySurface(m_eglDisplay, m_eglSurface, EGL_WIDTH, &eglWidth);
    eglQuerySurface(m_eglDisplay, m_eglSurface, EGL_HEIGHT, &eglHeight);
    if (eglWidth <= 0 || eglHeight <= 0) {
        int screenSize[2] = { 0, 0 };
        if (m_screenWindow &&
                screen_get_window_property_iv(m_screenWindow, SCREEN_PROPERTY_SIZE,
                                              screenSize) == 0) {
            eglWidth = screenSize[0];
            eglHeight = screenSize[1];
        }
    }
    if (eglWidth <= 0) {
        eglWidth = 720;
    }
    if (eglHeight <= 0) {
        eglHeight = 720;
    }
    if (width) {
        *width = eglWidth;
    }
    if (height) {
        *height = eglHeight;
    }
}

NativeRdpView::Rect NativeRdpView::calculateViewport(int surfaceWidth,
                                                     int surfaceHeight) const
{
    Rect viewport;
    viewport.x = 0.0f;
    viewport.y = 0.0f;
    viewport.w = static_cast<float>(surfaceWidth);
    viewport.h = static_cast<float>(surfaceHeight);

    if (m_frameWidth <= 0 || m_frameHeight <= 0 ||
            surfaceWidth <= 0 || surfaceHeight <= 0) {
        return viewport;
    }

    const float surfaceAspect = static_cast<float>(surfaceWidth) /
            static_cast<float>(surfaceHeight);
    const float frameAspect = static_cast<float>(m_frameWidth) /
            static_cast<float>(m_frameHeight);

    if (frameAspect > surfaceAspect) {
        viewport.w = static_cast<float>(surfaceWidth);
        viewport.h = viewport.w / frameAspect;
        viewport.x = 0.0f;
        viewport.y = (static_cast<float>(surfaceHeight) - viewport.h) * 0.5f;
    } else {
        viewport.h = static_cast<float>(surfaceHeight);
        viewport.w = viewport.h * frameAspect;
        viewport.x = (static_cast<float>(surfaceWidth) - viewport.w) * 0.5f;
        viewport.y = 0.0f;
    }

    return viewport;
}

void NativeRdpView::toNdc(float x, float y, int surfaceWidth, int surfaceHeight,
                          GLfloat* outX, GLfloat* outY) const
{
    *outX = (2.0f * x / static_cast<float>(surfaceWidth)) - 1.0f;
    *outY = 1.0f - (2.0f * y / static_cast<float>(surfaceHeight));
}

void NativeRdpView::drawTexture(const Rect& viewport, int surfaceWidth,
                                int surfaceHeight)
{
    GLfloat verts[8];
    const GLfloat tex[8] = {
        0.0f, 1.0f,
        1.0f, 1.0f,
        0.0f, 0.0f,
        1.0f, 0.0f
    };

    toNdc(viewport.x, viewport.y + viewport.h, surfaceWidth, surfaceHeight,
          &verts[0], &verts[1]);
    toNdc(viewport.x + viewport.w, viewport.y + viewport.h, surfaceWidth, surfaceHeight,
          &verts[2], &verts[3]);
    toNdc(viewport.x, viewport.y, surfaceWidth, surfaceHeight,
          &verts[4], &verts[5]);
    toNdc(viewport.x + viewport.w, viewport.y, surfaceWidth, surfaceHeight,
          &verts[6], &verts[7]);

    glUseProgram(m_textureProgram);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_texture);
    glUniform1i(m_textureSamplerLoc, 0);
    glEnableVertexAttribArray(m_texturePositionLoc);
    glVertexAttribPointer(m_texturePositionLoc, 2, GL_FLOAT, GL_FALSE, 0, verts);
    glEnableVertexAttribArray(m_textureCoordLoc);
    glVertexAttribPointer(m_textureCoordLoc, 2, GL_FLOAT, GL_FALSE, 0, tex);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray(m_textureCoordLoc);
    glDisableVertexAttribArray(m_texturePositionLoc);
}

void NativeRdpView::drawRect(const Rect& rect, float r, float g, float b, float a,
                             int surfaceWidth, int surfaceHeight)
{
    GLfloat verts[8];
    toNdc(rect.x, rect.y + rect.h, surfaceWidth, surfaceHeight, &verts[0], &verts[1]);
    toNdc(rect.x + rect.w, rect.y + rect.h, surfaceWidth, surfaceHeight, &verts[2], &verts[3]);
    toNdc(rect.x, rect.y, surfaceWidth, surfaceHeight, &verts[4], &verts[5]);
    toNdc(rect.x + rect.w, rect.y, surfaceWidth, surfaceHeight, &verts[6], &verts[7]);

    glUseProgram(m_rectProgram);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glUniform4f(m_rectColorLoc, r, g, b, a);
    glEnableVertexAttribArray(m_rectPositionLoc);
    glVertexAttribPointer(m_rectPositionLoc, 2, GL_FLOAT, GL_FALSE, 0, verts);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray(m_rectPositionLoc);
}

void NativeRdpView::drawPointer(const Rect& viewport, int surfaceWidth,
                                int surfaceHeight)
{
    if (!m_pointerVisible || m_frameWidth <= 0 || m_frameHeight <= 0) {
        return;
    }

    const float px = viewport.x +
            (static_cast<float>(m_pointerX) / static_cast<float>(qMax(1, m_frameWidth - 1))) *
            viewport.w;
    const float py = viewport.y +
            (static_cast<float>(m_pointerY) / static_cast<float>(qMax(1, m_frameHeight - 1))) *
            viewport.h;
    const float outer = 23.0f;
    const float inner = 17.0f;
    Rect rect;

    rect.x = px - (outer * 0.5f);
    rect.y = py - 2.0f;
    rect.w = outer;
    rect.h = 4.0f;
    drawRect(rect, 0.0f, 0.0f, 0.0f, 0.86f, surfaceWidth, surfaceHeight);

    rect.x = px - 2.0f;
    rect.y = py - (outer * 0.5f);
    rect.w = 4.0f;
    rect.h = outer;
    drawRect(rect, 0.0f, 0.0f, 0.0f, 0.86f, surfaceWidth, surfaceHeight);

    rect.x = px - (inner * 0.5f);
    rect.y = py - 1.0f;
    rect.w = inner;
    rect.h = 2.0f;
    drawRect(rect, 1.0f, 1.0f, 1.0f, 0.96f, surfaceWidth, surfaceHeight);

    rect.x = px - 1.0f;
    rect.y = py - (inner * 0.5f);
    rect.w = 2.0f;
    rect.h = inner;
    drawRect(rect, 1.0f, 1.0f, 1.0f, 0.96f, surfaceWidth, surfaceHeight);
}

bool NativeRdpView::ensureModifierFont()
{
    if (m_modifierFont) {
        return true;
    }
    if (m_eglDisplay == EGL_NO_DISPLAY || m_eglSurface == EGL_NO_SURFACE) {
        return false;
    }

    bbutil_use_existing_egl(m_eglDisplay, m_eglSurface);
    m_modifierFont = bbutil_load_font(BBUTIL_DEFAULT_FONT, kUiFontPointSize,
                                      kUiFontDpi);
    if (!m_modifierFont) {
        qWarning() << "FreeDRPBB10 modifier font load failed";
        return false;
    }
    return true;
}

void NativeRdpView::drawModifierIndicatorText(const Rect& box, const char* text,
                                              int surfaceWidth,
                                              int surfaceHeight)
{
    const float pad = 4.0f;
    const float boxBottom = static_cast<float>(surfaceHeight) - box.y - box.h;
    float textWidth = 0.0f;
    float textHeight = 0.0f;
    float x;
    float y;

    Q_UNUSED(surfaceWidth);

    if (!ensureModifierFont()) {
        return;
    }

    bbutil_measure_text(m_modifierFont, text, &textWidth, &textHeight);

    x = box.x + ((box.w - textWidth) * 0.5f);
    y = boxBottom + ((box.h - textHeight) * 0.5f);

    if (textWidth > 0.0f && textWidth <= box.w - (2.0f * pad)) {
        x = qMax(box.x + pad, qMin(x, box.x + box.w - pad - textWidth));
    }
    if (textHeight > 0.0f && textHeight <= box.h - (2.0f * pad)) {
        y = qMax(boxBottom + pad,
                 qMin(y, boxBottom + box.h - pad - textHeight));
    }

    bbutil_use_existing_egl(m_eglDisplay, m_eglSurface);
    bbutil_render_text(m_modifierFont, text, x, y, 1.0f, 1.0f, 1.0f, 1.0f);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

void NativeRdpView::drawShiftIndicatorArrow(const Rect& box,
                                            int surfaceWidth,
                                            int surfaceHeight)
{
    static const unsigned char pixels[5][5] = {
        { 0, 0, 1, 0, 0 },
        { 0, 0, 1, 0, 0 },
        { 1, 0, 1, 0, 1 },
        { 0, 1, 1, 1, 0 },
        { 0, 0, 1, 0, 0 }
    };
    const float glyph = 20.0f;
    const float cell = glyph / 5.0f;
    const float gap = 0.6f;
    const float boxBottom = static_cast<float>(surfaceHeight) - box.y - box.h;
    const float x0 = box.x + ((box.w - glyph) * 0.5f);
    const float y0 = boxBottom + ((box.h - glyph) * 0.5f);

    for (int row = 0; row < 5; ++row) {
        for (int col = 0; col < 5; ++col) {
            if (!pixels[row][col]) {
                continue;
            }

            const float rectHeight = cell - (2.0f * gap);
            const float yBottom = y0 + (static_cast<float>(row) * cell) + gap;
            Rect rect;
            rect.x = x0 + (static_cast<float>(col) * cell) + gap;
            rect.y = static_cast<float>(surfaceHeight) - yBottom - rectHeight;
            rect.w = cell - (2.0f * gap);
            rect.h = rectHeight;
            drawRect(rect, 1.0f, 1.0f, 1.0f, 1.0f, surfaceWidth, surfaceHeight);
        }
    }
}

void NativeRdpView::drawModifierIndicator(const Rect& box, char label,
                                          int surfaceWidth, int surfaceHeight)
{
    drawRect(box, 0.0f, 0.0f, 0.0f, 0.82f, surfaceWidth, surfaceHeight);

    if (label == '^') {
        drawShiftIndicatorArrow(box, surfaceWidth, surfaceHeight);
    } else {
        char text[2] = { label, '\0' };
        drawModifierIndicatorText(box, text, surfaceWidth, surfaceHeight);
    }
}

void NativeRdpView::drawModifierOverlay(int surfaceWidth, int surfaceHeight)
{
    if (!m_modifierShiftVisible && !m_modifierAltVisible &&
            !m_modifierSymVisible) {
        return;
    }

    Rect cursor;
    char label = '\0';
    cursor.x = static_cast<float>(surfaceWidth) - kModifierIndicatorMargin -
            kModifierIndicatorSize;
    cursor.y = kModifierIndicatorMargin;
    cursor.w = kModifierIndicatorSize;
    cursor.h = kModifierIndicatorSize;

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    if (m_modifierIndicatorLast == '^' && m_modifierShiftVisible) {
        label = '^';
    } else if (m_modifierSymVisible && m_modifierAltVisible) {
        Rect symBox = cursor;
        symBox.x -= kModifierIndicatorSize + kModifierIndicatorGap;
        drawModifierIndicator(symBox, 'S', surfaceWidth, surfaceHeight);
        drawModifierIndicator(cursor, 'A', surfaceWidth, surfaceHeight);
        glDisable(GL_BLEND);
        return;
    } else if (m_modifierIndicatorLast == 'A' && m_modifierAltVisible) {
        label = 'A';
    } else if (m_modifierIndicatorLast == 'S' && m_modifierSymVisible) {
        label = 'S';
    } else if (m_modifierShiftVisible) {
        label = '^';
    } else if (m_modifierAltVisible) {
        label = 'A';
    } else if (m_modifierSymVisible) {
        label = 'S';
    }

    if (label) {
        drawModifierIndicator(cursor, label, surfaceWidth, surfaceHeight);
    }

    glDisable(GL_BLEND);
}

bool NativeRdpView::render()
{
    if (!m_ready && m_eglDisplay == EGL_NO_DISPLAY) {
        return false;
    }
    if (m_eglDisplay == EGL_NO_DISPLAY || m_eglSurface == EGL_NO_SURFACE ||
            m_eglContext == EGL_NO_CONTEXT) {
        return false;
    }
    if (eglMakeCurrent(m_eglDisplay, m_eglSurface, m_eglSurface,
                       m_eglContext) != EGL_TRUE) {
        m_ready = false;
        fail(QString::fromLatin1("eglMakeCurrent(render) failed error=0x%1")
             .arg(static_cast<unsigned int>(eglGetError()), 0, 16));
        return false;
    }

    const bool hasFrame = uploadFrameIfNeeded();
    if (!m_ready) {
        return false;
    }
    int surfaceWidth = 720;
    int surfaceHeight = 720;
    querySurfaceSize(&surfaceWidth, &surfaceHeight);
    glViewport(0, 0, surfaceWidth, surfaceHeight);
    glClear(GL_COLOR_BUFFER_BIT);

    if (hasFrame) {
        const Rect viewport = calculateViewport(surfaceWidth, surfaceHeight);
        drawTexture(viewport, surfaceWidth, surfaceHeight);
        drawPointer(viewport, surfaceWidth, surfaceHeight);
        drawModifierOverlay(surfaceWidth, surfaceHeight);
    }

    if (eglSwapBuffers(m_eglDisplay, m_eglSurface) != EGL_TRUE) {
        m_ready = false;
        fail(QString::fromLatin1("eglSwapBuffers failed error=0x%1")
             .arg(static_cast<unsigned int>(eglGetError()), 0, 16));
        return false;
    }
    m_lastRenderMs = QDateTime::currentMSecsSinceEpoch();
    return true;
}
