
#include "synch.h"
#include "memory.h"
#include "value.h"
#include "packed_containers.h"

#ifdef CYARG_PICO_WFE_SEV_SYNC
#include <pico/sync.h>
#endif // CYARG_PICO_WFE_SEV_SYNC

#include <stdatomic.h>
#include <string.h>
#include <assert.h>
#include <stdio.h>
#ifdef CYARG_PTHREADS_SYNC
#include <unistd.h>
#endif // CYARG_PTHREADS_SYNC

/*
   R
 |---|
 |   | Empty
 |___|
   W
       R
 |---|
 |   | Empty
 |___|
       W
   R
 |---|
 |   | One item/Full
 |___|
       W
       R
 |---|
 |   | One item/Full
 |___|
   W
*//*=============*//*
   R
 |---|---|
 |   |   | Empty
 |___|___|
   W
       R
 |---|---|
 |   |   | Empty
 |___|___|
       W
           R
 |---|---|
 |   |   | Empty
 |___|___|
           W
   R
 |---|---|
 |   |   | One item
 |___|___|
       W
       R
 |---|---|
 |   |   | One item
 |___|___|
           W
           R
 |---|---|
 |   |   | One item
 |___|___|
   W
   R
 |---|---|
 |   |   | Full
 |___|___|
           W
       R
 |---|---|
 |   |   | Full
 |___|___|
   W
           R
 |---|---|
 |   |   | Full
 |___|___|
       W
*/

typedef struct Sem {
    atomic_int i;
} Sem;

typedef struct List {
    atomic_int r; // 0..2n-1
    atomic_int w; // 0..3n-1
    int n;
    int z;
    char *buffer;
} List;

typedef struct OneOf {
    SynchList **lists;
    int n;
} OneOf;

typedef struct Mutex {
    atomic_bool l;
} Mutex;

_Static_assert(sizeof (SynchSem) >= sizeof (Sem) , "increase CYARG_SEM_SIZE");
_Static_assert(sizeof (SynchList) >= sizeof (List) , "increase CYARG_LIST_SIZE");
_Static_assert(sizeof (SynchMutex) >= sizeof (Mutex) , "increase CYARG_MUTEX_SIZE");
_Static_assert(sizeof (SynchOneOf) >= sizeof (OneOf) , "increase CYARG_ONE_OF_SIZE");

static void synchWaitEvent(void);
static void synchSendEvent(void);

void synchSemInit(SynchSem *ss, int initialCount) {
    Sem *s = (Sem *)ss;
    atomic_store(&s->i, initialCount);
}

void synchSemWait(SynchSem *ss, SynchMutex *mutex) {
    Sem *s = (Sem *)ss;
    int p = 0;
    while (p <= 0) {
        p = atomic_fetch_sub(&s->i, 1);
        if (p <= 0) {
            atomic_fetch_add(&s->i, 1);
            if (mutex != 0) {
                synchMutexUnlock(mutex);
            }
            synchWaitEvent();
            if (mutex != 0) {
                synchMutexLock(mutex);
            }
        }
    }
}

bool synchSemTryWait(SynchSem *ss) {
    Sem *s = (Sem *)ss;
    int p = atomic_fetch_sub(&s->i, 1);
    if (p <= 0) {
        atomic_fetch_add(&s->i, 1);
        return false;
    }
    return true;
}

void synchSemSignal(SynchSem *ss) {
    Sem *s = (Sem *)ss;
    atomic_fetch_add(&s->i, 1);
    synchSendEvent();
}

void synchListInit(SynchList *sl, int nItems, int itemSize) {
    List *l = (List *)sl;
    atomic_store(&l->r, 0);
    atomic_store(&l->w, 0);
    l->buffer = vm_reallocate(l->buffer, (size_t)(nItems * itemSize));
    l->n = nItems;
    l->z = itemSize;
}

void synchListDestroy(SynchList *sl) {
    List *l = (List *)sl;
    l->buffer = vm_reallocate(l->buffer, 0);
}

static bool synchListTryPushBackNoOverwrite(SynchList *sl, void const *item) {
    List *l = (List *)sl;
    int write = atomic_load(&l->w);
    int read = atomic_load(&l->r);
    assert(read <= write);
    int contains = write - read;
    bool full = contains == l->n;
int nnn = write;
    if (!full) {
        int next, writeI;
        if (contains > l->n) {
            next = write + 1 - l->n - l->n;
            writeI = write - l->n - l->n;
        } else {
            next = write + 1;
            writeI = write;
            if (writeI >= l->n) writeI -= l->n;
            if (writeI >= l->n) writeI -= l->n;
        }
        memcpy(&l->buffer[writeI * l->z], item, l->z);
        atomic_store(&l->w, next);
        synchSendEvent();
nnn=next;
    }

printf("W%s %d%d->%d%d\n", full?"true":"false", read, write, read, nnn);
    return !full;
}

void synchListPushBack(SynchList *sl, SynchMutex *mutex, void const *item) {
    while (!synchListTryPushBackNoOverwrite(sl, item)) {
        if (mutex != 0) {
            synchMutexUnlock(mutex);
        }
        synchWaitEvent();
        if (mutex != 0) {
            synchMutexLock(mutex);

        }
    }
}

