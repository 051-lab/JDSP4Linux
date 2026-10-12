#include "liveprogBank.h"
#include "liveprogProgramInternal.h"
#include "liveprogSourceInternal.h"
#include "eel2/eelCommon.h"
#include <ctype.h>
#include <math.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct LiveProgParameterOverride LiveProgParameterOverride;
typedef struct
{
    LiveProgParameterOverride *hostOverrides;
	NSEEL_VMCTX vm;
	NSEEL_CODEHANDLE codehandleInit, codehandleSlider, codehandleBlock, codehandleProcess;
	float *vmFs, *samplesBlock, *input1, *input2;
	int compileSucessfully;
    int enabled;
} LiveProg;

struct LiveProgBank { unsigned int slotCount; float effectiveRate; LiveProg *slots; };
struct LiveProgPreparedProgram { LiveProg state; float rate; };

/* Each compiled program owns its accepted host values. */
struct LiveProgParameterOverride
{
    struct LiveProgParameterOverride *next;
    float value;
    char name[];
};
#ifdef JDSP_TEST_HOOKS
static _Thread_local LiveProgLifecycleObserverForTests lifecycleObserver;
static _Thread_local void *lifecycleObserverOpaque;
void LiveProgProgramSetLifecycleObserverForTests(LiveProgLifecycleObserverForTests observer,void *opaque)
{ lifecycleObserver=observer;lifecycleObserverOpaque=opaque; }
static void lifecycleObserved(unsigned int slot,const char *event)
{ if(lifecycleObserver) lifecycleObserver(slot,event,lifecycleObserverOpaque); }
#define LIFECYCLE_OBSERVED(slot,event) lifecycleObserved(slot,event)
static _Thread_local int liveProgFailOverrideAllocation;
static _Thread_local unsigned int liveProgFailAfterSections=UINT_MAX;
void LiveProgProgramFailAfterSectionsForTests(unsigned int completed)
{ liveProgFailAfterSections=completed; }
void LiveProgFailNextOverrideAllocationForTests(void)
{
    liveProgFailOverrideAllocation = 1;
}
#endif

#ifndef JDSP_TEST_HOOKS
#define LIFECYCLE_OBSERVED(slot,event) ((void)0)
#endif

static char *LiveProgCopySection(const LiveProgSourceSection *section)
{
	if (!section->present || !section->hasCode)
		return 0;
	char *copy = (char*)calloc(section->length + 1, sizeof(char));
	if (copy && section->length)
		memcpy(copy, section->start, section->length);
	return copy;
}

static void LiveProgClearCode(LiveProg *pg)
{
	if (pg->codehandleProcess)
		NSEEL_code_free(pg->codehandleProcess);
	if (pg->codehandleBlock)
		NSEEL_code_free(pg->codehandleBlock);
	if (pg->codehandleSlider)
		NSEEL_code_free(pg->codehandleSlider);
	if (pg->codehandleInit)
		NSEEL_code_free(pg->codehandleInit);
	pg->codehandleInit = 0;
	pg->codehandleSlider = 0;
	pg->codehandleBlock = 0;
	pg->codehandleProcess = 0;
}

static void LiveProgDestroyState(LiveProg *pg)
{
    LiveProgParameterOverride *node = pg->hostOverrides;
    while (node)
    {
        LiveProgParameterOverride *next = node->next;
        free(node);
        node = next;
    }
	if (pg->vm)
	{
		LiveProgClearCode(pg);
		NSEEL_VM_free(pg->vm);
	}
	memset(pg, 0, sizeof(*pg));
}

static int LiveProgInitializeState(LiveProg *pg, float sampleRate)
{
	memset(pg, 0, sizeof(*pg));

	pg->vm = NSEEL_VM_alloc();
	if (!pg->vm)
		return 0;
	pg->vmFs = NSEEL_VM_regvar(pg->vm, "srate");
	pg->samplesBlock = NSEEL_VM_regvar(pg->vm, "samplesblock");
	pg->input1 = NSEEL_VM_regvar(pg->vm, "spl0");
	pg->input2 = NSEEL_VM_regvar(pg->vm, "spl1");
	if (!pg->vmFs || !pg->samplesBlock || !pg->input1 || !pg->input2)
	{
		LiveProgDestroyState(pg);
		return 0;
	}
	*pg->vmFs = sampleRate;
	*pg->samplesBlock = 0;
	return 1;
}

