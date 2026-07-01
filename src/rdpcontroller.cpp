#include "rdpcontroller.hpp"
#include "nativerdpview.hpp"

#include <bb/ImageData>
#include <bb/PixelFormat>
#include <bb/cascades/Image>
#include <bb/cascades/core/keyevent.h>
#include <bb/cascades/core/trackpadevent.h>
#include <bb/cascades/core/trackpadeventtype.h>

#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QTextStream>
#include <QVariantMap>
#include <QtCore/Qt>
#include <QtGlobal>
#include <cmath>
#include <cstring>
#include <sys/keycodes.h>

namespace
{
    const int kDefaultWidth = 720;
    const int kDefaultHeight = 720;
    const int kDefaultPort = 3389;
    const int kDefaultScale = 150;
    const int kPollMs = 16;
    const float kTouchpadMoveScale = 1.25f;
    const float kTrackpadMoveScale = 1.25f;
    const int kRemotePointerMoveIntervalMs = 8;
    const int kClickMoveThresholdPixels = 16;
    const float kTouchpadScrollStepPixels = 64.0f;
    const float kQmlScrollScale = 2.5f;
    const int kQmlScrollBeginEventType = 9201;
    const int kQmlScrollMoveEventType = 9202;
    const int kQmlScrollEndEventType = 9203;
    const int kTouchpadWheelRotation = 0x78;
    const int kLongPressMs = 600;
    const int kTouchMoveLogModulo = 180;
    const int kTrackpadMoveLogModulo = 48;
    const int kBackPromptMs = 3000;
    const int kBackPromptTickMs = 250;
    const int kBackDuplicateSuppressMs = 400;
    const int kReconnectMaxAttempts = 3;
    const int kReconnectDelayMs[] = { 1200, 3000, 6000 };
    const int kBb10KeycodeSym = KEYCODE_PC_KEYS + 0xd3;
    const int kBb10CascadesSymKey = 0x00d3;
    const int kBb10CascadesLeftShiftKey = 0x00e1;
    const int kBb10CascadesRightShiftKey = 0x00e2;
    const int kBb10CascadesLeftAltKey = 0x00e9;
    const int kBb10CascadesRightAltKey = 0x00ea;
    const char* kLogDir = "/accounts/1000/shared/misc/BB10RDP";
    const char* kLogFile = "BB10RDP-debug.log";

    void copyText(char* destination, size_t destinationSize, const QString& value)
    {
        if (!destination || destinationSize == 0) {
            return;
        }

        const QByteArray bytes = value.toUtf8();
        qstrncpy(destination, bytes.constData(), destinationSize);
        destination[destinationSize - 1] = '\0';
    }

    int intValue(const QVariantMap& map, const char* key, int fallback)
    {
        bool ok = false;
        const int value = map.value(QString::fromLatin1(key)).toString().toInt(&ok);
        return ok ? value : fallback;
    }

    int reconnectDelayMs(int attempt)
    {
        const int count = static_cast<int>(sizeof(kReconnectDelayMs) /
                                           sizeof(kReconnectDelayMs[0]));
        const int index = qBound(0, attempt - 1, count - 1);
        return kReconnectDelayMs[index];
    }

    int normalizeAsciiKey(int key)
    {
        if (key >= 'A' && key <= 'Z') {
            return key + ('a' - 'A');
        }

        return key;
    }

    int normalizeBbModifierKey(int key)
    {
        if ((key & 0xF000) == 0xF000) {
            return key & 0x0FFF;
        }

        return key;
    }

    bool isBlackBerryAltOnlyKey(int key, int codepoint)
    {
        const int normalizedKey = normalizeBbModifierKey(key);
        const int normalizedCodepoint = normalizeBbModifierKey(codepoint);
        return normalizedKey == kBb10CascadesLeftAltKey ||
                normalizedKey == kBb10CascadesRightAltKey ||
                normalizedCodepoint == kBb10CascadesLeftAltKey ||
                normalizedCodepoint == kBb10CascadesRightAltKey;
    }

    bool isPrintableCodepoint(int codepoint)
    {
        return codepoint >= 32 && codepoint <= 0xFFFF;
    }

    bool defaultAltSymbol(int key, int* symbol)
    {
        if (!symbol) {
            return false;
        }

        switch (normalizeAsciiKey(key)) {
        case 'q': *symbol = '#'; return true;
        case 'w': *symbol = '1'; return true;
        case 'e': *symbol = '2'; return true;
        case 'r': *symbol = '3'; return true;
        case 't': *symbol = '('; return true;
        case 'y': *symbol = ')'; return true;
        case 'u': *symbol = '_'; return true;
        case 'i': *symbol = '-'; return true;
        case 'o': *symbol = '+'; return true;
        case 'p': *symbol = '@'; return true;
        case 'a': *symbol = '*'; return true;
        case 's': *symbol = '4'; return true;
        case 'd': *symbol = '5'; return true;
        case 'f': *symbol = '6'; return true;
        case 'g': *symbol = '/'; return true;
        case 'h': *symbol = ':'; return true;
        case 'j': *symbol = ';'; return true;
        case 'k': *symbol = '\''; return true;
        case 'l': *symbol = '"'; return true;
        case 'z': *symbol = '7'; return true;
        case 'x': *symbol = '8'; return true;
        case 'c': *symbol = '9'; return true;
        case 'v': *symbol = '?'; return true;
        case 'b': *symbol = '!'; return true;
        case 'n': *symbol = ','; return true;
        case 'm': *symbol = '.'; return true;
        default:
            break;
        }

        return false;
    }

    float qmlTouchYToCoreY(float localY, float viewHeight)
    {
        if (viewHeight <= 0.0f) {
            return localY;
        }

        return qBound(0.0f, viewHeight - localY, viewHeight);
    }
}

RdpController::RdpController(QObject* parent)
    : QObject(parent),
      m_client(rdp_client_create()),
      m_nativeView(0),
      m_frameGeneration(0),
      m_frameWidth(0),
      m_frameHeight(0),
      m_configWidth(kDefaultWidth),
      m_configHeight(kDefaultHeight),
      m_active(false),
      m_viewOpen(false),
      m_disconnectPending(false),
      m_hasFrame(false),
      m_pointerInitialized(false),
      m_pointerVisible(false),
      m_pointerActive(false),
      m_pointerMoved(false),
      m_pointerRightClickSent(false),
      m_touchSymDragCandidate(false),
      m_touchSymDragActive(false),
      m_screenSymDragActive(false),
      m_leftDragActive(false),
      m_pointerXf(0.0f),
      m_pointerYf(0.0f),
      m_pointerX(0),
      m_pointerY(0),
      m_pendingPointerMove(false),
      m_lastPointerMoveMs(0),
      m_pointerStartX(0.0f),
      m_pointerStartY(0.0f),
      m_pointerLastX(0.0f),
      m_pointerLastY(0.0f),
      m_touchMoveLogCounter(0),
      m_trackpadMoveLogCounter(0),
      m_inputIgnoredLogCounter(0),
      m_screenScrollActive(false),
      m_screenScrollAccumX(0.0f),
      m_screenScrollAccumY(0.0f),
      m_screenScrollLogCounter(0),
      m_wheelLogCounter(0),
      m_localLeftAltDown(false),
      m_localRightAltDown(false),
      m_localLeftShiftDown(false),
      m_localRightShiftDown(false),
      m_localSymDown(false),
      m_localAltConsumed(false),
      m_localShiftConsumed(false),
      m_localSymConsumed(false),
      m_pendingAltOnce(false),
      m_pendingShiftOnce(false),
      m_pendingSymOnce(false),
      m_modifierIndicatorLast('\0'),
      m_lastModifierIndicatorLast('\0'),
      m_remoteAltTabHold(false),
      m_remoteLeftAltDown(false),
      m_remoteLeftShiftDown(false),
      m_lastModifierShiftActive(false),
      m_lastModifierAltActive(false),
      m_lastModifierSymActive(false),
      m_backPromptDeadlineMs(0),
      m_lastBackRequestMs(0),
      m_reconnectAttempts(0),
      m_reconnectPending(false),
      m_sessionEstablished(false)
{
    m_pollTimer.setInterval(kPollMs);
    QObject::connect(&m_pollTimer, SIGNAL(timeout()), this, SLOT(poll()));
    m_longPressTimer.setInterval(kLongPressMs);
    m_longPressTimer.setSingleShot(true);
    QObject::connect(&m_longPressTimer, SIGNAL(timeout()), this, SLOT(triggerLongPress()));
    m_backPromptTimer.setInterval(kBackPromptTickMs);
    QObject::connect(&m_backPromptTimer, SIGNAL(timeout()), this, SLOT(updateBackPrompt()));
    m_reconnectTimer.setSingleShot(true);
    QObject::connect(&m_reconnectTimer, SIGNAL(timeout()), this, SLOT(retryReconnect()));
    std::memset(m_altSymbolCache, 0, sizeof(m_altSymbolCache));
    setStatus(QString::fromLatin1("Idle"));
}

RdpController::~RdpController()
{
    if (m_client) {
        rdp_client_stop(m_client);
        rdp_client_destroy(m_client);
        m_client = 0;
    }
}

QVariant RdpController::frameImage() const
{
    return m_frameImage;
}

bool RdpController::nativeViewReady() const
{
    return m_nativeView && m_nativeView->isReady();
}

void RdpController::setNativeView(NativeRdpView* nativeView)
{
    const bool wasReady = nativeViewReady();
    m_nativeView = nativeView;
    const bool isReady = nativeViewReady();
    if (wasReady != isReady) {
        emit nativeViewReadyChanged();
        emit frameImageChanged();
    }
    if (isReady && m_pointerVisible) {
        m_nativeView->setPointer(m_pointerX, m_pointerY, true);
    }
    if (isReady) {
        m_nativeView->setModifiers(modifierShiftActive(), modifierSymActive(),
                                   modifierAltActive(),
                                   m_modifierIndicatorLast);
    }
}

void RdpController::rememberAlternateSymbol(int key, int alternateSymbol)
{
    const int normalizedKey = normalizedAsciiKey(key);
    if (normalizedKey < 0 ||
            normalizedKey >= static_cast<int>(sizeof(m_altSymbolCache) /
                                               sizeof(m_altSymbolCache[0]))) {
        return;
    }

    if (!isPrintableCodepoint(alternateSymbol) || isAltKey(normalizedKey) ||
            alternateSymbol == normalizedKey) {
        return;
    }

    if (m_altSymbolCache[normalizedKey] == alternateSymbol) {
        return;
    }

    m_altSymbolCache[normalizedKey] = alternateSymbol;
    debugLog(QString::fromLatin1("alt_symbol_cache key=0x%1 alt=0x%2")
             .arg(normalizedKey, 0, 16)
             .arg(alternateSymbol, 0, 16));
}

QString RdpController::status() const
{
    return m_status;
}

bool RdpController::active() const
{
    return m_active;
}

bool RdpController::viewOpen() const
{
    return m_viewOpen;
}

bool RdpController::hasFrame() const
{
    return m_hasFrame;
}

int RdpController::frameWidth() const
{
    return (m_frameWidth > 0) ? m_frameWidth : m_configWidth;
}

