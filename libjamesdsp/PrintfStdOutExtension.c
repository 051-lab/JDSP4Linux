#include "PrintfStdOutExtension.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static stdOutHandler _printfStdOutHandlerPtr = 0;
static void* _printfStdOutHandlerUserPtr = 0;

static char* formatMessage(const char* format, va_list args)
{
    va_list countArgs;
    va_copy(countArgs, args);
    int size = vsnprintf(NULL, 0, format, countArgs);
    va_end(countArgs);
    if(size < 0)
        return NULL;

    char* output = (char*)malloc((size_t)size + 1);
    if(output == NULL)
        return NULL;

    vsnprintf(output, (size_t)size + 1, format, args);
    return output;
}

int redirected_printf(const char * format, ...) {
    va_list ap;
    va_start(ap, format);
    char* outstr = formatMessage(format, ap);
    va_end(ap);
    if(outstr == NULL)
        return -1;

    int result = (int)strlen(outstr);

    if(_printfStdOutHandlerPtr != 0)
    {
        _printfStdOutHandlerPtr(outstr, _printfStdOutHandlerUserPtr);
    }

    free(outstr);
    return result;
}

void __android_log_print(int severity, const char* tag, const char* msg, ...) {
    (void)severity;
    va_list ap;
    va_start(ap, msg);
    char* body = formatMessage(msg, ap);
    va_end(ap);
    if(body == NULL)
        return;

    size_t size = strlen(tag) + strlen(body) + 3;
    char* output = (char*)malloc(size);
    if(output != NULL)
    {
        snprintf(output, size, "%s: %s", tag, body);
        if(_printfStdOutHandlerPtr != 0)
        {
            _printfStdOutHandlerPtr(output, _printfStdOutHandlerUserPtr);
        }
        free(output);
    }
    free(body);
}

void setPrintfStdOutHandler(stdOutHandler funcPtr, void* userData)
{
    _printfStdOutHandlerPtr = funcPtr;
    _printfStdOutHandlerUserPtr = userData;
}

int isPrintfStdOutHandlerSet()
{
    return _printfStdOutHandlerPtr != 0;
}
