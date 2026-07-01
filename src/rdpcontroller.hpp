#ifndef RDPCONTROLLER_HPP_
#define RDPCONTROLLER_HPP_

#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariant>
#include <QtGlobal>

#include "rdp_client.h"

namespace bb
{
    namespace cascades
    {
        class KeyEvent;
        class TrackpadEvent;
    }
}

class NativeRdpView;

class RdpController : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariant frameImage READ frameImage NOTIFY frameImageChanged)
    Q_PROPERTY(bool nativeViewReady READ nativeViewReady NOTIFY nativeViewReadyChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(bool active READ active NOTIFY activeChanged)
    Q_PROPERTY(bool viewOpen READ viewOpen NOTIFY viewOpenChanged)
    Q_PROPERTY(bool hasFrame READ hasFrame NOTIFY frameImageChanged)
    Q_PROPERTY(int frameWidth READ frameWidth NOTIFY frameImageChanged)
    Q_PROPERTY(int frameHeight READ frameHeight NOTIFY frameImageChanged)
    Q_PROPERTY(float pointerNormX READ pointerNormX NOTIFY pointerChanged)
    Q_PROPERTY(float pointerNormY READ pointerNormY NOTIFY pointerChanged)
    Q_PROPERTY(bool pointerVisible READ pointerVisible NOTIFY pointerChanged)
    Q_PROPERTY(bool modifierShiftActive READ modifierShiftActive NOTIFY modifierStateChanged)
    Q_PROPERTY(bool modifierAltActive READ modifierAltActive NOTIFY modifierStateChanged)
    Q_PROPERTY(bool modifierSymActive READ modifierSymActive NOTIFY modifierStateChanged)
    Q_PROPERTY(bool backPromptVisible READ backPromptVisible NOTIFY backPromptChanged)
    Q_PROPERTY(QString backPrompt READ backPrompt NOTIFY backPromptChanged)

public:
    explicit RdpController(QObject* parent = 0);
    virtual ~RdpController();

    QVariant frameImage() const;
    bool nativeViewReady() const;
    QString status() const;
    bool active() const;
    bool viewOpen() const;
    bool hasFrame() const;
    int frameWidth() const;
    int frameHeight() const;
    float pointerNormX() const;
    float pointerNormY() const;
    bool pointerVisible() const;
    bool modifierShiftActive() const;
    bool modifierAltActive() const;
    bool modifierSymActive() const;
    bool backPromptVisible() const;
    QString backPrompt() const;

    Q_INVOKABLE bool connectToProfile(const QVariant& profile);
    Q_INVOKABLE void disconnectSession();
    Q_INVOKABLE void setViewOpen(bool viewOpen);
    Q_INVOKABLE bool requestBack();
    Q_INVOKABLE void qmlPointerDown(float localX, float localY, float viewWidth, float viewHeight);
    Q_INVOKABLE void qmlPointerMove(float localX, float localY, float viewWidth, float viewHeight);
    Q_INVOKABLE void qmlPointerUp(float localX, float localY, float viewWidth, float viewHeight);
    Q_INVOKABLE void qmlPointerCancel();
    Q_INVOKABLE void qmlScrollBegin(float x, float y);
    Q_INVOKABLE void qmlScrollMove(float deltaX, float deltaY);
    Q_INVOKABLE void qmlScrollEnd();
    Q_INVOKABLE void pointerDown(float localX, float localY, float viewWidth, float viewHeight);
    Q_INVOKABLE void pointerMove(float localX, float localY, float viewWidth, float viewHeight);
    Q_INVOKABLE void pointerUp(float localX, float localY, float viewWidth, float viewHeight);
    Q_INVOKABLE void pointerCancel();
    Q_INVOKABLE void trackpadMove(float deltaX, float deltaY);
    Q_INVOKABLE void trackpadPress();
    Q_INVOKABLE void trackpadRelease();
    void screenTrackpadMove(float deltaX, float deltaY, int eventType);
    void screenTrackpadButton(bool pressed, int buttons, int eventType);
    Q_INVOKABLE void screenScrollBegin(int activeTouches, float x, float y, int eventType);
    Q_INVOKABLE void screenScrollMove(float deltaX, float deltaY, int activeTouches, int eventType);
    Q_INVOKABLE void screenScrollEnd(int activeTouches, int eventType);
    Q_INVOKABLE void keyPressed(int key, const QString& text, bool altPressed,
                                bool shiftPressed, bool ctrlPressed, int duration);
    Q_INVOKABLE void keyReleased(int key, const QString& text, bool altPressed,
                                 bool shiftPressed, bool ctrlPressed, int duration);
    void setNativeView(NativeRdpView* nativeView);
    void rememberAlternateSymbol(int key, int alternateSymbol);

signals:
    void frameImageChanged();
    void nativeViewReadyChanged();
    void statusChanged();
    void activeChanged();
    void viewOpenChanged();
    void pointerChanged();
    void modifierStateChanged();
    void backPromptChanged();
    void backPromptRequested(const QString& text);
    void closeViewRequested();

private slots:
    void poll();
    void triggerLongPress();
    void updateBackPrompt();
    void retryReconnect();
    void handleTrackpad(bb::cascades::TrackpadEvent* event);
    void handleKeyPressed(bb::cascades::KeyEvent* event);
    void handleKeyReleased(bb::cascades::KeyEvent* event);

private:
    struct KeyInput
    {
        int keycap;
        int key;
        int codepoint;
        bool pressed;
        bool repeat;
        bool altPressed;
        bool shiftPressed;
        bool ctrlPressed;
        int duration;
    };

    void setStatus(const QString& status);
    void setActive(bool active);
    bool startConnection(const QVariant& profile);
    void beginDisconnectSession(const QString& reason);
    void clearFrame();
    bool inputReady() const;
    void logInputIgnored(const QString& source);
    int pointerFrameWidth() const;
    int pointerFrameHeight() const;
    bool ensurePointerInitialized();
    void clearPendingPointerMove();
    void resetPointerScrollKeyboardState();
    void resetBackPromptState();
    void resetPointerGesture();
    void setPointerFrame(float x, float y, bool notify);
    void applyPointerDelta(float deltaX, float deltaY);
    void sendPointerMove();
    void schedulePointerMove();
    void flushPendingPointerMove(bool force);
    bool beginLeftDrag();
    void finishLeftDrag(const QString& reason);
    void sendLeftClick();
    void sendRightClick();
    void resetScreenScroll();
    bool sendWheelSteps(bool horizontal, bool negative, int steps);
    void resetKeyboardState();
    void releaseActiveRemoteModifiers();
    void updateModifierState(int keycap, int key, bool pressed, bool repeat);
    void emitModifierStateIfChanged();
    bool localAltDown() const;
    bool localShiftDown() const;
    bool localSymDown() const;
    bool effectiveAltDown(bool eventAlt) const;
    bool effectiveShiftDown(bool eventShift) const;
    bool effectiveSymDown() const;
    void consumeAltLatch();
    void consumeShiftLatch();
    void consumeSymLatch();
    void clearTextLatches();
    void markModifierIndicator(char label);
    bool isAltKey(int key) const;
    bool isShiftKey(int key) const;
    bool isSymKey(int key) const;
    bool isTextLatchKey(int key) const;
    bool cachedAltSymbol(int key, int* symbol) const;
    bool isBackKey(int key) const;
    bool isBackspaceKey(int key) const;
    bool isReturnKey(int key, int codepoint) const;
    bool isAsciiAlphaKey(int key) const;
    int normalizedAsciiKey(int key) const;
    bool handleBackRequest();
    bool handleSymShortcut(const KeyInput& input);
    bool sendCtrlAsciiShortcut(int key);
    bool sendEscapeKey();
    bool sendAltTabHold();
    bool releaseRemoteAltTabHold();
    bool sendShiftedReturn();
    void handleKeyInput(const KeyInput& input);
    void resetReconnectState();
    bool scheduleReconnect(const QString& reason);
    bool shouldReconnectAfterExit(RdpClientState state, const QString& status) const;
    bool mapKeyToScancode(int key, unsigned int* scancode, bool* extended) const;
    bool asciiKeyToScancode(int key, unsigned int* scancode, bool* shift) const;
    bool sendScancode(unsigned int scancode, bool extended);
    bool sendAsciiKey(int key);
    bool debugLoggingEnabled() const;
    void debugLog(const QString& message) const;
    bool mapViewPoint(float localX, float localY, float viewWidth, float viewHeight,
                      int* frameX, int* frameY) const;
    bool sendMouse(unsigned int flags, int x, int y);

    RdpClient* m_client;
    NativeRdpView* m_nativeView;
    QTimer m_pollTimer;
    QVariant m_frameImage;
    QString m_status;
    unsigned int m_frameGeneration;
    int m_frameWidth;
    int m_frameHeight;
    int m_configWidth;
    int m_configHeight;
    bool m_active;
    bool m_viewOpen;
    bool m_disconnectPending;
    bool m_hasFrame;
    bool m_pointerInitialized;
    bool m_pointerVisible;
    bool m_pointerActive;
    bool m_pointerMoved;
    bool m_pointerRightClickSent;
    bool m_touchSymDragCandidate;
    bool m_touchSymDragActive;
    bool m_screenSymDragActive;
    bool m_leftDragActive;
    float m_pointerXf;
    float m_pointerYf;
    int m_pointerX;
    int m_pointerY;
    bool m_pendingPointerMove;
    qint64 m_lastPointerMoveMs;
    float m_pointerStartX;
    float m_pointerStartY;
    float m_pointerLastX;
    float m_pointerLastY;
    int m_touchMoveLogCounter;
    int m_trackpadMoveLogCounter;
    int m_inputIgnoredLogCounter;
    bool m_screenScrollActive;
    float m_screenScrollAccumX;
    float m_screenScrollAccumY;
    int m_screenScrollLogCounter;
    int m_wheelLogCounter;
    bool m_localLeftAltDown;
    bool m_localRightAltDown;
    bool m_localLeftShiftDown;
    bool m_localRightShiftDown;
    bool m_localSymDown;
    bool m_localAltConsumed;
    bool m_localShiftConsumed;
    bool m_localSymConsumed;
    bool m_pendingAltOnce;
    bool m_pendingShiftOnce;
    bool m_pendingSymOnce;
    int m_altSymbolCache[128];
    char m_modifierIndicatorLast;
    char m_lastModifierIndicatorLast;
    bool m_remoteAltTabHold;
    bool m_remoteLeftAltDown;
    bool m_remoteLeftShiftDown;
    bool m_lastModifierShiftActive;
    bool m_lastModifierAltActive;
    bool m_lastModifierSymActive;
    qint64 m_backPromptDeadlineMs;
    qint64 m_lastBackRequestMs;
    QTimer m_longPressTimer;
    QTimer m_backPromptTimer;
    QTimer m_reconnectTimer;
    QVariant m_reconnectProfile;
    int m_reconnectAttempts;
    bool m_reconnectPending;
    bool m_sessionEstablished;
};

#endif