int RdpController::frameHeight() const
{
    return (m_frameHeight > 0) ? m_frameHeight : m_configHeight;
}

float RdpController::pointerNormX() const
{
    const int width = pointerFrameWidth();
    if (width <= 1 || !m_pointerInitialized) {
        return 0.5f;
    }

    return qBound(0.0f, m_pointerXf / static_cast<float>(width - 1), 1.0f);
}

float RdpController::pointerNormY() const
{
    const int height = pointerFrameHeight();
    if (height <= 1 || !m_pointerInitialized) {
        return 0.5f;
    }

    return qBound(0.0f, m_pointerYf / static_cast<float>(height - 1), 1.0f);
}

bool RdpController::pointerVisible() const
{
    return m_pointerVisible && m_pointerInitialized;
}

bool RdpController::modifierShiftActive() const
{
    return localShiftDown() || m_pendingShiftOnce;
}

bool RdpController::modifierAltActive() const
{
    return localAltDown() || m_pendingAltOnce || m_remoteAltTabHold;
}

bool RdpController::modifierSymActive() const
{
    return localSymDown() || m_pendingSymOnce || m_touchSymDragActive ||
            m_screenSymDragActive;
}

bool RdpController::backPromptVisible() const
{
    return m_backPromptDeadlineMs > QDateTime::currentMSecsSinceEpoch();
}

QString RdpController::backPrompt() const
{
    if (!backPromptVisible()) {
        return QString();
    }

    const qint64 remainingMs = m_backPromptDeadlineMs - QDateTime::currentMSecsSinceEpoch();
    const int remaining = qBound(1, static_cast<int>((remainingMs + 999) / 1000), 3);
    return QString::fromLatin1("Back again to disconnect (%1)").arg(remaining);
}

bool RdpController::connectToProfile(const QVariant& profile)
{
    resetReconnectState();
    m_reconnectProfile = profile;
    return startConnection(profile);
}

bool RdpController::startConnection(const QVariant& profile)
{
    if (!m_client) {
        setStatus(QString::fromLatin1("RDP client is not available"));
        return false;
    }
    if (m_disconnectPending) {
        setStatus(QString::fromLatin1("Disconnecting..."));
        debugLog(QString::fromLatin1("rdp_start_ignored disconnect_pending=true"));
        return false;
    }

    const QVariantMap map = profile.toMap();
    const QString host = map.value(QLatin1String("host")).toString().trimmed();
    if (host.isEmpty()) {
        setStatus(QString::fromLatin1("Server address is empty"));
        return false;
    }

    RdpClientConfig config;
    rdp_client_config_clear(&config);
    copyText(config.host, sizeof(config.host), host);
    copyText(config.username, sizeof(config.username),
             map.value(QLatin1String("username")).toString().trimmed());
    copyText(config.domain, sizeof(config.domain),
             map.value(QLatin1String("domain")).toString().trimmed());
    copyText(config.password, sizeof(config.password),
             map.value(QLatin1String("password")).toString());

    config.port = qBound(1, intValue(map, "port", kDefaultPort), 65535);
    config.width = qBound(320, intValue(map, "width", kDefaultWidth), 4096);
    config.height = qBound(320, intValue(map, "height", kDefaultHeight), 4096);
    config.scale = qBound(100, intValue(map, "scale", kDefaultScale), 300);

    m_configWidth = config.width;
    m_configHeight = config.height;
    m_frameGeneration = 0;
    m_frameWidth = 0;
    m_frameHeight = 0;
    clearPendingPointerMove();
    m_inputIgnoredLogCounter = 0;
    resetPointerScrollKeyboardState();
    m_sessionEstablished = false;
    m_pointerInitialized = false;
    m_pointerVisible = false;
    emit pointerChanged();
    clearFrame();
    if (m_reconnectAttempts > 0) {
        setStatus(QString::fromLatin1("Reconnecting (%1/%2) to %3:%4")
                  .arg(m_reconnectAttempts)
                  .arg(kReconnectMaxAttempts)
                  .arg(host)
                  .arg(config.port));
    } else {
        setStatus(QString::fromLatin1("Connecting to %1:%2").arg(host).arg(config.port));
    }
    debugLog(QString::fromLatin1("rdp_connect_requested host=\"%1\" port=%2 user_set=%3 scale=%4 reconnect_attempt=%5")
             .arg(host)
             .arg(config.port)
             .arg(config.username[0] ? QLatin1String("yes") : QLatin1String("no"))
             .arg(config.scale)
             .arg(m_reconnectAttempts));

    if (!rdp_client_start(m_client, &config)) {
        setActive(false);
        setStatus(QString::fromLatin1("Could not start RDP session"));
        debugLog(QString::fromLatin1("rdp_start_failed"));
        return false;
    }

    setActive(true);
    m_pollTimer.start();
    debugLog(QString::fromLatin1("rdp_start_ok"));
    return true;
}

void RdpController::setViewOpen(bool viewOpen)
{
    if (m_viewOpen == viewOpen) {
        return;
    }

    m_viewOpen = viewOpen;
    emit viewOpenChanged();
    debugLog(QString::fromLatin1("rdp_view_open=%1")
             .arg(viewOpen ? QLatin1String("true") : QLatin1String("false")));
}

bool RdpController::requestBack()
{
    debugLog(QString::fromLatin1("back_request"));
    if (!m_active && !m_viewOpen) {
        debugLog(QString::fromLatin1("back_request_ignored view_closed"));
        return false;
    }

    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    if (m_lastBackRequestMs > 0 &&
            (nowMs - m_lastBackRequestMs) < kBackDuplicateSuppressMs) {
        debugLog(QString::fromLatin1("back_request_ignored duplicate delta_ms=%1")
                 .arg(nowMs - m_lastBackRequestMs));
        return true;
    }

    m_lastBackRequestMs = nowMs;
    return handleBackRequest();
}

void RdpController::disconnectSession()
{
    m_disconnectPending = false;
    resetReconnectState();
    m_pollTimer.stop();
    flushPendingPointerMove(true);
    finishLeftDrag(QString::fromLatin1("disconnect"));
    releaseActiveRemoteModifiers();
    resetPointerScrollKeyboardState();
    clearPendingPointerMove();

    if (m_client) {
        setStatus(QString::fromLatin1("Disconnecting..."));
        debugLog(QString::fromLatin1("rdp_disconnect_requested"));
        rdp_client_stop(m_client);
    }

    setActive(false);
    clearFrame();
    setViewOpen(false);
    resetBackPromptState();
    setStatus(QString::fromLatin1("Disconnected"));
}

void RdpController::beginDisconnectSession(const QString& reason)
{
    if (m_disconnectPending) {
        debugLog(QString::fromLatin1("rdp_disconnect_already_pending reason=\"%1\"")
                 .arg(reason));
        return;
    }

    m_disconnectPending = true;
    resetReconnectState();
    flushPendingPointerMove(true);
    finishLeftDrag(QString::fromLatin1("disconnect"));
    releaseActiveRemoteModifiers();
    resetPointerScrollKeyboardState();
    clearPendingPointerMove();
    resetBackPromptState();
    setActive(false);
    clearFrame();
    setStatus(QString::fromLatin1("Disconnecting..."));

    if (!m_client) {
        debugLog(QString::fromLatin1("rdp_disconnect_no_client reason=\"%1\"")
                 .arg(reason));
        m_disconnectPending = false;
        setViewOpen(false);
        setStatus(QString::fromLatin1("Disconnected"));
        emit closeViewRequested();
        return;
    }

    debugLog(QString::fromLatin1("rdp_disconnect_requested_async reason=\"%1\"")
             .arg(reason));
    rdp_client_request_stop(m_client);
    m_pollTimer.start();
}

void RdpController::qmlPointerDown(float localX, float localY,
                                   float viewWidth, float viewHeight)
{
    pointerDown(localX, qmlTouchYToCoreY(localY, viewHeight),
                viewWidth, viewHeight);
}

void RdpController::qmlPointerMove(float localX, float localY,
                                   float viewWidth, float viewHeight)
{
    pointerMove(localX, qmlTouchYToCoreY(localY, viewHeight),
                viewWidth, viewHeight);
}

void RdpController::qmlPointerUp(float localX, float localY,
                                 float viewWidth, float viewHeight)
{
    pointerUp(localX, qmlTouchYToCoreY(localY, viewHeight),
              viewWidth, viewHeight);
}

void RdpController::qmlPointerCancel()
{
    pointerCancel();
}

void RdpController::qmlScrollBegin(float x, float y)
{
    screenScrollBegin(2, x, y, kQmlScrollBeginEventType);
}

void RdpController::qmlScrollMove(float deltaX, float deltaY)
{
    screenScrollMove(deltaX * kQmlScrollScale,
                     -deltaY * kQmlScrollScale, 2, kQmlScrollMoveEventType);
}

void RdpController::qmlScrollEnd()
{
    screenScrollEnd(0, kQmlScrollEndEventType);
}

void RdpController::pointerDown(float localX, float localY, float viewWidth, float viewHeight)
{
    Q_UNUSED(viewWidth);
    Q_UNUSED(viewHeight);

    if (!inputReady()) {
        logInputIgnored(QString::fromLatin1("touch_down"));
        return;
    }

    if (m_screenScrollActive) {
        debugLog(QString::fromLatin1("touch_down_ignored_scroll_active local=%1,%2")
                 .arg(localX, 0, 'f', 1)
                 .arg(localY, 0, 'f', 1));
        return;
    }

    if (!ensurePointerInitialized()) {
        return;
    }

    m_pointerActive = true;
    m_pointerMoved = false;
    m_pointerRightClickSent = false;
    m_touchSymDragCandidate = localSymDown();
    if (m_touchSymDragCandidate) {
        consumeSymLatch();
        m_pointerMoved = true;
    }
    m_pointerStartX = localX;
    m_pointerStartY = localY;
    m_pointerLastX = localX;
    m_pointerLastY = localY;
    m_longPressTimer.start();
    sendPointerMove();
    debugLog(QString::fromLatin1("touch_pointer_down local=%1,%2 pointer=%3,%4")
             .arg(localX, 0, 'f', 1)
             .arg(localY, 0, 'f', 1)
             .arg(m_pointerX)
             .arg(m_pointerY));
}