static int LiveProgLoadCode(LiveProg *pg, float sampleRate, const char *codeTextInit, const char *codeTextSlider,
	const char *codeTextBlock, const char *codeTextProcess,unsigned int failAfter)
{
    unsigned int completed=0;
    if(failAfter==0) return -7;
	pg->compileSucessfully = 0;
	compileContext *ctx = (compileContext*)pg->vm;
	LiveProgClearCode(pg);
	NSEEL_VM_freevars(pg->vm);
	NSEEL_init_memRegion(pg->vm);
	memset(ctx->ram_state, 0, sizeof(ctx->ram_state));
	pg->vmFs = NSEEL_VM_regvar(pg->vm, "srate");
	pg->samplesBlock = NSEEL_VM_regvar(pg->vm, "samplesblock");
	pg->input1 = NSEEL_VM_regvar(pg->vm, "spl0");
	pg->input2 = NSEEL_VM_regvar(pg->vm, "spl1");
	if (!pg->vmFs || !pg->samplesBlock || !pg->input1 || !pg->input2)
		return -7;
	*pg->vmFs = sampleRate;
	*pg->samplesBlock = 0;
	ctx->functions_common = 0;

	if (codeTextInit && *codeTextInit)
	{
		pg->codehandleInit = NSEEL_code_compile_ex(pg->vm, codeTextInit, 0,
			NSEEL_CODE_COMPILE_FLAG_COMMONFUNCS | NSEEL_CODE_COMPILE_FLAG_COMMONFUNCS_RESET);
		if (!pg->codehandleInit)
			return -1;
        if(++completed==failAfter) return -7;
	}
	if (codeTextSlider && *codeTextSlider)
	{
		pg->codehandleSlider = NSEEL_code_compile(pg->vm, codeTextSlider, 0);
		if (!pg->codehandleSlider)
			return -4;
        if(++completed==failAfter) return -7;
	}
	if (codeTextBlock && *codeTextBlock)
	{
		pg->codehandleBlock = NSEEL_code_compile(pg->vm, codeTextBlock, 0);
		if (!pg->codehandleBlock)
			return -5;
        if(++completed==failAfter) return -7;
	}
	pg->codehandleProcess = NSEEL_code_compile(pg->vm, codeTextProcess, 0);
	if (!pg->codehandleProcess)
		return -3;
    if(++completed==failAfter) return -7;

	if (pg->codehandleInit) {
		NSEEL_code_execute(pg->codehandleInit);
        LIFECYCLE_OBSERVED(UINT_MAX,"init");
    }
	if (pg->codehandleSlider) {
		NSEEL_code_execute(pg->codehandleSlider);
        LIFECYCLE_OBSERVED(UINT_MAX,"slider");
    }
	pg->compileSucessfully = 1;
	return 1;
}

const char* checkErrorCode(int errCode)
{
	switch (errCode)
	{
	case -1:
		return "Syntax error at @init section";
	case -2:
		return "@sample section not found";
	case -3:
		return "Syntax error at @sample section";
	case -4:
		return "Syntax error at @slider section";
	case -5:
		return "Syntax error at @block section";
	case -6:
		return "Duplicate LiveProg section";
	case -8:
		return "Unsupported or malformed LiveProg section";
	case -7:
		return "Failed to allocate LiveProg source sections";
	case LIVEPROG_LOAD_INVALID_ARGUMENT:
		return "Invalid LiveProg bank, slot or source";
	default:
		return "No syntax errors detected";
	}
}

static const char *LiveProgStaticFunctionValidator(const char *name,void *user)
{
    (void)user;
    const char *tail=strrchr(name,'.');
    if(tail) name=tail+1;
    static const char *denied[]={"eval","evalFile","ThreadInit","ThreadCreate",
        "ThreadJoin","ThreadMutexLock","ThreadMutexUnlock"};
    for(size_t i=0;i<sizeof(denied)/sizeof(denied[0]);i++)
        if(!stricmp(name,denied[i])) return "Not permitted by static/no-worker profile";
    return NULL;
}

void LiveProgProgramDestroy(LiveProgPreparedProgram *program)
{
    if(!program) return;
    LiveProgDestroyState(&program->state);
    free(program);
}

