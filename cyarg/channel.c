#include "channel.h"

#include "common.h"
#include "object.h"
#include "object_gc_impl.h"
#include "vm.h"
#include "debug.h"
#include "yargtype.h"
#include "sync_group.h"
#include "vm_mutex.h"
#include "synch.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/*
 Sender             Receiver                            Locking Mechanism                                       Notes
 HighPriInter       LowPriInter other core†             pop() and push() within mutex critical section       Sender or Receiver will spin
 HighPriInter       LowPriInter same core†              pop() within interrupt disabled critical section
 Inter              Main/Secondary other core           pop() and push() within mutex critical section       Interrupt handler will spin
 Inter              Main/Secondary same core            pop() within interrupt disabled critical section
 Main               Secondary (or Secondary-Main)       pop() and push() within mutex critical section
 Main               Main (or Secondary-Secondary)       None

 Other configurations are generally not recommended, many will deadlock.
 Multiple senders - two interrupt handlers sending to a lower priory interrupt or thread is supported.
 Multiple receivers - an interrupt sending to both threads is supported. However there is no balancing
    mechanism so one thread could get all the messages. For this reason it is not recommended for low
    priority interrupts to be one of a multiple receiver.
 †Receiving in a low priority interrupt handler from a higher priority interrupt handler
    requires careful system design to avoid excessive interrupt latency and thus is not recommended.

 As it is not possible to tell which scenario is occurring, two locking mechanisms are used:
 1) interrupts are disabled around calls to pop()
 2) a spinlock is held around pop() and push()

 It is clear that performance will suffer, unnecessarily in the thread-thread scenarios. This
    may be mitigated by compiler/vm or a language change.
 */

typedef struct ObjChannelContainer {
    Obj obj;
    vm_mutex lock;
    SynchList list;
} ObjChannelContainer;

ObjChannelContainer* newChannel(ObjRoutine* routine, size_t capacity) {
    RS_ENTRY;
    TR_ENTRY;
    ObjChannelContainer* channel = ALLOCATE_OBJ(ObjChannelContainer, OBJ_CHANNELCONTAINER);
    push(routine, IMPL_OBJ_VAL(channel));
    vm_object_owned(&channel->obj);

    vm_mutex_init(&channel->lock);
    synchListInit(&channel->list, (int)capacity, (int)sizeof (Value));
    
    TR_EXIT(0);
    RS_EXIT(1);
    return channel;
}

void gc_freeChannelObject(ObjChannelContainer* channel) {
    vm_mutex_deinit(&channel->lock);
}

void markChannel(ObjChannelContainer* channel, bool doNotDelete) {
    uint32_t is = synchMutexLockInterrupts(&channel->lock);
    for (void *i = synchListFront(&channel->list); i != 0; i = synchListNext(&channel->list, i)) {
        markValueTree((Value *)i, doNotDelete);
    }
    synchMutexUnlockInterrupts(&channel->lock, is);
}

// snprintChannel() does not use a critical section and thus may print incorrect results
//  even reporting mure than N items
int snprintChannel(char *s, int n, ObjChannelContainer const *cc) {
    int l = snprintf(s, n, "channel{");
    for (void *i = synchListFront(&cc->list); i != 0;) {
        l += snprintValue(s + l, n - l, (Value *)i);
        i = synchListNext(&cc->list, i);
        if (i != 0) {
            l += snprintf(s + l, n - l, ", ");
        }
    }
    l += snprintf(s + l, n - l, ", ");
    snprintf(s + l, n - l, "}");
    return l;
}

// channelToString() does not use a critical section and thus may print incorrect results
//  even reporting mure than N items
ObjString* channelToString(const ObjChannelContainer* channel) {
    char buffer[256];
    snprintf(buffer, sizeof(buffer), "channel{");
    size_t string_cursor = strlen(buffer);
    for (void *i = synchListFront(&channel->list); i != 0;) {
        ObjString* valueStr = valueToString(*(Value *)i);
        snprintf(buffer + string_cursor, sizeof(buffer) - string_cursor, "%s", valueStr->chars);
        vm_object_owned(&valueStr->obj);
        string_cursor = strlen(buffer);
        i = synchListNext(&channel->list, i);
        if (i != 0) {
            snprintf(buffer + string_cursor, sizeof(buffer) - string_cursor, ", ");
        }
    }
    snprintf(buffer + string_cursor, sizeof(buffer) - string_cursor, "}");
    return copyString(buffer, (int)strlen(buffer));
}

void sendChannel(ObjChannelContainer* channel, Value data) {
    synchMutexLock(&channel->lock);
    synchListPushBack(&channel->list, &channel->lock, 0, &data);
    synchMutexUnlock(&channel->lock);
}

Value collectFromChannel(ObjChannelContainer* channel) {
    synchMutexLock(&channel->lock);
    Value result;
    bool success = synchListTryPopFront(&channel->list, &result);
    synchMutexUnlock(&channel->lock);
    return success ? result : NIL_VAL;
}

Value receiveChannel(ObjChannelContainer* channel) {
    Value result;
    uint32_t is = synchMutexLockInterrupts(&channel->lock);
    synchListPopFront(&channel->list, &channel->lock, &is, &result);
    synchMutexUnlockInterrupts(&channel->lock, is);
    return result;
}

bool shareChannel(ObjChannelContainer* channel, Value data) {
    synchMutexLock(&channel->lock);
    bool success = synchListTryPushBack(&channel->list, &data);
    synchMutexUnlock(&channel->lock);
    return !success; // overflow
}

Value peekChannel(ObjChannelContainer* channel) {
    uint32_t is = synchMutexLockInterrupts(&channel->lock);
    Value *v = synchListFront(&channel->list);
    Value result = v == 0 ? NIL_VAL : *v;
    synchMutexUnlockInterrupts(&channel->lock, is);

    return result;
}

SynchList *channelBorrow(ObjChannelContainer* channel) {
    // todo mark channel as borrowed so that receive(channel) returns an error?
    return &channel->list;
}