void RdpController::pointerMove(float localX, float localY, float viewWidth, float viewHeight)
{
    Q_UNUSED(viewWidth);
    Q_UNUSED(viewHeight);

    if (!inputReady()) {
        logInputIgnored(QString::fromLatin1("touch_move"));
        return;
    }

    if (m_screenScrollActive) {
        if (m_pointerActive) {
            pointerCancel();
        }
        return;
    }

    if (!m_pointerActive || !ensurePointerInitialized()) {
        return;
    }

    const float deltaX = localX - m_pointerLastX;
    const float deltaY = localY - m_pointerLastY;
    const float totalX = localX - m_pointerStartX;
    const float totalY = localY - m_pointerStartY;
    m_pointerLastX = localX;
    m_pointerLastY = localY;

    if ((totalX * totalX + totalY * totalY) >
            (kClickMoveThresholdPixels * kClickMoveThresholdPixels)) {
        m_pointerMoved = true;
        m_longPressTimer.stop();
        if (m_touchSymDragCandidate && localSymDown() && !m_leftDragActive) {
            if (beginLeftDrag()) {
                m_touchSymDragActive = true;
                emitModifierStateIfChanged();
                debugLog(QString::fromLatin1("touch_sym_drag_begin total=%1,%2 pointer=%3,%4")
                         .arg(totalX, 0, 'f', 2)
                         .arg(totalY, 0, 'f', 2)
                         .arg(m_pointerX)
                         .arg(m_pointerY));
            }
        }
    }

    applyPointerDelta(deltaX * kTouchpadMoveScale, -deltaY * kTouchpadMoveScale);
    ++m_touchMoveLogCounter;
    if ((m_touchMoveLogCounter % kTouchMoveLogModulo) == 1) {
        debugLog(QString::fromLatin1("touch_pointer_move dx=%1 dy=%2 pointer=%3,%4 moved=%5")
                 .arg(deltaX, 0, 'f', 2)
                 .arg(deltaY, 0, 'f', 2)
                 .arg(m_pointerX)
                 .arg(m_pointerY)
                 .arg(m_pointerMoved ? QLatin1String("true") : QLatin1String("false")));
    }
}

void RdpController::pointerUp(float localX, float localY, float viewWidth, float viewHeight)
{
    Q_UNUSED(viewWidth);
    Q_UNUSED(viewHeight);

    if (m_screenScrollActive) {
        if (m_pointerActive) {
            pointerCancel();
        }
        return;
    }

    if (!m_pointerActive) {
        pointerCancel();
        return;
    }

    m_longPressTimer.stop();
    if (m_touchSymDragActive || m_leftDragActive) {
        const float deltaX = localX - m_pointerLastX;
        const float deltaY = localY - m_pointerLastY;
        if (std::fabs(deltaX) >= 0.01f || std::fabs(deltaY) >= 0.01f) {
            m_pointerLastX = localX;
            m_pointerLastY = localY;
            applyPointerDelta(deltaX * kTouchpadMoveScale,
                              -deltaY * kTouchpadMoveScale);
        }
    }
    flushPendingPointerMove(true);
    sendPointerMove();
    if (m_touchSymDragActive && localSymDown()) {
        debugLog(QString::fromLatin1("touch_sym_drag_keepalive pointer=%1,%2")
                 .arg(m_pointerX)
                 .arg(m_pointerY));
    } else if (!m_pointerMoved && !m_pointerRightClickSent) {
        sendLeftClick();
    } else if (m_touchSymDragActive) {
        finishLeftDrag(QString::fromLatin1("touch_release"));
    }
    debugLog(QString::fromLatin1("touch_pointer_up click=%1 right=%2 pointer=%3,%4")
             .arg((!m_pointerMoved && !m_pointerRightClickSent) ? QLatin1String("true") : QLatin1String("false"))
             .arg(m_pointerRightClickSent ? QLatin1String("true") : QLatin1String("false"))
             .arg(m_pointerX)
             .arg(m_pointerY));

    resetPointerGesture();
}

void RdpController::pointerCancel()
{
    if (m_pointerActive) {
        debugLog(QString::fromLatin1("pointer_cancel pointer=%1,%2")
                 .arg(m_pointerX)
                 .arg(m_pointerY));
    }
    if (m_touchSymDragActive) {
        finishLeftDrag(QString::fromLatin1("pointer_cancel"));
    }
    resetPointerGesture();
}

void RdpController::trackpadMove(float deltaX, float deltaY)
{
    if (!inputReady()) {
        logInputIgnored(QString::fromLatin1("trackpad_move"));
        return;
    }

    if (!ensurePointerInitialized()) {
        return;
    }

    if (m_pointerActive) {
        m_pointerLastX += deltaX;
        m_pointerLastY += deltaY;
        if ((m_pointerLastX * m_pointerLastX + m_pointerLastY * m_pointerLastY) >
                (kClickMoveThresholdPixels * kClickMoveThresholdPixels)) {
            m_pointerMoved = true;
            m_longPressTimer.stop();
        }
    }

    if ((localSymDown() || m_screenSymDragActive) && !m_leftDragActive &&
            (std::fabs(deltaX) >= 0.01f || std::fabs(deltaY) >= 0.01f)) {
        consumeSymLatch();
        if (beginLeftDrag()) {
            m_screenSymDragActive = true;
            m_pointerMoved = true;
            m_longPressTimer.stop();
            emitModifierStateIfChanged();
            debugLog(QString::fromLatin1("screen_sym_drag_begin dx=%1 dy=%2 pointer=%3,%4")
                     .arg(deltaX, 0, 'f', 2)
                     .arg(deltaY, 0, 'f', 2)
                     .arg(m_pointerX)
                     .arg(m_pointerY));
        }
    } else if (m_pendingSymOnce && (std::fabs(deltaX) >= 0.01f || std::fabs(deltaY) >= 0.01f)) {
        consumeSymLatch();
        emitModifierStateIfChanged();
    }

    applyPointerDelta(deltaX * kTrackpadMoveScale, deltaY * kTrackpadMoveScale);
    ++m_trackpadMoveLogCounter;
    if ((m_trackpadMoveLogCounter % kTrackpadMoveLogModulo) == 1) {
        debugLog(QString::fromLatin1("trackpad_pointer_move dx=%1 dy=%2 pointer=%3,%4 pressed=%5")
                 .arg(deltaX, 0, 'f', 2)
                 .arg(deltaY, 0, 'f', 2)
                 .arg(m_pointerX)
                 .arg(m_pointerY)
                 .arg(m_pointerActive ? QLatin1String("true") : QLatin1String("false")));
    }
}

void RdpController::trackpadPress()
{
    if (!inputReady()) {
        logInputIgnored(QString::fromLatin1("trackpad_press"));
        return;
    }

    if (!ensurePointerInitialized()) {
        return;
    }

    m_pointerActive = true;
    m_pointerMoved = false;
    m_pointerRightClickSent = false;
    m_pointerStartX = 0.0f;
    m_pointerStartY = 0.0f;
    m_pointerLastX = 0.0f;
    m_pointerLastY = 0.0f;
    m_longPressTimer.start();
    sendPointerMove();
    debugLog(QString::fromLatin1("trackpad_press pointer=%1,%2")
             .arg(m_pointerX)
             .arg(m_pointerY));
}

void RdpController::trackpadRelease()
{
    if (!m_pointerActive) {
        return;
    }

    m_longPressTimer.stop();
    flushPendingPointerMove(true);
    sendPointerMove();
    if (!m_pointerMoved && !m_pointerRightClickSent) {
        sendLeftClick();
    }
    debugLog(QString::fromLatin1("trackpad_release click=%1 right=%2 pointer=%3,%4")
             .arg((!m_pointerMoved && !m_pointerRightClickSent) ? QLatin1String("true") : QLatin1String("false"))
             .arg(m_pointerRightClickSent ? QLatin1String("true") : QLatin1String("false"))
             .arg(m_pointerX)
             .arg(m_pointerY));

    resetPointerGesture();
}

void RdpController::screenTrackpadMove(float deltaX, float deltaY, int eventType)
{
    if (std::fabs(deltaX) < 0.01f && std::fabs(deltaY) < 0.01f) {
        return;
    }

    trackpadMove(deltaX, deltaY);
    if ((m_trackpadMoveLogCounter % kTrackpadMoveLogModulo) == 1) {
        debugLog(QString::fromLatin1("screen_trackpad_move type=%1 dx=%2 dy=%3 pointer=%4,%5")
                 .arg(eventType)
                 .arg(deltaX, 0, 'f', 2)
                 .arg(deltaY, 0, 'f', 2)
                 .arg(m_pointerX)
                 .arg(m_pointerY));
    }
}

void RdpController::screenTrackpadButton(bool pressed, int buttons, int eventType)
{
    if (pressed) {
        trackpadPress();
    } else {
        trackpadRelease();
    }

    debugLog(QString::fromLatin1("screen_trackpad_button pressed=%1 buttons=0x%2 type=%3 pointer=%4,%5")
             .arg(pressed ? QLatin1String("true") : QLatin1String("false"))
             .arg(buttons, 0, 16)
             .arg(eventType)
             .arg(m_pointerX)
             .arg(m_pointerY));
}

void RdpController::screenScrollBegin(int activeTouches, float x, float y, int eventType)
{
    Q_UNUSED(x);
    Q_UNUSED(y);

    if (!inputReady()) {
        logInputIgnored(QString::fromLatin1("scroll_begin"));
        return;
    }

    if (!ensurePointerInitialized()) {
        return;
    }

    pointerCancel();
    finishLeftDrag(QString::fromLatin1("scroll_begin"));
    flushPendingPointerMove(true);
    sendPointerMove();
    m_screenScrollActive = true;
    m_screenScrollAccumX = 0.0f;
    m_screenScrollAccumY = 0.0f;
    debugLog(QString::fromLatin1("screen_scroll_begin touches=%1 type=%2 pointer=%3,%4")
             .arg(activeTouches)
             .arg(eventType)
             .arg(m_pointerX)
             .arg(m_pointerY));
}

void RdpController::screenScrollMove(float deltaX, float deltaY, int activeTouches,
                                     int eventType)
{
    if (!inputReady()) {
        logInputIgnored(QString::fromLatin1("scroll_move"));
        return;
    }

    if (!m_screenScrollActive || !ensurePointerInitialized()) {
        return;
    }

    m_screenScrollAccumX += deltaX;
    m_screenScrollAccumY += deltaY;

    while (m_screenScrollAccumY >= kTouchpadScrollStepPixels) {
        sendWheelSteps(false, true, 1);
        m_screenScrollAccumY -= kTouchpadScrollStepPixels;
    }

    while (m_screenScrollAccumY <= -kTouchpadScrollStepPixels) {
        sendWheelSteps(false, false, 1);
        m_screenScrollAccumY += kTouchpadScrollStepPixels;
    }

    while (m_screenScrollAccumX >= kTouchpadScrollStepPixels) {
        sendWheelSteps(true, true, 1);
        m_screenScrollAccumX -= kTouchpadScrollStepPixels;
    }

    while (m_screenScrollAccumX <= -kTouchpadScrollStepPixels) {
        sendWheelSteps(true, false, 1);
        m_screenScrollAccumX += kTouchpadScrollStepPixels;
    }

    if ((m_screenScrollLogCounter++ % 24) == 0) {
        debugLog(QString::fromLatin1("screen_scroll_move type=%1 touches=%2 dx=%3 dy=%4 accum=%5,%6 pointer=%7,%8")
                 .arg(eventType)
                 .arg(activeTouches)
                 .arg(deltaX, 0, 'f', 2)
                 .arg(deltaY, 0, 'f', 2)
                 .arg(m_screenScrollAccumX, 0, 'f', 2)
                 .arg(m_screenScrollAccumY, 0, 'f', 2)
                 .arg(m_pointerX)
                 .arg(m_pointerY));
    }
}

