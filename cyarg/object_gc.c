#include "object_gc.h"

#include <stdio.h>
#include <string.h>
#include <assert.h>

#include "common.h"
#include "heap.h"
#include "memory.h"
#include "object_gc.h"
#include "object_gc_impl.h"
#include "debug.h"

#include "yargobject.h"
#include "vmobject.h"
#include "builtin.h"
#include "channel.h"
#include "sync_group.h"

// configuration
#define TEMP_ROOTS_MAX 16
#define FIRST_GC_AT 50 * 1024
#define ALWAYS_GC_ABOVE 100 * 1024
#define GC_HEAP_GROW_FACTOR 2

typedef struct objects {
    vm_mutex* mutex;

    size_t nextGC;
    Obj* ownedObjects;
    Obj* unownedObjects; // this is not strictly needed, but is an aid to debugging - find objects that remain unowned too long

    int grayCount;
    int grayCapacity;
    Obj** grayStack;
} objects;

objects vm_objects; 

void vm_objects_init(vm_mutex* mutex) {
    memset(&vm_objects, 0, sizeof(vm_objects));
    vm_objects.mutex = mutex;
    vm_objects.nextGC = FIRST_GC_AT;
}

static void collectGarbage();

void vm_objects_free() {
    Obj* object = vm_objects.ownedObjects;
    while (object != NULL) {
        Obj* next = object->next;
        freeObject(object);
        object = next;
    }

    object = vm_objects.unownedObjects;
    while (object != NULL) {
        Obj* next = object->next;
        freeObject(object);
        object = next;
    }

    heap_free(vm_objects.grayStack);
    assert(heap_bytes_allocated() == 0);
}

void gc_register_object(Obj* object) {
    vm_mutex_enter_blocking(vm_objects.mutex);

    object->next = vm_objects.ownedObjects;
    vm_objects.ownedObjects = object;

    vm_mutex_exit(vm_objects.mutex);
}

void gc_register_unowned_object(Obj *object) {
    vm_mutex_enter_blocking(vm_objects.mutex);

    object->next = vm_objects.unownedObjects;
    vm_objects.unownedObjects = object;

    vm_mutex_exit(vm_objects.mutex);
}

void gc_own_object(Obj const *object) {
    if (object == 0) return;

    vm_mutex_enter_blocking(vm_objects.mutex);

    // todo - the search can be moved to before the lock of vm_objects.mutex
    // just find the preceeding obj outside the lock and check both are still linked inside, then repeat if not

    Obj *p = 0;
    Obj *i = vm_objects.unownedObjects;
    while (i != 0) {
        if (i == object) {
            if (p == 0) {
                // found at the head
                vm_objects.unownedObjects = i->next;
            } else {
                // found down the list
                p->next = i->next;
            }
            break;
        }
        p = i;
        i = i->next;
    }

    if (i != 0) {
        i->next = vm_objects.ownedObjects;
        vm_objects.ownedObjects = i;
    }

    vm_mutex_exit(vm_objects.mutex);

#if DEBUG_GC_ALLOC
    static int zCount = 0;
    if (i == 0) {
        // not found - this is probably not a bug. This is a place to watchpoint in case this is a duplicate call.
            // 1) Another context may have given ownership just before this one. Not a bug.
            // 2) The obj is already owned e.g. interred strings or member of packed collection. Not really a bug because determining if it is a new alloc is often difficult.
            // 3) The allocer is calling gc_own_object() twice. This is a bug.
        vm_mutex_enter_blocking(vm_objects.mutex);
        zCount++;
        vm_mutex_exit(vm_objects.mutex);
    }
#endif // DEBUG_GC_ALLOC
}

void gc_disown_object(Obj const* object) {
    if (object == 0) return;

    Obj *p = 0;
    Obj *i = vm_objects.ownedObjects;
    while (i != 0) {
        if (i == object) {
            if (p == 0) {
                // found at the head
                vm_objects.ownedObjects = i->next;
            } else {
                // found down the list
                p->next = i->next;
            }
            break;
        }
        p = i;
        i = i->next;
    }

    if (i != 0) {
        i->next = vm_objects.unownedObjects;
        vm_objects.unownedObjects = i;
    }


#if DEBUG_GC_ALLOC
    static int yCount = 0;
    if (i == 0) {
        // not found - this is probably not a bug. This is a place to watchpoint in case this is a duplicate call.
        // 1) Another context may have given ownership just before this one. Not a bug.
        // 2) The obj is already owned e.g. interred strings or member of packed collection. Not really a bug because determining if it is a new alloc is often difficult.
        // 3) The allocer is calling gc_own_object() twice. This is a bug.
        yCount++;
    }
#endif // DEBUG_GC_ALLOC
}

