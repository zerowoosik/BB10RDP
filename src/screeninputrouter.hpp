#ifndef SCREENINPUTROUTER_HPP_
#define SCREENINPUTROUTER_HPP_

#include <QString>

#include <screen/screen.h>

class ProfileStore;
class RdpController;

// Translates raw QNX screen touch/trackpad events into RdpController pointer,
// scroll, and button calls. Shared by the Cascades-side screen bridge
// (applicationui.cpp) and the native RDP window input bridge
// (nativerdpview.cpp), which previously carried duplicate copies of this
// logic. Callers stay responsible for BPS subscription and for gating events
// on their own enable/active conditions.
class ScreenInputRouter
{
public:
    ScreenInputRouter(const char* logPrefix, bool flipTouchY,
                      float surfaceWidth, float surfaceHeight);

    void setTarget(RdpController* controller, ProfileStore* store);
    void reset();

    void handleTouchEvent(screen_event_t screenEvent, int type);
    void handleRelativeEvent(screen_event_t screenEvent, int type);

private:
    struct TouchPoint
    {
        bool active;
        int id;
        float x;
        float y;
    };

    enum { kMaxTouches = 8 };

    void log(const QString& message) const;
    void clearTouches();
    bool eventPosition(screen_event_t screenEvent, float* x, float* y) const;
    int eventTouchId(screen_event_t screenEvent) const;
    float touchPointerY(float y) const;
    int dpadButtons() const;
    int primaryButtons(int type, int buttons) const;
    bool digitalDirectionDelta(int buttons, float* dx, float* dy) const;
    TouchPoint* findTouch(int touchId);
    TouchPoint* upsertTouch(int touchId, float x, float y);
    void removeTouch(int touchId);
    int activeTouchCount() const;
    bool touchCentroid(float* x, float* y) const;
    void beginScrollIfReady(int type);
    void updateScroll(int type);
    void endScrollIfNeeded(int type);

    QString m_logPrefix;
    bool m_flipTouchY;
    float m_surfaceWidth;
    float m_surfaceHeight;
    RdpController* m_controller;
    ProfileStore* m_store;
    bool m_havePosition;
    int m_lastX;
    int m_lastY;
    int m_lastButtons;
    TouchPoint m_touches[kMaxTouches];
    bool m_singleTouchPointerActive;
    bool m_ignoreSingleTouchUntilRelease;
    bool m_scrollActive;
    float m_scrollLastX;
    float m_scrollLastY;
    int m_eventLogCounter;
};

#endif