void RdpController::screenScrollEnd(int activeTouches, int eventType)
{
    if (!m_screenScrollActive) {
        return;
    }

    debugLog(QString::fromLatin1("screen_scroll_end touches=%1 type=%2 accum=%3,%4 pointer=%5,%6")
             .arg(activeTouches)
             .arg(eventType)
             .arg(m_screenScrollAccumX, 0, 'f', 2)
             .arg(m_screenScrollAccumY, 0, 'f', 2)
             .arg(m_pointerX)
             .arg(m_pointerY));
    resetScreenScroll();
}

void RdpController::keyPressed(int key, const QString& text, bool altPressed,
                               bool shiftPressed, bool ctrlPressed, int duration)
{
    KeyInput input;
    input.keycap = key;
    input.key = key;
    input.codepoint = text.isEmpty() ? 0 : text.at(0).unicode();
    input.pressed = true;
    input.repeat = duration > 0;
    input.altPressed = altPressed;
    input.shiftPressed = shiftPressed;
    input.ctrlPressed = ctrlPressed;
    input.duration = duration;
    handleKeyInput(input);
}

void RdpController::keyReleased(int key, const QString& text, bool altPressed,
                                bool shiftPressed, bool ctrlPressed, int duration)
{
    KeyInput input;
    input.keycap = key;
    input.key = key;
    input.codepoint = text.isEmpty() ? 0 : text.at(0).unicode();
    input.pressed = false;
    input.repeat = false;
    input.altPressed = altPressed;
    input.shiftPressed = shiftPressed;
    input.ctrlPressed = ctrlPressed;
    input.duration = duration;
    handleKeyInput(input);
}

void RdpController::resetKeyboardState()
{
    finishLeftDrag(QString::fromLatin1("keyboard_reset"));
    m_localLeftAltDown = false;
    m_localRightAltDown = false;
    m_localLeftShiftDown = false;
    m_localRightShiftDown = false;
    m_localSymDown = false;
    m_localAltConsumed = false;
    m_localShiftConsumed = false;
    m_localSymConsumed = false;
    m_pendingAltOnce = false;
    m_pendingShiftOnce = false;
    m_pendingSymOnce = false;
    m_modifierIndicatorLast = '\0';
    m_remoteAltTabHold = false;
    m_remoteLeftAltDown = false;
    m_remoteLeftShiftDown = false;
    emitModifierStateIfChanged();
}

void RdpController::releaseActiveRemoteModifiers()
{
    if (!m_client || !m_active) {
        return;
    }

    if (m_remoteAltTabHold || m_remoteLeftAltDown) {
        rdp_client_send_scancode_event(m_client, RDP_KEY_SCANCODE_ALT, false, false);
    }
    if (m_remoteLeftShiftDown) {
        rdp_client_send_scancode_event(m_client, RDP_KEY_SCANCODE_LEFT_SHIFT, false, false);
    }

    debugLog(QString::fromLatin1("remote_modifiers_release alt=%1 shift=%2 alt_tab=%3")
             .arg(m_remoteLeftAltDown ? QLatin1String("true") : QLatin1String("false"))
             .arg(m_remoteLeftShiftDown ? QLatin1String("true") : QLatin1String("false"))
             .arg(m_remoteAltTabHold ? QLatin1String("true") : QLatin1String("false")));
    m_remoteAltTabHold = false;
    m_remoteLeftAltDown = false;
    m_remoteLeftShiftDown = false;
    emitModifierStateIfChanged();
}

bool RdpController::localAltDown() const
{
    return m_localLeftAltDown || m_localRightAltDown;
}

bool RdpController::localShiftDown() const
{
    return m_localLeftShiftDown || m_localRightShiftDown;
}

bool RdpController::localSymDown() const
{
    return m_localSymDown;
}

bool RdpController::effectiveAltDown(bool eventAlt) const
{
    return localAltDown() || m_pendingAltOnce || eventAlt ||
            m_remoteAltTabHold || m_remoteLeftAltDown;
}

bool RdpController::effectiveShiftDown(bool eventShift) const
{
    return localShiftDown() || m_pendingShiftOnce || eventShift;
}

bool RdpController::effectiveSymDown() const
{
    return localSymDown() || m_pendingSymOnce;
}

void RdpController::consumeAltLatch()
{
    if (localAltDown()) {
        m_localAltConsumed = true;
    }
    m_pendingAltOnce = false;
}

void RdpController::consumeShiftLatch()
{
    if (localShiftDown()) {
        m_localShiftConsumed = true;
    }
    m_pendingShiftOnce = false;
}

void RdpController::consumeSymLatch()
{
    if (localSymDown()) {
        m_localSymConsumed = true;
    }
    m_pendingSymOnce = false;
}

void RdpController::clearTextLatches()
{
    consumeAltLatch();
    consumeShiftLatch();
    consumeSymLatch();
    emitModifierStateIfChanged();
}

void RdpController::markModifierIndicator(char label)
{
    m_modifierIndicatorLast = label;
    if (label != 'A' && label != 'S') {
        m_pendingAltOnce = false;
    }
    if (label != '^') {
        m_pendingShiftOnce = false;
    }
    if (label != 'S' && label != 'A') {
        m_pendingSymOnce = false;
    }
}

void RdpController::emitModifierStateIfChanged()
{
    const bool shift = modifierShiftActive();
    const bool alt = modifierAltActive();
    const bool sym = modifierSymActive();
    if (shift == m_lastModifierShiftActive &&
            alt == m_lastModifierAltActive &&
            sym == m_lastModifierSymActive &&
            m_modifierIndicatorLast == m_lastModifierIndicatorLast) {
        return;
    }

    m_lastModifierShiftActive = shift;
    m_lastModifierAltActive = alt;
    m_lastModifierSymActive = sym;
    m_lastModifierIndicatorLast = m_modifierIndicatorLast;
    if (nativeViewReady()) {
        m_nativeView->setModifiers(shift, sym, alt, m_modifierIndicatorLast);
    }
    emit modifierStateChanged();
}

bool RdpController::isAltKey(int key) const
{
    const int normalizedKey = normalizeBbModifierKey(key);
    return key == KEYCODE_LEFT_ALT || key == KEYCODE_RIGHT_ALT ||
            key == Qt::Key_Alt ||
            normalizedKey == kBb10CascadesLeftAltKey ||
            normalizedKey == kBb10CascadesRightAltKey;
}

bool RdpController::isShiftKey(int key) const
{
    const int normalizedKey = normalizeBbModifierKey(key);
    return key == KEYCODE_LEFT_SHIFT || key == KEYCODE_RIGHT_SHIFT ||
            key == Qt::Key_Shift ||
            normalizedKey == kBb10CascadesLeftShiftKey ||
            normalizedKey == kBb10CascadesRightShiftKey;
}

bool RdpController::isSymKey(int key) const
{
    const int normalizedKey = normalizeBbModifierKey(key);
    return key == kBb10KeycodeSym || normalizedKey == kBb10CascadesSymKey;
}

bool RdpController::isTextLatchKey(int key) const
{
    return isAltKey(key) || isShiftKey(key) || isSymKey(key);
}

bool RdpController::cachedAltSymbol(int key, int* symbol) const
{
    if (!symbol) {
        return false;
    }

    const int normalizedKey = normalizedAsciiKey(key);
    if (normalizedKey < 0 ||
            normalizedKey >= static_cast<int>(sizeof(m_altSymbolCache) /
                                               sizeof(m_altSymbolCache[0]))) {
        return false;
    }

    const int cached = m_altSymbolCache[normalizedKey];
    if (!isPrintableCodepoint(cached) || cached == normalizedKey) {
        return false;
    }

    *symbol = cached;
    return true;
}

bool RdpController::isBackKey(int key) const
{
    return key == KEYCODE_AC_BACK || key == KEYCODE_MENU_ESCAPE ||
            key == KEYCODE_ESCAPE || key == Qt::Key_Back || key == Qt::Key_Escape;
}

bool RdpController::isBackspaceKey(int key) const
{
    return key == 8 || key == 127 || key == KEYCODE_BACKSPACE ||
            key == Qt::Key_Backspace;
}

bool RdpController::isReturnKey(int key, int codepoint) const
{
    return key == Qt::Key_Return || key == Qt::Key_Enter ||
            key == KEYCODE_RETURN || key == '\r' || key == '\n' ||
            codepoint == '\r' || codepoint == '\n';
}

bool RdpController::isAsciiAlphaKey(int key) const
{
    return (key >= 'a' && key <= 'z') || (key >= 'A' && key <= 'Z');
}

int RdpController::normalizedAsciiKey(int key) const
{
    if (key >= 'A' && key <= 'Z') {
        return key + ('a' - 'A');
    }
    return key;
}

void RdpController::updateModifierState(int keycap, int key, bool pressed, bool repeat)
{
    if (repeat) {
        return;
    }

    const int normalizedKeycap = normalizeBbModifierKey(keycap);
    const int normalizedKey = normalizeBbModifierKey(key);
    const bool leftAlt = keycap == KEYCODE_LEFT_ALT || key == KEYCODE_LEFT_ALT ||
            keycap == Qt::Key_Alt || key == Qt::Key_Alt ||
            normalizedKeycap == kBb10CascadesLeftAltKey ||
            normalizedKey == kBb10CascadesLeftAltKey;
    const bool rightAlt = keycap == KEYCODE_RIGHT_ALT || key == KEYCODE_RIGHT_ALT ||
            normalizedKeycap == kBb10CascadesRightAltKey ||
            normalizedKey == kBb10CascadesRightAltKey;
    const bool leftShift = keycap == KEYCODE_LEFT_SHIFT || key == KEYCODE_LEFT_SHIFT ||
            normalizedKeycap == kBb10CascadesLeftShiftKey ||
            normalizedKey == kBb10CascadesLeftShiftKey;
    const bool rightShift = keycap == KEYCODE_RIGHT_SHIFT || key == KEYCODE_RIGHT_SHIFT ||
            key == Qt::Key_Shift ||
            normalizedKeycap == kBb10CascadesRightShiftKey ||
            normalizedKey == kBb10CascadesRightShiftKey;
    const bool sym = keycap == kBb10KeycodeSym || key == kBb10KeycodeSym ||
            normalizedKeycap == kBb10CascadesSymKey ||
            normalizedKey == kBb10CascadesSymKey;

    if (leftAlt) {
        if (!pressed && m_localLeftAltDown && !m_localAltConsumed) {
            m_pendingAltOnce = true;
            m_modifierIndicatorLast = 'A';
        }
        m_localLeftAltDown = pressed;
        if (pressed) {
            markModifierIndicator('A');
            m_localAltConsumed = false;
            m_pendingAltOnce = false;
        }
    } else if (rightAlt) {
        if (!pressed && m_localRightAltDown && !m_localAltConsumed) {
            m_pendingAltOnce = true;
            m_modifierIndicatorLast = 'A';
        }
        m_localRightAltDown = pressed;
        if (pressed) {
            markModifierIndicator('A');
            m_localAltConsumed = false;
            m_pendingAltOnce = false;
        }
    } else if (leftShift) {
        if (!pressed && m_localLeftShiftDown && !m_localShiftConsumed) {
            m_pendingShiftOnce = true;
            m_modifierIndicatorLast = '^';
        }
        m_localLeftShiftDown = pressed;
        if (pressed) {
            markModifierIndicator('^');
            m_localShiftConsumed = false;
            m_pendingShiftOnce = false;
        }
    } else if (rightShift) {
        if (!pressed && m_localRightShiftDown && !m_localShiftConsumed) {
            m_pendingShiftOnce = true;
            m_modifierIndicatorLast = '^';
        }
        m_localRightShiftDown = pressed;
        if (pressed) {
            markModifierIndicator('^');
            m_localShiftConsumed = false;
            m_pendingShiftOnce = false;
        }
    } else if (sym) {
        if (!pressed && m_localSymDown) {
            finishLeftDrag(QString::fromLatin1("sym_up"));
        }
        if (!pressed && m_localSymDown && !m_localSymConsumed) {
            m_pendingSymOnce = true;
            m_modifierIndicatorLast = 'S';
        }
        m_localSymDown = pressed;
        if (pressed) {
            markModifierIndicator('S');
            m_localSymConsumed = false;
            m_pendingSymOnce = false;
        }
    }

    emitModifierStateIfChanged();
}