size_t gcUnownedCount(void) {
    size_t c = 0;
    vm_mutex_enter_blocking(vm_objects.mutex);
    Obj *o = vm_objects.unownedObjects;
    while (o != 0) {
        c++;
        o = o->next;
    }
    vm_mutex_exit(vm_objects.mutex);
    return c;
}

void pinObj(Obj* object) {
    ; // currently a nop.
}

void gc_objects(size_t newSize) {
    size_t before = heap_bytes_allocated();
#ifdef DEBUG_STRESS_GC
    collectGarbage();
#else
    if (before + newSize > vm_objects.nextGC) {
        collectGarbage();
    }
#endif
    size_t after = heap_bytes_allocated();
}

extern void *fff;
void markObject(Obj* object) {
    if (fff != 0 && object == fff) {
        fff=fff;
    }
    assert(((uintptr_t) object & 7) == 0);
    if (object == NULL) return;
    if (object->isMarked) return;

#ifdef DEBUG_LOG_GC
    PRINTERR("%p mark ", (void*)object);
    printObj(object);
    PRINTERR("\n");
#endif

    object->isMarked = true;

    if (vm_objects.grayCapacity < vm_objects.grayCount + 1) {
        vm_objects.grayCapacity = GROW_CAPACITY(vm_objects.grayCapacity);
        vm_objects.grayStack = (Obj**)heap_reallocate(vm_objects.grayStack, sizeof(Obj*) * vm_objects.grayCapacity);

        if (vm_objects.grayStack == NULL) fatalVMError("Failed to allocate gray stack.");
    }

    vm_objects.grayStack[vm_objects.grayCount++] = object;
}

void markValue(Value value) {
    if (isObjValue(value)) {
        markObject(value.as.obj);
    }
    else if (IS_BIG_INT(value)) {
        markObject((Obj *)AS_OBJINT(value));
    }
    markObject((Obj*)value.type);
}

void gc_free(void* ptr) {
    heap_free(ptr);
}

static void markRoots() {
    // ensure partially constructed objects are not deleted
    // todo - log anything after N (e.g. 8) in the list as the allocator may not have passed ownership to GC
    Obj *i = vm_objects.unownedObjects;
    while (i != 0) {
        markObject(i);
        i = i->next;
    }

    markVMRoots();
    markCompilerRoots();
}

static void traceReferences() {
    while (vm_objects.grayCount > 0) {
        Obj* object = vm_objects.grayStack[--vm_objects.grayCount];
        assert(((uintptr_t) object & 7) == 0);
        blackenObject(object);
    }
}

static void sweep() {
    Obj* previous = NULL;
    Obj* object = vm_objects.ownedObjects;
    while (object != NULL) {
        if (object->isMarked) {
            object->isMarked = false;
            previous = object;
            object = object->next;
        } else {
            Obj* unreached = object;
            object = object->next;
            if (previous != NULL) {
                previous->next = object;
            } else {
                vm_objects.ownedObjects = object;
            }

            freeObject(unreached);
        }
    }

    object = vm_objects.unownedObjects;
    while (object != NULL) {
        object->isMarked = false;
        object = object->next;
    }
}

static void collectGarbage() {

#ifdef DEBUG_LOG_GC
    FPRINTMSG(stderr, "-- gc begin\n");
    heap_log_diagnostics();
    size_t before = heap_bytes_allocated();
#endif

    if (!heap_invariant()) {
        fatalVMError("heap invariants do not hold as gc starts");
    }

    markRoots();
    traceReferences();
    vmRemoveUnmarkedRoots();
    sweep();

    size_t after = heap_bytes_allocated();

    size_t candidateGC = after * GC_HEAP_GROW_FACTOR;
    vm_objects.nextGC = candidateGC > ALWAYS_GC_ABOVE ? ALWAYS_GC_ABOVE : candidateGC;

#ifdef DEBUG_LOG_GC
    FPRINTMSG(stderr, "-- gc end\n");
    FPRINTMSG(stderr, "   collected %zu bytes (from %zu to %zu) next at %zu\n",
             before - after, before, after,
             vm_objects.nextGC);
#endif

}

void printObjects() { // todo - not much use as fprintObj() needs vm_objects.mutex
    vm_mutex_enter_blocking(vm_objects.mutex);
    PRINTERR("=== Owned Objects ===\n");
    Obj* object = vm_objects.ownedObjects;
    size_t count = 0;
    while (object != NULL) {
        PRINTERR("%p ", object);
        fprintObj(stderr, object);
        PRINTERR("\n");
        object = object->next;
        count++;
    }
    PRINTERR("=== Unowned Objects ===\n");
    object = vm_objects.unownedObjects;
    size_t unowned_count = 0;
    while (object != NULL) {
        PRINTERR("%p ", object);
        fprintObj(stderr, object);
        PRINTERR("\n");
        object = object->next;
        unowned_count++;
    }
    PRINTERR("=== End Objects (%zu + %zu == %zu) ===\n", count, unowned_count, count+ unowned_count);
}
