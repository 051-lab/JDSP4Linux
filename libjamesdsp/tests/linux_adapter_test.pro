TEMPLATE = app
TARGET = linux_adapter_test
CONFIG += console c11
CONFIG -= app_bundle
QT -= gui widgets
isEmpty(DSP_LIB_DIR): error("DSP_LIB_DIR required for actual Linux archive")
isEmpty(JDSP_SHARED_SOURCE_REPO): error("shared runtime verification requires JDSP_SHARED_SOURCE_REPO")
!system(python3 $$shell_quote($$PWD/../tools/shared_runtime_import.py) verify --linux-root $$shell_quote($$clean_path($$PWD/../..)) --source-repo $$shell_quote($$JDSP_SHARED_SOURCE_REPO)): error("shared runtime verification failed")
INCLUDEPATH += $$PWD/../subtree/Main/libjamesdsp/jni/jamesdsp/jdsp $$PWD/..
SOURCES += $$PWD/linux_adapter_test.c
LIBS += -L$$DSP_LIB_DIR -llibjamesdsp -lm -ldl -lpthread
PRE_TARGETDEPS += $$DSP_LIB_DIR/liblibjamesdsp.a
QMAKE_CFLAGS += -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -fno-fast-math -fno-finite-math-only
QMAKE_CFLAGS_DEBUG += -fno-fast-math -fno-finite-math-only
QMAKE_CFLAGS_RELEASE += -fno-fast-math -fno-finite-math-only
QMAKE_LFLAGS += -fsanitize=address,undefined
# Explicit checks in this test must remain effective under NDEBUG.
DEFINES += NDEBUG

QMAKE_LFLAGS += -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=pthread_mutex_lock
