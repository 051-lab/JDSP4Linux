/* Downstream JamesDSP compiler-global policy. Does not guard VM execution. */
#include "compilerGate.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#ifdef _WIN32
#include <windows.h>
static INIT_ONCE compilerOnce=INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION compilerMutex;
static BOOL CALLBACK initializeCompilerMutex(PINIT_ONCE once,PVOID parameter,PVOID *context)
{
    (void)once; (void)parameter; (void)context;
    return InitializeCriticalSectionEx(&compilerMutex,0,0);
}
#else
#include <errno.h>
#include <pthread.h>
static pthread_mutex_t compilerMutex=PTHREAD_MUTEX_INITIALIZER;
#endif
static _Thread_local unsigned int compilerDepth;
#ifdef JDSP_TEST_HOOKS
static void (*compilerObserver)(int entered,void *context);
static void *compilerObserverContext;
void JDSPCompilerGateSetObserverForTests(void (*observer)(int,void *),void *context)
{ compilerObserver=observer; compilerObserverContext=context; }
static void notifyObserver(int entered)
{ if(compilerObserver) compilerObserver(entered,compilerObserverContext); }
#else
#define notifyObserver(entered) ((void)0)
#endif
static void compilerGateFatal(const char *operation)
{
    fprintf(stderr,"JamesDSP compiler gate: %s failed\n",operation);
    abort();
}
#ifdef _WIN32
static void ensureCompilerMutex(void)
{
    if(!InitOnceExecuteOnce(&compilerOnce,initializeCompilerMutex,NULL,NULL))
        compilerGateFatal("initialization");
}
#endif
void JDSPCompilerGateEnter(void)
{
    if(compilerDepth==UINT_MAX) compilerGateFatal("nesting overflow");
    if(compilerDepth) { compilerDepth++; return; }
#ifdef _WIN32
    ensureCompilerMutex(); EnterCriticalSection(&compilerMutex);
#else
    if(pthread_mutex_lock(&compilerMutex)) compilerGateFatal("lock");
#endif
    compilerDepth=1;
    notifyObserver(1);
}
void JDSPCompilerGateLeave(void)
{
    if(!compilerDepth) compilerGateFatal("unbalanced leave");
    if(compilerDepth>1) { compilerDepth--; return; }
    notifyObserver(0);
    compilerDepth=0;
#ifdef _WIN32
    LeaveCriticalSection(&compilerMutex);
#else
    if(pthread_mutex_unlock(&compilerMutex)) compilerGateFatal("unlock");
#endif
}
#ifdef JDSP_TEST_HOOKS
int JDSPCompilerGateTryEnterForTests(void)
{
    if(compilerDepth) { JDSPCompilerGateEnter(); return 1; }
#ifdef _WIN32
    ensureCompilerMutex();
    if(!TryEnterCriticalSection(&compilerMutex)) return 0;
#else
    int status=pthread_mutex_trylock(&compilerMutex);
    if(status==EBUSY) return 0;
    if(status) compilerGateFatal("try lock");
#endif
    compilerDepth=1;
    notifyObserver(1);
    return 1;
}
#endif
void NSEEL_HOSTSTUB_EnterMutex(void) { JDSPCompilerGateEnter(); }
void NSEEL_HOSTSTUB_LeaveMutex(void) { JDSPCompilerGateLeave(); }