// overwrite the oldest item -- needs to be called within a critical section as it alters the read pointer
bool synchListTryPushBack(SynchList *sl, void const *item) {
Value *ii = (void *)item;
    List *l = (List *)sl;
    int write = atomic_load(&l->w);
    int read = atomic_load(&l->r);
    assert(read <= write);

    int updatedRead;
    bool full = write - read == l->n;
    if (full) {
        if (read == l->n + l->n - 1) {
            updatedRead = 0;
        } else {
            updatedRead = read + 1;
        }
    } else {
        updatedRead = read;
    }
    atomic_store(&l->r, updatedRead);

    int contains = write - updatedRead;
    int next, writeI;
    if (contains > l->n) {
        next = write + 1 - l->n - l->n;
        writeI = write - l->n - l->n;
    } else {
        next = write + 1;
        writeI = write;
        if (writeI >= l->n) writeI -= l->n;
        if (writeI >= l->n) writeI -= l->n;
    }

    memcpy(&l->buffer[writeI * l->z], item, l->z);
    atomic_store(&l->w, next);
    synchSendEvent();

printf("O%s %d%d->%d%d\n", full?"true":"false", read, write, updatedRead, next);
    return !full;
}

void synchListPopFront(SynchList *sl, SynchMutex *mutex, void *item) {
    while (!synchListTryPopFront(sl, item)) {
        if (mutex != 0) {
            synchMutexUnlock(mutex);
        }
        synchWaitEvent();
        if (mutex != 0) {
            synchMutexLock(mutex);
        }
    }
}

bool synchListTryPopFront(SynchList *sl, void *item) {
    List *l = (List *)sl;
    int write = atomic_load(&l->w);
    int read = atomic_load(&l->r);
    assert(read <= write);

    if (read == write || read + l->n + l->n == write) {
printf("Rfalse %d%d->%d%d\n", read, write, read, write);
        return false;
    }

    int next, readI;
    if (read == l->n + l->n - 1) {
        next = 0;
    } else {
        next = read + 1;
    }
    if (read >= l->n) {
        readI = read - l->n;
    } else {
        readI = read;
    }
    memcpy(item, &l->buffer[readI * l->z], l->z);
    atomic_store(&l->r, next);
    synchSendEvent();

printf("Rtrue %d%d->%d%d\n", read, write, next, write);
    return true;
}

static int lastRead = -1;
static int lastWrite = -1;
void *synchListFront(SynchList const *sl) {
    List *l = (List *)sl;
    int write = atomic_load(&l->w);
    int read = atomic_load(&l->r);
    assert(read <= write);

    if (read == write || read + l->n + l->n == write) {
        return 0;
    }

    int readI;
    if (read >= l->n) {
        readI = read - l->n;
    } else {
        readI = read;
    }
    return &l->buffer[readI * l->z];
}

void *synchListNext(SynchList const *sl, void const *previous) {
    List *l = (List *)sl;
    int lastRead = (int)(((char *)previous - l->buffer) / l->z); // as arrayindex
    int readI;
    if (lastRead == l->n - 1) {
        readI = 0;
    } else {
        readI = lastRead + 1;
    }
    int writeI = atomic_load(&l->w);
    if (writeI >= l->n) writeI -= l->n;
    if (writeI >= l->n) writeI -= l->n;
    if (readI == writeI) {
        return 0;
    }
    return &l->buffer[readI * l->z];
}

void synchOneOfInit(SynchOneOf *soo, int numberOfLists, SynchList **synchLists) {
    OneOf *oo = (OneOf *)soo;
    oo->lists = vm_reallocate(oo->lists, (size_t)(sizeof (List *) * numberOfLists));
    for (int i = 0; i < numberOfLists; i++) { // todo memcpy
        oo->lists[i] = synchLists[i];
    }
    oo->n = numberOfLists;
}

void synchOneOfDestroy(SynchOneOf *soo) {
    OneOf *oo = (OneOf *)soo;
    vm_free(oo->lists);
}

void synchOneOfPop(SynchOneOf *soo, Value *resultArray) {
    OneOf *oo = (OneOf *)soo;
    int found = 0;
    while (found == 0) {
        for (int i = 0; i < oo->n; i++) {
            Value item;
            bool success = synchListTryPopFront(oo->lists[i], &item);
            if (success) {
                found++;
                setArrayElement(*resultArray, i, item);
            } else {
                setArrayElement(*resultArray, i, NIL_VAL); // todo optimise - only add NIL_VALs after while loop terminates
            }

        }
        if (found == 0) {
            synchWaitEvent();
        }
    }
}

void synchMutexInit(SynchMutex *sm) {
    Mutex *m = (Mutex *)sm;
    atomic_store(&m->l, false);
}

void synchMutexLock(SynchMutex *sm) {
    Mutex *m = (Mutex *)sm;
    bool locked = false;
    while (!locked) {
        bool expected = false;
        locked = atomic_compare_exchange_strong(&m->l, &expected, true);
        if (!locked) synchWaitEvent();
    }
}

bool synchMutexTryLock(SynchMutex *sm) {
    Mutex *m = (Mutex *)sm;
    bool expected = false;
    bool locked = atomic_compare_exchange_strong(&m->l, &expected, true);
    return locked;
}

void synchMutexUnlock(SynchMutex *sm) {
    Mutex *m = (Mutex *)sm;
    bool expected = true;
    bool wasLocked = atomic_compare_exchange_strong(&m->l, &expected, false);
    assert(wasLocked);
    synchSendEvent();
}

#ifdef CYARG_PICO_WFE_SEV_SYNC
void synchWaitEvent() {
    __wfe();
}

void synchSendEvent() {
    __sev();
}
#endif // CYARG_PICO_WFE_SEV_SYNC

#ifdef CYARG_PTHREADS_SYNC
void synchWaitEvent() {
    usleep(10000);
}

void synchSendEvent() {
}
#endif // CYARG_PTHREADS_SYNC