bool RdpController::handleBackRequest()
{
    if (!m_active) {
        if (m_disconnectPending) {
            debugLog(QString::fromLatin1("back_action_ignored disconnect_pending=true"));
            return true;
        }
        if (m_reconnectPending || m_reconnectTimer.isActive()) {
            debugLog(QString::fromLatin1("back_action_cancel_reconnect"));
            disconnectSession();
        }
        emit closeViewRequested();
        return true;
    }

    if (!m_hasFrame) {
        const RdpClientState state = rdp_client_get_state(m_client, 0, 0);
        debugLog(QString::fromLatin1("back_action_cancel_before_frame state=%1")
                 .arg(static_cast<int>(state)));
        beginDisconnectSession(QString::fromLatin1("before_frame"));
        return true;
    }

    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    if (m_backPromptDeadlineMs > nowMs) {
        debugLog(QString::fromLatin1("back_action_disconnect"));
        beginDisconnectSession(QString::fromLatin1("back_confirmed"));
        return true;
    }

    m_backPromptDeadlineMs = nowMs + kBackPromptMs;
    m_backPromptTimer.start();
    debugLog(QString::fromLatin1("back_prompt_show ms=%1").arg(kBackPromptMs));
    emit backPromptChanged();
    emit backPromptRequested(backPrompt());
    return true;
}

bool RdpController::sendCtrlAsciiShortcut(int key)
{
    unsigned int scancode = 0;
    bool shifted = false;
    if (!asciiKeyToScancode(normalizedAsciiKey(key), &scancode, &shifted) || shifted) {
        return false;
    }

    bool ok = rdp_client_send_scancode_event(m_client, RDP_KEY_SCANCODE_CTRL, false, true);
    if (ok) {
        ok = sendScancode(scancode, false);
    }
    const bool releaseOk =
            rdp_client_send_scancode_event(m_client, RDP_KEY_SCANCODE_CTRL, false, false);
    return ok && releaseOk;
}

bool RdpController::sendEscapeKey()
{
    return sendScancode(RDP_KEY_SCANCODE_ESCAPE, false);
}

bool RdpController::sendAltTabHold()
{
    if (m_remoteAltTabHold) {
        return sendScancode(RDP_KEY_SCANCODE_TAB, false);
    }

    bool ok = rdp_client_send_scancode_event(m_client, RDP_KEY_SCANCODE_ALT, false, true);
    if (ok) {
        m_remoteLeftAltDown = true;
        ok = sendScancode(RDP_KEY_SCANCODE_TAB, false);
    }
    if (ok) {
        m_remoteAltTabHold = true;
        emitModifierStateIfChanged();
    }
    return ok;
}

bool RdpController::releaseRemoteAltTabHold()
{
    if (!m_remoteAltTabHold && !m_remoteLeftAltDown) {
        return true;
    }

    const bool ok = rdp_client_send_scancode_event(m_client, RDP_KEY_SCANCODE_ALT, false, false);
    if (ok) {
        m_remoteAltTabHold = false;
        m_remoteLeftAltDown = false;
        emitModifierStateIfChanged();
        debugLog(QString::fromLatin1("alt_tab_hold_release"));
    }
    return ok;
}

bool RdpController::sendShiftedReturn()
{
    bool ok = rdp_client_send_scancode_event(m_client, RDP_KEY_SCANCODE_LEFT_SHIFT, false, true);
    if (ok) {
        m_remoteLeftShiftDown = true;
        ok = sendScancode(RDP_KEY_SCANCODE_RETURN, false);
    }
    const bool releaseOk =
            rdp_client_send_scancode_event(m_client, RDP_KEY_SCANCODE_LEFT_SHIFT, false, false);
    m_remoteLeftShiftDown = false;
    emitModifierStateIfChanged();
    return ok && releaseOk;
}

bool RdpController::handleSymShortcut(const KeyInput& input)
{
    if (!input.pressed || input.repeat || !effectiveSymDown()) {
        return false;
    }

    const bool altActive = effectiveAltDown(input.altPressed);
    const int key = normalizedAsciiKey(input.codepoint >= 32 ? input.codepoint : input.key);
    bool handled = false;
    bool ok = false;

    if (altActive && key == 't') {
        ok = sendAltTabHold();
        handled = true;
        if (ok) {
            consumeSymLatch();
            consumeAltLatch();
            m_modifierIndicatorLast = 'A';
            debugLog(QString::fromLatin1("shortcut_sym_alt_tab_hold"));
        }
    } else if (key == 'c' || key == 'v' || key == 'x') {
        if (!releaseRemoteAltTabHold()) {
            return true;
        }
        ok = sendCtrlAsciiShortcut(key);
        handled = true;
        if (ok) {
            clearTextLatches();
            debugLog(QString::fromLatin1("shortcut_sym_ctrl_%1").arg(QChar(key)));
        }
    } else if (key == 'e') {
        if (!releaseRemoteAltTabHold()) {
            return true;
        }
        ok = sendEscapeKey();
        handled = true;
        if (ok) {
            clearTextLatches();
            debugLog(QString::fromLatin1("shortcut_sym_escape"));
        }
    }

    if (handled && !ok) {
        setStatus(QString::fromLatin1("Input queue busy"));
    }
    return handled;
}

void RdpController::handleKeyInput(const KeyInput& input)
{
    updateModifierState(input.keycap, input.key, input.pressed, input.repeat);

    int codepoint = input.codepoint;
    int key = input.key;
    if (codepoint == 0 && key >= 32 && key <= 0xFFFF) {
        codepoint = key;
    }

    debugLog(QString::fromLatin1("key_event pressed=%1 repeat=%2 keycap=0x%3 key=0x%4 code=0x%5 alt=%6 shift=%7 ctrl=%8 local_alt=%9 local_shift=%10 local_sym=%11 pending_alt=%12 pending_shift=%13 pending_sym=%14")
             .arg(input.pressed ? QLatin1String("true") : QLatin1String("false"))
             .arg(input.repeat ? QLatin1String("true") : QLatin1String("false"))
             .arg(input.keycap, 0, 16)
             .arg(input.key, 0, 16)
             .arg(codepoint, 0, 16)
             .arg(input.altPressed ? QLatin1String("true") : QLatin1String("false"))
             .arg(input.shiftPressed ? QLatin1String("true") : QLatin1String("false"))
             .arg(input.ctrlPressed ? QLatin1String("true") : QLatin1String("false"))
             .arg(localAltDown() ? QLatin1String("true") : QLatin1String("false"))
             .arg(localShiftDown() ? QLatin1String("true") : QLatin1String("false"))
             .arg(localSymDown() ? QLatin1String("true") : QLatin1String("false"))
             .arg(m_pendingAltOnce ? QLatin1String("true") : QLatin1String("false"))
             .arg(m_pendingShiftOnce ? QLatin1String("true") : QLatin1String("false"))
             .arg(m_pendingSymOnce ? QLatin1String("true") : QLatin1String("false")));

    if (isTextLatchKey(input.keycap) || isTextLatchKey(input.key)) {
        if (!input.pressed &&
                (isAltKey(input.keycap) || isAltKey(input.key)) &&
                m_remoteAltTabHold) {
            releaseRemoteAltTabHold();
            clearTextLatches();
        }
        return;
    }

    if (!input.pressed && !input.repeat) {
        return;
    }

    if (isBackspaceKey(input.key) && effectiveSymDown()) {
        clearTextLatches();
        if (input.repeat) {
            debugLog(QString::fromLatin1("key_back_ignored repeat source=sym_backspace"));
            return;
        }
        requestBack();
        return;
    }

    if (isBackKey(input.key) || isBackKey(input.keycap)) {
        clearTextLatches();
        if (input.repeat) {
            debugLog(QString::fromLatin1("key_back_ignored repeat source=back"));
            return;
        }
        requestBack();
        return;
    }

    if (!inputReady()) {
        logInputIgnored(QString::fromLatin1("key"));
        clearTextLatches();
        return;
    }

    const int activeShortcutKey =
            normalizedAsciiKey(input.codepoint >= 32 ? input.codepoint : input.key);
    const bool continuingAltTabShortcut =
            input.pressed && !input.repeat && effectiveSymDown() &&
            effectiveAltDown(input.altPressed) && activeShortcutKey == 't';

    if (m_remoteAltTabHold && !continuingAltTabShortcut) {
        if (!input.repeat) {
            releaseRemoteAltTabHold();
            clearTextLatches();
        }
        if (!input.pressed) {
            return;
        }
    }

    if (handleSymShortcut(input)) {
        return;
    }

    unsigned int scancode = 0;
    bool extended = false;
    const bool altActive = effectiveAltDown(input.altPressed);
    const bool shiftActive = effectiveShiftDown(input.shiftPressed);

    if (isBlackBerryAltOnlyKey(input.key, codepoint)) {
        return;
    }

    if (isReturnKey(input.key, codepoint) && altActive) {
        releaseRemoteAltTabHold();
        consumeAltLatch();
        consumeShiftLatch();
        consumeSymLatch();
        sendScancode(RDP_KEY_SCANCODE_HANGUL, false);
        emitModifierStateIfChanged();
        debugLog(QString::fromLatin1("key_route_hangul_toggle"));
        return;
    }

    if (isReturnKey(input.key, codepoint) && shiftActive) {
        if (sendShiftedReturn()) {
            clearTextLatches();
        }
        debugLog(QString::fromLatin1("key_route_shift_enter"));
        return;
    }

    if (input.ctrlPressed) {
        int shortcutKey = codepoint >= 32 ? codepoint : input.key;
        shortcutKey = normalizedAsciiKey(shortcutKey);
        if (asciiKeyToScancode(shortcutKey, &scancode, &extended) && !extended) {
            if (sendCtrlAsciiShortcut(shortcutKey)) {
                clearTextLatches();
            }
            return;
        }
    }

    bool altSymbolApplied = false;
    if (altActive && codepoint >= 32 && codepoint < 127 &&
            normalizedAsciiKey(codepoint) == normalizedAsciiKey(input.key)) {
        int symbol = 0;
        if (cachedAltSymbol(input.key, &symbol) ||
                defaultAltSymbol(input.key, &symbol)) {
            codepoint = symbol;
            altSymbolApplied = true;
        }
    }

    if (!altSymbolApplied && isAsciiAlphaKey(input.key)) {
        const int base = normalizedAsciiKey(input.key);
        codepoint = shiftActive ? (base - ('a' - 'A')) : base;
    } else if (codepoint >= 'A' && codepoint <= 'Z' && !shiftActive) {
        codepoint += ('a' - 'A');
    }

    if (codepoint >= 32) {
        if (codepoint < 127 && sendAsciiKey(codepoint)) {
            consumeAltLatch();
            consumeSymLatch();
            if (shiftActive) {
                consumeShiftLatch();
            } else {
                m_pendingShiftOnce = false;
            }
            emitModifierStateIfChanged();
            return;
        }

        if (rdp_client_send_unicode(m_client, static_cast<unsigned int>(codepoint))) {
            clearTextLatches();
        } else {
            setStatus(QString::fromLatin1("Input queue busy"));
        }
        return;
    }

    if (mapKeyToScancode(input.key, &scancode, &extended)) {
        clearTextLatches();
        if (altActive) {
            rdp_client_send_scancode_event(m_client, RDP_KEY_SCANCODE_ALT, false, true);
            sendScancode(scancode, extended);
            rdp_client_send_scancode_event(m_client, RDP_KEY_SCANCODE_ALT, false, false);
        } else {
            sendScancode(scancode, extended);
        }
    } else {
        clearTextLatches();
    }
}

