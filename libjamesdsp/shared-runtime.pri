# Generated source is verified against Git objects; builds never regenerate it.
isEmpty(JDSP_SHARED_SOURCE_REPO): error("shared runtime verification requires JDSP_SHARED_SOURCE_REPO")
SHARED_VERIFY_COMMAND = python3 $$shell_quote($$PWD/tools/shared_runtime_import.py) verify --linux-root $$shell_quote($$clean_path($$PWD/..)) --source-repo $$shell_quote($$JDSP_SHARED_SOURCE_REPO)
!system($$SHARED_VERIFY_COMMAND): error("shared runtime verification failed")

SOURCES += $$BASEPATH/Effects/liveprogBank.c \
           $$BASEPATH/Effects/liveprogRuntime.c \
           $$BASEPATH/Effects/liveprogSourceInternal.c \
           $$BASEPATH/Effects/eel2/compilerGate.c
HEADERS += $$BASEPATH/Effects/liveprogBank.h \
           $$BASEPATH/Effects/liveprogRuntime.h \
           $$BASEPATH/Effects/liveprogDiagnostic.h \
           $$BASEPATH/Effects/liveprogProgramInternal.h \
           $$BASEPATH/Effects/liveprogSourceInternal.h \
           $$BASEPATH/Effects/eel2/compilerGate.h \
           $$BASEPATH/Effects/eel2/eel_bytecode_access.h

shared_runtime_verify.target = shared_runtime_verify
shared_runtime_verify.CONFIG += phony
shared_runtime_verify.commands = $$SHARED_VERIFY_COMMAND
# Order-only prerequisites force one verification before every compilation,
# including parallel make, without recompiling unchanged objects every time.
shared_runtime_objects.target = $(OBJECTS)
shared_runtime_objects.depends = | shared_runtime_verify
QMAKE_EXTRA_TARGETS += shared_runtime_verify shared_runtime_objects
PRE_TARGETDEPS += shared_runtime_verify
# qmake's mode flags follow QMAKE_CFLAGS, so append to each mode as well.
QMAKE_CFLAGS += -fno-fast-math -fno-finite-math-only
QMAKE_CFLAGS_DEBUG += -fno-fast-math -fno-finite-math-only
QMAKE_CFLAGS_RELEASE += -fno-fast-math -fno-finite-math-only
