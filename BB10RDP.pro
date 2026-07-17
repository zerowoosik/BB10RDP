APP_NAME = BB10RDP

CONFIG += qt warn_on cascades10

FREERDP_INSTALL = $$quote($$PWD/../freerdp-bb10-prefix)
isEmpty(QNX_TARGET) {
    QNX_TARGET = C:/bbndk_api/target_10_3_1_995/qnx6
}

DEFINES += WITH_FREERDP USING_GL20
INCLUDEPATH += \
    $$quote($$QNX_TARGET/usr/include/freetype2) \
    $$quote($$FREERDP_INSTALL/include/freerdp3) \
    $$quote($$FREERDP_INSTALL/include/winpr3) \
    $$quote($$QNX_TARGET/../target-override/usr/include)

QMAKE_CFLAGS += -Wc,-std=gnu99
LIBS += \
    -L$$quote($$QNX_TARGET/../target-override/armle-v7/lib) \
    -L$$quote($$QNX_TARGET/../target-override/armle-v7/usr/lib) \
    $$quote($$FREERDP_INSTALL/lib/libfreerdp-client3.so) \
    $$quote($$FREERDP_INSTALL/lib/libfreerdp3.so) \
    $$quote($$FREERDP_INSTALL/lib/libwinpr3.so) \
    -lssl \
    -lcrypto \
    -lz \
    -lpng \
    -lasound \
    -lsocket \
    -lEGL \
    -lGLESv2 \
    -lscreen \
    -lfreetype \
    -lbbsystem \
    -lbb

include(config.pri)