static void diagnosticSet(LiveProgDiagnostic *d,int result,LiveProgDiagnosticKind kind,
    LiveProgSection section,size_t sourceLine,size_t sectionLine,const char *message)
{
    if(!d) return;
    memset(d,0,sizeof(*d));d->kind=kind;d->section=section;d->loadResult=result;
    d->sourceLine=sourceLine;d->sectionLine=sectionLine;
    if(message) snprintf(d->message,sizeof(d->message),"%s",message);
}
int LiveProgProgramPrepareWithDiagnostic(float rate,const char *source,int restricted,
    LiveProgPreparedProgram **out,LiveProgDiagnostic *diagnostic)
{
    unsigned int failAfter=UINT_MAX;
#ifdef JDSP_TEST_HOOKS
    failAfter=liveProgFailAfterSections;liveProgFailAfterSections=UINT_MAX;
#endif
    if(!out || *out || !source || !isfinite(rate) || rate<=0 || (restricted!=0 && restricted!=1)) {
        diagnosticSet(diagnostic,-9,LIVEPROG_DIAGNOSTIC_INVALID_ARGUMENT,LIVEPROG_SECTION_NONE,0,0,"Invalid LiveProg bank, slot or source");
        return LIVEPROG_LOAD_INVALID_ARGUMENT;
    }
    LiveProgSourceSection sections[LIVEPROG_SOURCE_SECTION_COUNT];
    LiveProgDiagnostic local;
    int result=LiveProgSourceParse(source,sections,&local);
    char *codeText[LIVEPROG_SOURCE_SECTION_COUNT]={0};
    LiveProgPreparedProgram *candidate=NULL;
    if(result>0 && !sections[3].hasCode) {
        result=-3;diagnosticSet(&local,result,LIVEPROG_DIAGNOSTIC_COMPILE,LIVEPROG_SECTION_SAMPLE,sections[3].markerLine,0,"Empty @sample section");
    }
    if(result>0) {
        for(int i=0;i<LIVEPROG_SOURCE_SECTION_COUNT;i++) {
            codeText[i]=LiveProgCopySection(&sections[i]);
            if(sections[i].present && sections[i].hasCode && !codeText[i]) { result=-7;break; }
        }
        if(result>0) {
            candidate=calloc(1,sizeof(*candidate));
            if(!candidate || !LiveProgInitializeState(&candidate->state,rate)) result=-7;
            else {
                candidate->rate=rate;
                if(restricted) NSEEL_VM_SetFunctionValidator(candidate->state.vm,LiveProgStaticFunctionValidator,NULL);
                result=LiveProgLoadCode(&candidate->state,rate,codeText[0],codeText[1],codeText[2],codeText[3],failAfter);
                if(result<0 && result!=-7) {
                    int index=result==-1?0:result==-4?1:result==-5?2:3;
                    int32_t relative=NSEEL_code_geterror_line(candidate->state.vm);
                    size_t span=1;for(size_t n=0;n<sections[index].length;n++)if(sections[index].start[n]=='\n')span++;
                    size_t sectionLine=relative>0 && (size_t)relative<=span?(size_t)relative:0;
                    size_t sourceLine=sectionLine?sections[index].bodyLine+sectionLine-1:0;
                    const char *message=NSEEL_code_getcodeerror(candidate->state.vm);
                    diagnosticSet(&local,result,LIVEPROG_DIAGNOSTIC_COMPILE,(LiveProgSection)(index+1),sourceLine,sectionLine,message?message:checkErrorCode(result));
                }
            }
        }
    }
    if(result==-7) diagnosticSet(&local,result,LIVEPROG_DIAGNOSTIC_ALLOCATION,LIVEPROG_SECTION_NONE,0,0,"Failed to allocate LiveProg program");
    for(int i=0;i<LIVEPROG_SOURCE_SECTION_COUNT;i++) free(codeText[i]);
    if(result>0) {*out=candidate;diagnosticSet(&local,1,LIVEPROG_DIAGNOSTIC_NONE,LIVEPROG_SECTION_NONE,0,0,NULL);}
    else LiveProgProgramDestroy(candidate);
    if(diagnostic) *diagnostic=local;
    return result;
}
int LiveProgProgramPrepare(float rate,const char *source,int restricted,
    LiveProgPreparedProgram **out,char *error,size_t size)
{
    LiveProgDiagnostic d;int result=LiveProgProgramPrepareWithDiagnostic(rate,source,restricted,out,&d);
    if(error && size) snprintf(error,size,"%s",d.message);
    return result;
}

