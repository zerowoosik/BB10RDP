#ifndef NATIVERDPVIEW_HPP_
#define NATIVERDPVIEW_HPP_

#include <QObject>
#include <QString>
#include <QByteArray>
#include <QtGlobal>

#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <screen/screen.h>

class NativeRdpInputBridge;
class ProfileStore;
class RdpController;
typedef struct font_t font_t;

class NativeRdpView : public QObject
{
public:
    explicit NativeRdpView(QObject* parent = 0);
    virtual ~NativeRdpView();

    bool createWindow(const QString& windowGroup, const QString& windowId,
                      int width, int height);
    void destroyWindow();
    bool isReady() const;
    QString lastError() const;

    bool updateFrame(const unsigned char* pixels, int width, int height,
                     int stride, unsigned int generation);
    void clearFrame();
    void setPointer(int x, int y, bool visible);
    void setModifiers(bool shift, bool sym, bool alt, char lastIndicator);
    void setInputTarget(RdpController* controller, ProfileStore* store);
    void setInputBridgeEnabled(bool enabled);
    bool render();

private:
    struct Rect
    {
        float x;
        float y;
        float w;
        float h;
    };

    bool fail(const QString& message);
    bool failAndDestroy(const QString& message);
    bool initializeEgl(int width, int height);
    bool initializeGlResources();
    GLuint compileShader(GLenum type, const char* source);
    GLuint createProgram(const char* vertexSource, const char* fragmentSource);
    bool uploadFrameIfNeeded();
    void querySurfaceSize(int* width, int* height) const;
    Rect calculateViewport(int surfaceWidth, int surfaceHeight) const;
    void drawTexture(const Rect& viewport, int surfaceWidth, int surfaceHeight);
    void drawPointer(const Rect& viewport, int surfaceWidth, int surfaceHeight);
    void drawModifierOverlay(int surfaceWidth, int surfaceHeight);
    void drawModifierIndicator(const Rect& box, char label,
                               int surfaceWidth, int surfaceHeight);
    void drawModifierIndicatorText(const Rect& box, const char* text,
                                   int surfaceWidth, int surfaceHeight);
    void drawShiftIndicatorArrow(const Rect& box,
                                 int surfaceWidth, int surfaceHeight);
    bool ensureModifierFont();
    void drawRect(const Rect& rect, float r, float g, float b, float a,
                  int surfaceWidth, int surfaceHeight);
    void toNdc(float x, float y, int surfaceWidth, int surfaceHeight,
               GLfloat* outX, GLfloat* outY) const;

    screen_context_t m_screenContext;
    screen_window_t m_screenWindow;
    NativeRdpInputBridge* m_inputBridge;
    RdpController* m_inputController;
    ProfileStore* m_inputStore;
    bool m_inputBridgeEnabled;
    bool m_eventsRequested;
    EGLDisplay m_eglDisplay;
    EGLConfig m_eglConfig;
    EGLContext m_eglContext;
    EGLSurface m_eglSurface;

    GLuint m_texture;
    GLuint m_textureProgram;
    GLint m_texturePositionLoc;
    GLint m_textureCoordLoc;
    GLint m_textureSamplerLoc;
    GLuint m_rectProgram;
    GLint m_rectPositionLoc;
    GLint m_rectColorLoc;

    QByteArray m_framePixels;
    int m_frameWidth;
    int m_frameHeight;
    int m_textureWidth;
    int m_textureHeight;
    unsigned int m_uploadedGeneration;
    unsigned int m_pendingGeneration;
    bool m_frameDirty;
    bool m_hasFrame;
    bool m_ready;
    qint64 m_lastRenderMs;
    QString m_lastError;

    int m_pointerX;
    int m_pointerY;
    bool m_pointerVisible;
    bool m_modifierShiftVisible;
    bool m_modifierSymVisible;
    bool m_modifierAltVisible;
    char m_modifierIndicatorLast;
    font_t* m_modifierFont;
};

#endif