void RdpController::handleTrackpad(bb::cascades::TrackpadEvent* event)
{
    if (!event || !m_active) {
        return;
    }

    if (event->isMove()) {
        trackpadMove(event->deltaX(), event->deltaY());
        return;
    }

    switch (event->trackpadEventType()) {
    case bb::cascades::TrackpadEventType::Press:
        trackpadPress();
        break;
    case bb::cascades::TrackpadEventType::Release:
        trackpadRelease();
        break;
    case bb::cascades::TrackpadEventType::End:
    case bb::cascades::TrackpadEventType::Cancel:
    {
        const bool wasPointerActive = m_pointerActive;
        pointerCancel();
        if (wasPointerActive) {
            debugLog(QString::fromLatin1("trackpad_end_or_cancel type=%1")
                     .arg(static_cast<int>(event->trackpadEventType())));
        }
        break;
    }
    default:
        debugLog(QString::fromLatin1("trackpad_event type=%1 dx=%2 dy=%3 pressed=%4")
                 .arg(static_cast<int>(event->trackpadEventType()))
                 .arg(event->deltaX(), 0, 'f', 2)
                 .arg(event->deltaY(), 0, 'f', 2)
                 .arg(event->isPressed() ? QLatin1String("true") : QLatin1String("false")));
        break;
    }
}

void RdpController::handleKeyPressed(bb::cascades::KeyEvent* event)
{
    if (!event) {
        return;
    }

    KeyInput input;
    input.keycap = event->keycap();
    input.key = event->key();
    input.codepoint = event->unicode().isEmpty() ? 0 : event->unicode().at(0).unicode();
    input.pressed = true;
    input.repeat = event->duration() > 0;
    input.altPressed = event->isAltPressed();
    input.shiftPressed = event->isShiftPressed();
    input.ctrlPressed = event->isCtrlPressed();
    input.duration = event->duration();

    const bool wantsBack = m_active || m_viewOpen;
    const bool backRequest =
            isBackKey(input.key) || isBackKey(input.keycap) ||
            (isBackspaceKey(input.key) && effectiveSymDown());
    if (wantsBack && backRequest) {
        event->accept();
        debugLog(QString::fromLatin1("key_back_accept pressed=true keycap=0x%1 key=0x%2")
                 .arg(input.keycap, 0, 16)
                 .arg(input.key, 0, 16));
    }

    handleKeyInput(input);

    if (wantsBack && backRequest) {
        event->accept();
    }
}

void RdpController::handleKeyReleased(bb::cascades::KeyEvent* event)
{
    if (!event) {
        return;
    }

    KeyInput input;
    input.keycap = event->keycap();
    input.key = event->key();
    input.codepoint = event->unicode().isEmpty() ? 0 : event->unicode().at(0).unicode();
    input.pressed = false;
    input.repeat = false;
    input.altPressed = event->isAltPressed();
    input.shiftPressed = event->isShiftPressed();
    input.ctrlPressed = event->isCtrlPressed();
    input.duration = event->duration();

    const bool wantsBack = m_active || m_viewOpen;
    const bool backRequest =
            isBackKey(input.key) || isBackKey(input.keycap) ||
            (isBackspaceKey(input.key) && effectiveSymDown());
    if (wantsBack && backRequest) {
        event->accept();
        debugLog(QString::fromLatin1("key_back_accept pressed=false keycap=0x%1 key=0x%2")
                 .arg(input.keycap, 0, 16)
                 .arg(input.key, 0, 16));
    }

    handleKeyInput(input);

    if (wantsBack && backRequest) {
        event->accept();
    }
}

void RdpController::triggerLongPress()
{
    if (!m_pointerActive || m_pointerMoved || m_pointerRightClickSent) {
        return;
    }

    flushPendingPointerMove(true);
    sendPointerMove();
    sendRightClick();
    m_pointerRightClickSent = true;
    m_pointerMoved = true;
    debugLog(QString::fromLatin1("long_press_right_click pointer=%1,%2")
             .arg(m_pointerX)
             .arg(m_pointerY));
}

void RdpController::updateBackPrompt()
{
    if (m_backPromptDeadlineMs <= 0) {
        m_backPromptTimer.stop();
        return;
    }

    if (m_backPromptDeadlineMs <= QDateTime::currentMSecsSinceEpoch()) {
        m_backPromptDeadlineMs = 0;
        m_backPromptTimer.stop();
    }

    emit backPromptChanged();
}

void RdpController::poll()
{
    char statusBuffer[256] = { 0 };
    const RdpClientState state = rdp_client_get_state(m_client, statusBuffer, sizeof(statusBuffer));
    if (!m_disconnectPending) {
        setStatus(QString::fromUtf8(statusBuffer));
    }
    if (!m_disconnectPending && state == RDP_CLIENT_STATE_CONNECTED && !m_sessionEstablished) {
        m_sessionEstablished = true;
        debugLog(QString::fromLatin1("rdp_session_established state=connected"));
    }

    const unsigned char* pixels = 0;
    int width = 0;
    int height = 0;
    int stride = 0;
    unsigned int generation = 0;
    QByteArray nativeFrameCopy;
    bool haveNewFrame = false;
    bool firstFrame = false;
    if (!m_disconnectPending &&
            rdp_client_lock_frame(m_client, &pixels, &width, &height, &stride, &generation)) {
        if (pixels && width > 0 && height > 0 && stride >= width * 4 &&
                generation != m_frameGeneration) {
            firstFrame = !m_hasFrame;
            if (nativeViewReady()) {
                const int rowBytes = width * 4;
                nativeFrameCopy.resize(rowBytes * height);
                unsigned char* target =
                        reinterpret_cast<unsigned char*>(nativeFrameCopy.data());
                for (int row = 0; row < height; ++row) {
                    std::memcpy(target + (row * rowBytes),
                                pixels + (row * stride), rowBytes);
                }
            } else {
                bb::ImageData imageData = bb::ImageData::fromPixels(
                            pixels, bb::PixelFormat::RGBX, width, height, stride);
                bb::cascades::Image image(imageData);
                m_frameImage = QVariant::fromValue(image);
            }
            haveNewFrame = true;
        }
        rdp_client_unlock_frame(m_client);
    }

    if (haveNewFrame) {
        bool nativeRendered = false;
        bool clearedFallbackImage = false;
        const bool frameMetricsChanged = firstFrame ||
                width != m_frameWidth || height != m_frameHeight;
        if (!nativeFrameCopy.isEmpty() && m_nativeView) {
            nativeRendered = m_nativeView->updateFrame(
                        reinterpret_cast<const unsigned char*>(nativeFrameCopy.constData()),
                        width, height, width * 4, generation);
            if (nativeRendered) {
                if (m_frameImage.isValid()) {
                    m_frameImage.clear();
                    clearedFallbackImage = true;
                }
            } else {
                debugLog(QString::fromLatin1("native_frame_update_failed error=\"%1\" fallback=image")
                         .arg(m_nativeView->lastError()));
                m_nativeView->destroyWindow();
                emit nativeViewReadyChanged();
                bb::ImageData imageData = bb::ImageData::fromPixels(
                            reinterpret_cast<const unsigned char*>(nativeFrameCopy.constData()),
                            bb::PixelFormat::RGBX, width, height, width * 4);
                bb::cascades::Image image(imageData);
                m_frameImage = QVariant::fromValue(image);
            }
        }

        m_frameGeneration = generation;
        m_frameWidth = width;
        m_frameHeight = height;
        m_hasFrame = true;
        if (firstFrame && m_reconnectAttempts > 0) {
            m_reconnectAttempts = 0;
            debugLog(QString::fromLatin1("reconnect_confirmed_first_frame"));
        }
        if (!m_sessionEstablished) {
            m_sessionEstablished = true;
            debugLog(QString::fromLatin1("rdp_session_established state=frame"));
        }
        ensurePointerInitialized();
        if (nativeRendered && nativeViewReady()) {
            m_nativeView->setPointer(m_pointerX, m_pointerY, m_pointerVisible);
        }
        if (!nativeRendered || frameMetricsChanged || clearedFallbackImage) {
            emit frameImageChanged();
        }
        if (firstFrame || (generation % 180u) == 0u) {
            debugLog(QString::fromLatin1("frame_update generation=%1 size=%2x%3 stride=%4 first=%5 native=%6")
                     .arg(generation)
                     .arg(width)
                     .arg(height)
                     .arg(stride)
                     .arg(firstFrame ? QLatin1String("true") : QLatin1String("false"))
                     .arg(nativeRendered ? QLatin1String("true") : QLatin1String("false")));
        }
    }

    if (!m_disconnectPending && inputReady()) {
        flushPendingPointerMove(false);
    } else {
        m_pendingPointerMove = false;
    }

    if (state == RDP_CLIENT_STATE_DISCONNECTED || state == RDP_CLIENT_STATE_FAILED) {
        if (rdp_client_try_join(m_client)) {
            const bool closeView = m_viewOpen;
            const bool wasDisconnecting = m_disconnectPending;
            const QString finalStatus = QString::fromUtf8(statusBuffer);
            const bool reconnect = !wasDisconnecting &&
                    shouldReconnectAfterExit(state, finalStatus);
            m_disconnectPending = false;
            m_pollTimer.stop();
            setActive(false);
            resetPointerScrollKeyboardState();
            clearPendingPointerMove();
            resetBackPromptState();
            debugLog(QString::fromLatin1("rdp_session_joined state=%1 status=\"%2\"")
                     .arg(static_cast<int>(state))
                     .arg(finalStatus));
            if (reconnect && scheduleReconnect(finalStatus)) {
                return;
            }
            if (wasDisconnecting) {
                setStatus(QString::fromLatin1("Disconnected"));
            }
            clearFrame();
            setViewOpen(false);
            if (closeView) {
                debugLog(QString::fromLatin1("rdp_session_closed_view state=%1")
                         .arg(static_cast<int>(state)));
                emit closeViewRequested();
            }
        }
    }
}