int LiveProgBankExchangePrepared(LiveProgBank *bank,unsigned int slot,LiveProgPreparedProgram *program)
{
    if(!bank || slot>=bank->slotCount || !program || !program->state.compileSucessfully || program->rate!=bank->effectiveRate) return 0;
    LiveProg previous=bank->slots[slot];
    program->state.enabled=previous.enabled;
    bank->slots[slot]=program->state;
    program->state=previous;
    return 1;
}

int LiveProgBankLoadWithDiagnostic(LiveProgBank *bank,unsigned int slot,const char *source,LiveProgDiagnostic *diagnostic)
{
    if(!bank || slot>=bank->slotCount || !source) {
        diagnosticSet(diagnostic,-9,LIVEPROG_DIAGNOSTIC_INVALID_ARGUMENT,LIVEPROG_SECTION_NONE,0,0,"Invalid LiveProg bank, slot or source");
        return LIVEPROG_LOAD_INVALID_ARGUMENT;
    }
    LiveProgPreparedProgram *candidate=NULL;
    int result=LiveProgProgramPrepareWithDiagnostic(bank->effectiveRate,source,0,&candidate,diagnostic);
    if(result>0) LiveProgBankExchangePrepared(bank,slot,candidate);
    LiveProgProgramDestroy(candidate);
    return result;
}
int LiveProgBankLoad(LiveProgBank *bank,unsigned int slot,const char *source,char *error,size_t size)
{
    LiveProgDiagnostic d;int result=LiveProgBankLoadWithDiagnostic(bank,slot,source,&d);
    if(error && size) snprintf(error,size,"%s",d.message);
    return result;
}

typedef struct
{
    const char *name;
    float *value;
} LiveProgVariableLookup;

static int32_t LiveProgFindVariable(const char *name, float *value, void *opaque)
{
    LiveProgVariableLookup *lookup = opaque;
    if (!stricmp(name, lookup->name))
    {
        lookup->value = value;
        return 0;
    }
    return 1;
}

static float *LiveProgExistingVariable(LiveProg *pg, const char *name)
{
    LiveProgVariableLookup lookup = { name, 0 };
    NSEEL_VM_enumallvars(pg->vm, LiveProgFindVariable, &lookup);
    return lookup.value;
}

static LiveProgParameterResult LiveProgParameterTarget(LiveProgBank *bank, unsigned int slot, const char *name, float value, float **target)
{
    if (!bank || slot >= bank->slotCount || !name || !*name || !isfinite(value))
        return LIVEPROG_PARAMETER_REJECTED;
    const size_t nameLength = strlen(name);
    if (nameLength > NSEEL_MAX_VARIABLE_NAMELEN ||
        !(isalpha((unsigned char)name[0]) || name[0] == '_'))
        return LIVEPROG_PARAMETER_REJECTED;
    for (size_t i = 1; i < nameLength; i++)
        if (!(isalnum((unsigned char)name[i]) || name[i] == '_'))
            return LIVEPROG_PARAMETER_REJECTED;
    if (!stricmp(name, "srate") || !stricmp(name, "samplesblock") ||
        !stricmp(name, "spl0") || !stricmp(name, "spl1"))
        return LIVEPROG_PARAMETER_REJECTED;
    LiveProg *pg = &bank->slots[slot];
    /* Enumeration provides case-insensitive lookup without registering names. */
    float *variable = pg->vm && pg->compileSucessfully ? LiveProgExistingVariable(pg, name) : 0;
    if (!variable) return LIVEPROG_PARAMETER_REJECTED;
    if (!pg->codehandleSlider) return LIVEPROG_PARAMETER_RELOAD_REQUIRED;
    if (target) *target = variable;
    return LIVEPROG_PARAMETER_APPLIED;
}

LiveProgParameterResult LiveProgBankCheckParameter(LiveProgBank *bank, unsigned int slot, const char *name, float value)
{
    return LiveProgParameterTarget(bank, slot, name, value, NULL);
}

