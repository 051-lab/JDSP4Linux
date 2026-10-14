# Actual backend services and callbacks; replace only the application entry point.
include(src.pro)
SOURCES -= main.cpp
SOURCES += $$PWD/tests/backend_validation_test.cpp
TARGET = backend_validation_test
isEmpty(DSP_LIB_DIR): error("DSP_LIB_DIR requires the qualified ordinary archive")
LIBS -= -L$$OUT_PWD/../libjamesdsp -llibjamesdsp
LIBS += -L$$DSP_LIB_DIR -llibjamesdsp
PRE_TARGETDEPS -= $$OUT_PWD/../libjamesdsp/liblibjamesdsp.a
PRE_TARGETDEPS += $$DSP_LIB_DIR/liblibjamesdsp.a
QMAKE_CFLAGS += -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -fno-fast-math -fno-finite-math-only
QMAKE_CXXFLAGS += -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -fno-fast-math -fno-finite-math-only
QMAKE_CXXFLAGS_RELEASE += -fno-fast-math -fno-finite-math-only
QMAKE_LFLAGS += -fsanitize=address,undefined