void RdpController::retryReconnect()
{
    if (!m_reconnectPending) {
        return;
    }

    m_reconnectPending = false;
    if (!m_viewOpen || m_reconnectProfile.isNull()) {
        debugLog(QString::fromLatin1("reconnect_retry_cancelled view_open=%1 profile_set=%2")
                 .arg(m_viewOpen ? QLatin1String("true") : QLatin1String("false"))
                 .arg(m_reconnectProfile.isNull() ? QLatin1String("false") :
                                                     QLatin1String("true")));
        return;
    }

    debugLog(QString::fromLatin1("reconnect_retry_start attempt=%1/%2")
             .arg(m_reconnectAttempts)
             .arg(kReconnectMaxAttempts));
    if (!startConnection(m_reconnectProfile)) {
        setActive(false);
        if (!scheduleReconnect(QString::fromLatin1("Could not restart RDP session"))) {
            setStatus(QString::fromLatin1("Reconnect failed"));
            emit closeViewRequested();
        }
    }
}

void RdpController::setStatus(const QString& status)
{
    if (m_status == status) {
        return;
    }

    m_status = status;
    emit statusChanged();
}

void RdpController::setActive(bool active)
{
    if (m_active == active) {
        return;
    }

    m_active = active;
    emit activeChanged();
}

void RdpController::clearFrame()
{
    const bool hadFrame = m_hasFrame || m_frameImage.isValid();
    m_frameImage.clear();
    m_hasFrame = false;
    m_frameGeneration = 0;
    m_frameWidth = 0;
    m_frameHeight = 0;
    clearPendingPointerMove();
    if (nativeViewReady()) {
        m_nativeView->clearFrame();
    }
    if (m_pointerVisible || m_pointerInitialized) {
        m_pointerInitialized = false;
        m_pointerVisible = false;
        if (nativeViewReady()) {
            m_nativeView->setPointer(0, 0, false);
        }
        emit pointerChanged();
    }
    if (hadFrame) {
        emit frameImageChanged();
    }
}

bool RdpController::inputReady() const
{
    return m_client && m_active && m_hasFrame;
}

void RdpController::logInputIgnored(const QString& source)
{
    if ((m_inputIgnoredLogCounter++ % 24) != 0) {
        return;
    }

    debugLog(QString::fromLatin1("input_ignored_not_ready source=%1 active=%2 has_frame=%3")
             .arg(source)
             .arg(m_active ? QLatin1String("true") : QLatin1String("false"))
             .arg(m_hasFrame ? QLatin1String("true") : QLatin1String("false")));
}

int RdpController::pointerFrameWidth() const
{
    return (m_frameWidth > 0) ? m_frameWidth : m_configWidth;
}

int RdpController::pointerFrameHeight() const
{
    return (m_frameHeight > 0) ? m_frameHeight : m_configHeight;
}

bool RdpController::ensurePointerInitialized()
{
    const int width = pointerFrameWidth();
    const int height = pointerFrameHeight();
    if (width <= 0 || height <= 0) {
        return false;
    }

    if (!m_pointerInitialized) {
        m_pointerXf = static_cast<float>(width - 1) * 0.5f;
        m_pointerYf = static_cast<float>(height - 1) * 0.5f;
        m_pointerX = qBound(0, static_cast<int>(std::floor(m_pointerXf + 0.5f)), width - 1);
        m_pointerY = qBound(0, static_cast<int>(std::floor(m_pointerYf + 0.5f)), height - 1);
        m_pointerInitialized = true;
        m_pointerVisible = true;
        if (nativeViewReady()) {
            m_nativeView->setPointer(m_pointerX, m_pointerY, true);
        }
        emit pointerChanged();
    }

    return true;
}

void RdpController::clearPendingPointerMove()
{
    m_pendingPointerMove = false;
    m_lastPointerMoveMs = 0;
}

void RdpController::resetPointerScrollKeyboardState()
{
    resetPointerGesture();
    resetScreenScroll();
    resetKeyboardState();
}

void RdpController::resetBackPromptState()
{
    m_backPromptDeadlineMs = 0;
    m_lastBackRequestMs = 0;
    m_backPromptTimer.stop();
    emit backPromptChanged();
}

void RdpController::resetReconnectState()
{
    m_reconnectTimer.stop();
    m_reconnectProfile = QVariant();
    m_reconnectAttempts = 0;
    m_reconnectPending = false;
    m_sessionEstablished = false;
}

bool RdpController::scheduleReconnect(const QString& reason)
{
    if (!m_viewOpen || m_reconnectProfile.isNull() ||
            m_reconnectAttempts >= kReconnectMaxAttempts) {
        debugLog(QString::fromLatin1("reconnect_not_scheduled view_open=%1 profile_set=%2 attempts=%3/%4 reason=\"%5\"")
                 .arg(m_viewOpen ? QLatin1String("true") : QLatin1String("false"))
                 .arg(m_reconnectProfile.isNull() ? QLatin1String("false") :
                                                     QLatin1String("true"))
                 .arg(m_reconnectAttempts)
                 .arg(kReconnectMaxAttempts)
                 .arg(reason));
        return false;
    }

    ++m_reconnectAttempts;
    const int delayMs = reconnectDelayMs(m_reconnectAttempts);
    m_reconnectPending = true;
    m_reconnectTimer.start(delayMs);
    setStatus(QString::fromLatin1("Connection lost. Reconnecting %1/%2 in %3s")
              .arg(m_reconnectAttempts)
              .arg(kReconnectMaxAttempts)
              .arg((delayMs + 999) / 1000));
    debugLog(QString::fromLatin1("reconnect_scheduled attempt=%1/%2 delay_ms=%3 reason=\"%4\"")
             .arg(m_reconnectAttempts)
             .arg(kReconnectMaxAttempts)
             .arg(delayMs)
             .arg(reason));
    return true;
}

bool RdpController::shouldReconnectAfterExit(RdpClientState state, const QString& status) const
{
    Q_UNUSED(state);

    if (!m_viewOpen || m_reconnectProfile.isNull() ||
            m_reconnectAttempts >= kReconnectMaxAttempts) {
        return false;
    }

    if (!m_sessionEstablished && !m_hasFrame && m_reconnectAttempts == 0) {
        return false;
    }

    return status != QString::fromLatin1("RemoteApp closed");
}

void RdpController::resetPointerGesture()
{
    m_longPressTimer.stop();
    m_pointerActive = false;
    m_pointerMoved = false;
    m_pointerRightClickSent = false;
    m_touchSymDragCandidate = false;
    m_pointerStartX = 0.0f;
    m_pointerStartY = 0.0f;
    m_pointerLastX = 0.0f;
    m_pointerLastY = 0.0f;
}

void RdpController::setPointerFrame(float x, float y, bool notify)
{
    const int width = pointerFrameWidth();
    const int height = pointerFrameHeight();
    if (width <= 0 || height <= 0) {
        return;
    }

    const int oldX = m_pointerX;
    const int oldY = m_pointerY;
    m_pointerXf = qBound(0.0f, x, static_cast<float>(width - 1));
    m_pointerYf = qBound(0.0f, y, static_cast<float>(height - 1));
    m_pointerX = qBound(0, static_cast<int>(std::floor(m_pointerXf + 0.5f)), width - 1);
    m_pointerY = qBound(0, static_cast<int>(std::floor(m_pointerYf + 0.5f)), height - 1);
    const bool changed = m_pointerX != oldX || m_pointerY != oldY;
    if (nativeViewReady() && changed) {
        m_nativeView->setPointer(m_pointerX, m_pointerY, m_pointerVisible);
    }
    if (notify && changed && !nativeViewReady()) {
        emit pointerChanged();
    }
}

void RdpController::applyPointerDelta(float deltaX, float deltaY)
{
    if (std::fabs(deltaX) < 0.01f && std::fabs(deltaY) < 0.01f) {
        return;
    }

    if (!ensurePointerInitialized()) {
        return;
    }

    setPointerFrame(m_pointerXf + deltaX, m_pointerYf + deltaY, true);
    schedulePointerMove();
}

void RdpController::sendPointerMove()
{
    if (!ensurePointerInitialized()) {
        return;
    }

    unsigned int flags = RDP_MOUSE_MOVE;
    if (m_leftDragActive) {
        flags |= RDP_MOUSE_LEFT_DOWN;
    }

    if (sendMouse(flags, m_pointerX, m_pointerY)) {
        m_pendingPointerMove = false;
        m_lastPointerMoveMs = QDateTime::currentMSecsSinceEpoch();
    }
}

void RdpController::schedulePointerMove()
{
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    if (m_lastPointerMoveMs == 0 ||
            (nowMs - m_lastPointerMoveMs) >= kRemotePointerMoveIntervalMs) {
        sendPointerMove();
    } else {
        m_pendingPointerMove = true;
    }
}

void RdpController::flushPendingPointerMove(bool force)
{
    if (!m_pendingPointerMove) {
        return;
    }

    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    if (!force && m_lastPointerMoveMs != 0 &&
            (nowMs - m_lastPointerMoveMs) < kRemotePointerMoveIntervalMs) {
        return;
    }

    sendPointerMove();
}

bool RdpController::beginLeftDrag()
{
    if (!ensurePointerInitialized()) {
        return false;
    }

    if (m_leftDragActive) {
        return true;
    }

    if (!sendMouse(RDP_MOUSE_LEFT_DOWN, m_pointerX, m_pointerY)) {
        return false;
    }

    m_leftDragActive = true;
    debugLog(QString::fromLatin1("left_drag_begin pointer=%1,%2")
             .arg(m_pointerX)
             .arg(m_pointerY));
    return true;
}

void RdpController::finishLeftDrag(const QString& reason)
{
    if (!m_leftDragActive) {
        m_touchSymDragActive = false;
        m_screenSymDragActive = false;
        return;
    }

    flushPendingPointerMove(true);
    sendMouse(RDP_MOUSE_LEFT_UP, m_pointerX, m_pointerY);
    debugLog(QString::fromLatin1("left_drag_end reason=\"%1\" pointer=%2,%3")
             .arg(reason)
             .arg(m_pointerX)
             .arg(m_pointerY));
    m_leftDragActive = false;
    m_touchSymDragActive = false;
    m_screenSymDragActive = false;
    emitModifierStateIfChanged();
}

void RdpController::sendLeftClick()
{
    if (!ensurePointerInitialized()) {
        return;
    }

    sendMouse(RDP_MOUSE_LEFT_DOWN, m_pointerX, m_pointerY);
    sendMouse(RDP_MOUSE_LEFT_UP, m_pointerX, m_pointerY);
}

void RdpController::sendRightClick()
{
    if (!ensurePointerInitialized()) {
        return;
    }

    sendMouse(RDP_MOUSE_RIGHT_DOWN, m_pointerX, m_pointerY);
    sendMouse(RDP_MOUSE_RIGHT_UP, m_pointerX, m_pointerY);
}

