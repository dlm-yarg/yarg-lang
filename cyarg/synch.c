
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

#ifndef CYARG_PICO_WFE_SEV_SYNC
static int32_t save_and_disable_interrupts() {
    return 0;
}

static void restore_interrupts_from_disabled(int32_t) {
}
#endif // CYARG_PTHREADS_SYNC

/*
 State transitions for a list(length 3) - number pairs are wr, numbers in [] are the list buffer indexes
 push moves to the right, pop moves down (or up x5->x0)

 00 10  20   30                60    70    80
 [] [0] [01] [012]             []    [0]   [01]

    11  21   31    41                71    81
    []  [1]  [12]  [120]             []    [1]

        22   32    42    52                82
        []   [2]   [20]  [201]             []

             33    43    53    63
             []    [0]   [01]  [012]

                   44    54    64    74
                   []    [1]   [12]  [120]

                         55    65    75    85
                         []    [2]   [20]  [201]

Enumerated states for a list(length 3) showing the next states and buffer index for writes(push) and reads(pop)
     Write Read
 00  10 0  xx
 10  20 1  11 0
 20  30 2  21 0
 30  xx    31 0

 60  10 0  xx
 70  20 1  71 0
 80  30 2  81 0

 11  21 1  xx
 21  31 2  22 1
 31  41 0  32 1
 41  xx    42 1

 71  21 1  xx
 81  31 2  82 1

 22  32 2  xx
 32  42 0  33 2
 42  52 1  43 2
 52  xx    53 2

 82  32 2  xx

 33  43 0  xx
 43  53 1  44 0
 53  63 2  54 0
 63  xx    64 0

 44  54 1  xx
 54  64 2  55 1
 64  74 0  65 1
 74  xx    75 1

 55  65 2  xx
 65  75 0  60 2
 75  85 1  70 2
 85  xx    80 2


 State transitions for a list(length 2) - number pairs are wr, numbers in [] are the list buffer indexes
 push moves to the right, pop moves down (or up 43->40, 53->50)

 00 10  20         40   50
 [] [0] [01]       []   [0]

    11  21   31         51
    []  [1]  [10]       []

        22   32    42
        []   [0]   [01]

             33    43    53
             []    [1]   [10]


 State transitions for a list(length 1) - number pairs are wr, numbers in [] are the list buffer indexes
 push moves to the right, pop moves down (or up 21->20)

 00 10  20
 [] [0] []

    11  21
    []  [0]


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
    }

    return !full;
}

void synchListPushBack(SynchList *sl, SynchMutex *mutex, uint32_t *interruptStatus, void const *item) {
    while (!synchListTryPushBackNoOverwrite(sl, item)) {
        if (interruptStatus != 0) {
            synchMutexUnlockInterrupts(mutex, *interruptStatus);
        } else if (mutex != 0) {
            synchMutexUnlock(mutex);
        }

        synchWaitEvent();

        if (interruptStatus != 0) {
            *interruptStatus = synchMutexLockInterrupts(mutex);
        } else if (mutex != 0) {
            synchMutexLock(mutex);

        }
    }
}

// overwrite the oldest item -- needs to be called within a critical section as it alters the read pointer
bool synchListTryPushBack(SynchList *sl, void const *item) {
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

    return !full;
}

void synchListPopFront(SynchList *sl, SynchMutex *mutex, uint32_t *interruptStatus, void *item) {
    while (!synchListTryPopFront(sl, item)) {
        if (interruptStatus != 0) {
            synchMutexUnlockInterrupts(mutex, *interruptStatus);
        } else if (mutex != 0) {
            synchMutexUnlock(mutex);
        }

        synchWaitEvent();

        if (interruptStatus != 0) {
            *interruptStatus = synchMutexLockInterrupts(mutex);
        } else if (mutex != 0) {
            synchMutexLock(mutex);

        }
    }
}

bool synchListTryPopFront(SynchList *sl, void *item) {
    List *l = (List *)sl;
    int write = atomic_load(&l->w);
    int read = atomic_load(&l->r);
    assert(read <= write);

    bool empty = read == write || read + l->n + l->n == write;
    if (!empty) {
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
    }
    return !empty;
}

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

uint32_t synchMutexLockInterrupts(SynchMutex *sm) {
    uint32_t is = save_and_disable_interrupts();
    synchMutexLock(sm);
    return is;
}

void synchMutexUnlockInterrupts(SynchMutex *sm, uint32_t interruptStatus) {
    synchMutexUnlock(sm);
    restore_interrupts_from_disabled(interruptStatus);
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