LiveProgParameterResult LiveProgBankSetParameter(LiveProgBank *bank, unsigned int slot, const char *name, float value)
{
    float *variable = NULL;
    LiveProgParameterResult checked = LiveProgParameterTarget(bank, slot, name, value, &variable);
    if (checked != LIVEPROG_PARAMETER_APPLIED) return checked;
    LiveProg *pg = &bank->slots[slot];
    const size_t nameLength = strlen(name);
    LiveProgParameterResult result = LIVEPROG_PARAMETER_REJECTED;
    LiveProgParameterOverride *node = pg->hostOverrides;
    while (node && stricmp(node->name, name))
        node = node->next;
    if (!node)
    {
#ifdef JDSP_TEST_HOOKS
        if (liveProgFailOverrideAllocation)
        {
            liveProgFailOverrideAllocation = 0;
            goto done;
        }
#endif
        node = malloc(sizeof(*node) + nameLength + 1);
        if (!node)
            goto done;
        memcpy(node->name, name, nameLength + 1);
        node->next = pg->hostOverrides;
        pg->hostOverrides = node;
    }
    node->value = value;
    *variable = value;
    NSEEL_code_execute(pg->codehandleSlider);
    LIFECYCLE_OBSERVED(slot,"slider");
    result = LIVEPROG_PARAMETER_APPLIED;
done:
    return result;
}

int LiveProgBankRefreshRate(LiveProgBank *bank, float effectiveRate, int force)
{
    if (!bank || !isfinite(effectiveRate) || effectiveRate <= 0) return 0;
    if (bank->effectiveRate == effectiveRate && !force) return 1;
    bank->effectiveRate = effectiveRate;
    for (unsigned int slot=0; slot<bank->slotCount; slot++) {
        LiveProg *pg=&bank->slots[slot];
        *pg->vmFs=effectiveRate;
        if (!pg->compileSucessfully) continue;
        if (pg->codehandleInit) { NSEEL_code_execute(pg->codehandleInit);LIFECYCLE_OBSERVED(slot,"init"); }
        for (LiveProgParameterOverride *node=pg->hostOverrides; node; node=node->next) {
            float *variable=LiveProgExistingVariable(pg,node->name);
            if (variable) *variable=node->value;
        }
        LIFECYCLE_OBSERVED(slot,"restore-parameters");
        if (pg->codehandleSlider) { NSEEL_code_execute(pg->codehandleSlider);LIFECYCLE_OBSERVED(slot,"slider"); }
    }
    return 1;
}

LiveProgProcessResult LiveProgBankProcessSlot(LiveProgBank *bank, unsigned int slot,
                                             float *left, float *right, size_t n)
{ return LiveProgBankProcessSlotCounted(bank,slot,left,right,n,NULL); }
LiveProgProcessResult LiveProgBankProcessSlotCounted(LiveProgBank *bank,unsigned int slot,
    float *left,float *right,size_t n,uint64_t *nonfiniteCount)
{
    if(nonfiniteCount) *nonfiniteCount=0;
    if (!bank || slot>=bank->slotCount || !left || !right || !n) return LIVEPROG_PROCESS_REJECTED;
    LiveProg *eel=&bank->slots[slot];
    if (!eel->compileSucessfully || !eel->enabled) return LIVEPROG_PROCESS_BYPASSED;
    *eel->samplesBlock=(float)n;
    if (eel->codehandleBlock) NSEEL_code_execute(eel->codehandleBlock);
    for(size_t i=0;i<n;i++) {
        *eel->input1=left[i]; *eel->input2=right[i];
        NSEEL_code_execute(eel->codehandleProcess);
        float rawLeft=*eel->input1,rawRight=*eel->input2;
        int finiteLeft=isfinite(rawLeft),finiteRight=isfinite(rawRight);
        if(nonfiniteCount) {
            if(!finiteLeft && *nonfiniteCount<UINT64_MAX) (*nonfiniteCount)++;
            if(!finiteRight && *nonfiniteCount<UINT64_MAX) (*nonfiniteCount)++;
        }
        left[i]=finiteLeft ? rawLeft : 0;
        right[i]=finiteRight ? rawRight : 0;
    }
    return LIVEPROG_PROCESS_PROCESSED;
}

#ifdef JDSP_TEST_HOOKS
static _Thread_local int failInitialization;
static _Thread_local unsigned int failAfterSlots;
void LiveProgBankFailInitializationAfterForTests(unsigned int completedSlots)
{ failInitialization=1; failAfterSlots=completedSlots; }
#endif