void RdpController::resetScreenScroll()
{
    m_screenScrollActive = false;
    m_screenScrollAccumX = 0.0f;
    m_screenScrollAccumY = 0.0f;
}

bool RdpController::sendWheelSteps(bool horizontal, bool negative, int steps)
{
    bool ok = true;

    if (!inputReady() || steps <= 0 || !ensurePointerInitialized()) {
        if (steps > 0) {
            logInputIgnored(QString::fromLatin1("wheel"));
        }
        return false;
    }

    flushPendingPointerMove(true);
    for (int i = 0; i < steps; ++i) {
        if (!rdp_client_send_wheel(m_client, horizontal, negative,
                                   kTouchpadWheelRotation, m_pointerX, m_pointerY)) {
            ok = false;
            setStatus(QString::fromLatin1("Input queue busy"));
            break;
        }
    }

    if ((m_wheelLogCounter++ % 32) == 0) {
        debugLog(QString::fromLatin1("screen_scroll_wheel axis=%1 negative=%2 steps=%3 pointer=%4,%5")
                 .arg(horizontal ? QLatin1String("horizontal") : QLatin1String("vertical"))
                 .arg(negative ? QLatin1String("true") : QLatin1String("false"))
                 .arg(steps)
                 .arg(m_pointerX)
                 .arg(m_pointerY));
    }
    return ok;
}

bool RdpController::mapKeyToScancode(int key, unsigned int* scancode, bool* extended) const
{
    if (!scancode || !extended) {
        return false;
    }

    *extended = false;
    switch (key) {
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case '\r':
    case '\n':
        *scancode = RDP_KEY_SCANCODE_RETURN;
        return true;
    case Qt::Key_Tab:
    case '\t':
        *scancode = RDP_KEY_SCANCODE_TAB;
        return true;
    case Qt::Key_Backspace:
    case 8:
    case 127:
        *scancode = RDP_KEY_SCANCODE_BACKSPACE;
        return true;
    case Qt::Key_Escape:
    case 27:
        *scancode = RDP_KEY_SCANCODE_ESCAPE;
        return true;
    case Qt::Key_Insert:
        *scancode = RDP_KEY_SCANCODE_INSERT;
        *extended = true;
        return true;
    case Qt::Key_Delete:
        *scancode = RDP_KEY_SCANCODE_DELETE;
        *extended = true;
        return true;
    case Qt::Key_Home:
        *scancode = RDP_KEY_SCANCODE_HOME;
        *extended = true;
        return true;
    case Qt::Key_End:
        *scancode = RDP_KEY_SCANCODE_END;
        *extended = true;
        return true;
    case Qt::Key_PageUp:
        *scancode = RDP_KEY_SCANCODE_PAGE_UP;
        *extended = true;
        return true;
    case Qt::Key_PageDown:
        *scancode = RDP_KEY_SCANCODE_PAGE_DOWN;
        *extended = true;
        return true;
    case Qt::Key_Left:
        *scancode = RDP_KEY_SCANCODE_ARROW_LEFT;
        *extended = true;
        return true;
    case Qt::Key_Right:
        *scancode = RDP_KEY_SCANCODE_ARROW_RIGHT;
        *extended = true;
        return true;
    case Qt::Key_Up:
        *scancode = RDP_KEY_SCANCODE_ARROW_UP;
        *extended = true;
        return true;
    case Qt::Key_Down:
        *scancode = RDP_KEY_SCANCODE_ARROW_DOWN;
        *extended = true;
        return true;
    default:
        break;
    }

    if (key >= Qt::Key_F1 && key <= Qt::Key_F12) {
        *scancode = 0x3Bu + static_cast<unsigned int>(key - Qt::Key_F1);
        return true;
    }

    return false;
}

bool RdpController::asciiKeyToScancode(int key, unsigned int* scancode, bool* shift) const
{
    if (!scancode || !shift) {
        return false;
    }

    *shift = false;
    if (key >= 'A' && key <= 'Z') {
        *shift = true;
        key += ('a' - 'A');
    }

    if (key >= 'a' && key <= 'z') {
        static const unsigned int letterScancodes[26] = {
            0x1Eu, 0x30u, 0x2Eu, 0x20u, 0x12u, 0x21u, 0x22u, 0x23u, 0x17u,
            0x24u, 0x25u, 0x26u, 0x32u, 0x31u, 0x18u, 0x19u, 0x10u, 0x13u,
            0x1Fu, 0x14u, 0x16u, 0x2Fu, 0x11u, 0x2Du, 0x15u, 0x2Cu
        };
        *scancode = letterScancodes[key - 'a'];
        return true;
    }

    switch (key) {
    case '1': *scancode = 0x02u; return true;
    case '2': *scancode = 0x03u; return true;
    case '3': *scancode = 0x04u; return true;
    case '4': *scancode = 0x05u; return true;
    case '5': *scancode = 0x06u; return true;
    case '6': *scancode = 0x07u; return true;
    case '7': *scancode = 0x08u; return true;
    case '8': *scancode = 0x09u; return true;
    case '9': *scancode = 0x0Au; return true;
    case '0': *scancode = 0x0Bu; return true;
    case '!': *scancode = 0x02u; *shift = true; return true;
    case '@': *scancode = 0x03u; *shift = true; return true;
    case '#': *scancode = 0x04u; *shift = true; return true;
    case '$': *scancode = 0x05u; *shift = true; return true;
    case '%': *scancode = 0x06u; *shift = true; return true;
    case '^': *scancode = 0x07u; *shift = true; return true;
    case '&': *scancode = 0x08u; *shift = true; return true;
    case '*': *scancode = 0x09u; *shift = true; return true;
    case '(': *scancode = 0x0Au; *shift = true; return true;
    case ')': *scancode = 0x0Bu; *shift = true; return true;
    case ' ': *scancode = 0x39u; return true;
    case '-': *scancode = 0x0Cu; return true;
    case '_': *scancode = 0x0Cu; *shift = true; return true;
    case '=': *scancode = 0x0Du; return true;
    case '+': *scancode = 0x0Du; *shift = true; return true;
    case '[': *scancode = 0x1Au; return true;
    case '{': *scancode = 0x1Au; *shift = true; return true;
    case ']': *scancode = 0x1Bu; return true;
    case '}': *scancode = 0x1Bu; *shift = true; return true;
    case '\\': *scancode = 0x2Bu; return true;
    case '|': *scancode = 0x2Bu; *shift = true; return true;
    case ';': *scancode = 0x27u; return true;
    case ':': *scancode = 0x27u; *shift = true; return true;
    case '\'': *scancode = 0x28u; return true;
    case '"': *scancode = 0x28u; *shift = true; return true;
    case '`': *scancode = 0x29u; return true;
    case '~': *scancode = 0x29u; *shift = true; return true;
    case ',': *scancode = 0x33u; return true;
    case '<': *scancode = 0x33u; *shift = true; return true;
    case '.': *scancode = 0x34u; return true;
    case '>': *scancode = 0x34u; *shift = true; return true;
    case '/': *scancode = 0x35u; return true;
    case '?': *scancode = 0x35u; *shift = true; return true;
    default:
        break;
    }

    return false;
}

bool RdpController::sendScancode(unsigned int scancode, bool extended)
{
    if (!inputReady()) {
        logInputIgnored(QString::fromLatin1("scancode"));
        return false;
    }

    if (!rdp_client_send_scancode(m_client, scancode, extended)) {
        setStatus(QString::fromLatin1("Input queue busy"));
        return false;
    }

    return true;
}

bool RdpController::sendAsciiKey(int key)
{
    unsigned int scancode = 0;
    bool shift = false;
    bool ok = true;

    if (!asciiKeyToScancode(key, &scancode, &shift)) {
        return false;
    }

    if (shift) {
        ok = rdp_client_send_scancode_event(m_client, RDP_KEY_SCANCODE_LEFT_SHIFT, false, true);
    }
    if (ok) {
        ok = sendScancode(scancode, false);
    }
    if (shift) {
        const bool releaseOk =
                rdp_client_send_scancode_event(m_client, RDP_KEY_SCANCODE_LEFT_SHIFT, false, false);
        ok = releaseOk && ok;
    }

    if (!ok) {
        setStatus(QString::fromLatin1("Input queue busy"));
    }

    return ok;
}

bool RdpController::debugLoggingEnabled() const
{
    return true;
}

void RdpController::debugLog(const QString& message) const
{
    if (!debugLoggingEnabled()) {
        return;
    }

    QDir dir(QString::fromLatin1(kLogDir));
    if (!dir.exists() && !dir.mkpath(QLatin1String("."))) {
        return;
    }

    QFile file(dir.filePath(QString::fromLatin1(kLogFile)));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        return;
    }

    QTextStream stream(&file);
    stream << QDateTime::currentDateTime().toString(QLatin1String("yyyy-MM-dd hh:mm:ss"))
           << QLatin1String(" ")
           << message
           << QLatin1String("\n");
}

bool RdpController::mapViewPoint(float localX, float localY, float viewWidth, float viewHeight,
                                 int* frameX, int* frameY) const
{
    const int targetWidth = (m_frameWidth > 0) ? m_frameWidth : m_configWidth;
    const int targetHeight = (m_frameHeight > 0) ? m_frameHeight : m_configHeight;
    if (!frameX || !frameY || targetWidth <= 0 || targetHeight <= 0 ||
            viewWidth <= 0.0f || viewHeight <= 0.0f) {
        return false;
    }

    const double frameAspect = static_cast<double>(targetWidth) / static_cast<double>(targetHeight);
    const double viewAspect = static_cast<double>(viewWidth) / static_cast<double>(viewHeight);
    double imageWidth = viewWidth;
    double imageHeight = viewHeight;
    double offsetX = 0.0;
    double offsetY = 0.0;

    if (viewAspect > frameAspect) {
        imageHeight = viewHeight;
        imageWidth = imageHeight * frameAspect;
        offsetX = (viewWidth - imageWidth) * 0.5;
    } else {
        imageWidth = viewWidth;
        imageHeight = imageWidth / frameAspect;
        offsetY = (viewHeight - imageHeight) * 0.5;
    }

    const double clampedX = qBound(0.0, (static_cast<double>(localX) - offsetX) / imageWidth, 1.0);
    const double clampedY = qBound(0.0, (static_cast<double>(localY) - offsetY) / imageHeight, 1.0);
    *frameX = qBound(0, static_cast<int>(std::floor(clampedX * (targetWidth - 1) + 0.5)), targetWidth - 1);
    *frameY = qBound(0, static_cast<int>(std::floor(clampedY * (targetHeight - 1) + 0.5)), targetHeight - 1);
    return true;
}

bool RdpController::sendMouse(unsigned int flags, int x, int y)
{
    if (!inputReady()) {
        logInputIgnored(QString::fromLatin1("mouse"));
        return false;
    }

    const bool ok = rdp_client_send_mouse(m_client, flags, x, y);
    if (!ok) {
        debugLog(QString::fromLatin1("mouse_enqueue_failed flags=0x%1 pointer=%2,%3")
                 .arg(flags, 0, 16)
                 .arg(x)
                 .arg(y));
    }
    return ok;
}