LiveProgBank *LiveProgBankCreate(unsigned int slotCount,float effectiveRate)
{
    if (slotCount<1 || slotCount>4 || !isfinite(effectiveRate) || effectiveRate<=0) return NULL;
#ifdef JDSP_TEST_HOOKS
    int fail=failInitialization; unsigned int failAfter=failAfterSlots;
    failInitialization=0;
#endif
    LiveProgBank *bank=calloc(1,sizeof(*bank));
    if (!bank) return NULL;
    bank->slotCount=slotCount; bank->effectiveRate=effectiveRate;
    bank->slots=calloc(slotCount,sizeof(*bank->slots));
    if (!bank->slots) { free(bank); return NULL; }
    for(unsigned int i=0;i<slotCount;i++) {
#ifdef JDSP_TEST_HOOKS
        if (fail && i==failAfter) { LiveProgBankDestroy(bank); return NULL; }
#endif
        if (!LiveProgInitializeState(&bank->slots[i],effectiveRate)) {
            LiveProgBankDestroy(bank); return NULL;
        }
    }
    return bank;
}
void LiveProgBankDestroy(LiveProgBank *bank)
{
    if (!bank) return;
    for(unsigned int i=0;i<bank->slotCount;i++) LiveProgDestroyState(&bank->slots[i]);
    free(bank->slots); free(bank);
}
unsigned int LiveProgBankSlotCount(const LiveProgBank *bank) { return bank ? bank->slotCount : 0; }
int LiveProgBankSetEnabled(LiveProgBank *bank,unsigned int slot,int enabled)
{
    if (!bank || slot>=bank->slotCount) return 0;
    LiveProg *pg=&bank->slots[slot];
    if (enabled && !pg->compileSucessfully) return 0;
    pg->enabled=!!enabled; return 1;
}
static int32_t LiveProgCountVariable(const char *name,float *value,void *opaque)
{ (void)name; (void)value; ++*(size_t *)opaque; return 1; }
_Static_assert(NSEEL_MAX_VARIABLE_NAMELEN<=LIVEPROG_VARIABLE_NAME_MAX,
    "Snapshot name storage must hold interpreter names");
typedef struct { LiveProgVariableSnapshot *entries;size_t index; } LiveProgSnapshotCopy;
static int32_t LiveProgCopyVariable(const char *name,float *value,void *opaque)
{
    LiveProgSnapshotCopy *copy=opaque;
    LiveProgVariableSnapshot *entry=&copy->entries[copy->index++];
    memset(entry,0,sizeof(*entry));
    memcpy(entry->name,name,strlen(name)+1);
    memcpy(&entry->value,value,sizeof(entry->value));
    return 1;
}
int LiveProgBankCopyVariables(const LiveProgBank *bank,unsigned int slot,
    LiveProgVariableSnapshot *entries,size_t capacity,size_t *required)
{
    if(!bank || slot>=bank->slotCount || !required ||
       (entries ? capacity==0 : capacity!=0) || capacity>SIZE_MAX/sizeof(*entries)) return 0;
    size_t count=0;
    NSEEL_VM_enumallvars(bank->slots[slot].vm,LiveProgCountVariable,&count);
    if(entries && capacity<count) { *required=count;return -1; }
    if(entries) {
        LiveProgSnapshotCopy copy={entries,0};
        NSEEL_VM_enumallvars(bank->slots[slot].vm,LiveProgCopyVariable,&copy);
    }
    *required=count;return 1;
}
int LiveProgBankGetSlotInfo(const LiveProgBank *bank,unsigned int slot,LiveProgSlotInfo *info)
{
    if (!bank || slot>=bank->slotCount || !info) return 0;
    const LiveProg *pg=&bank->slots[slot];
    LiveProgSlotInfo result={pg->compileSucessfully,pg->enabled,0,0,bank->effectiveRate};
    NSEEL_VM_enumallvars(pg->vm,LiveProgCountVariable,&result.variableCount);
    for(const LiveProgParameterOverride *node=pg->hostOverrides;node;node=node->next) result.overrideCount++;
    *info=result; return 1;
}
int LiveProgBankGetVariable(const LiveProgBank *bank,unsigned int slot,const char *name,float *value)
{
    if (!bank || slot>=bank->slotCount || !name || !value) return 0;
    LiveProgVariableLookup lookup={name,0};
    NSEEL_VM_enumallvars(bank->slots[slot].vm,LiveProgFindVariable,&lookup);
    if (!lookup.value) return 0;
    *value=*lookup.value; return 1;
}
