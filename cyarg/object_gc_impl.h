#ifndef cyarg_object_gc_impl_h
#define cyarg_object_gc_impl_h

#include "value.h"
#include "object.h"

typedef struct ValueCell ValueCell;
typedef struct DynamicObjArray DynamicObjArray;
typedef struct ObjCompiler ObjCompiler;

// API for the memory management system within the VM
void gc_objects(size_t size_requested);

// API for implementers of gc functionality within the VM
void gc_free(void* ptr);
void markValue(Value value);
void markObject(Obj *);
void markValueCell(ValueCell *);

// functions that are internal to heap management & gc operations.
void freeObject(Obj* object);
void markObjectTree(Obj *, bool doNotDelete);
void markValueCellTree(ValueCell *, bool doNotDelete);
void markValueTree(Value *, bool doNotDelete);
void markDynamicObjArrayTree(DynamicObjArray *, bool doNotDelete);

void markVMRoots();
void markCompiler(ObjCompiler *, bool doNotDelete);
void vmRemoveUnmarkedRoots();

typedef struct ObjSyncGroup ObjSyncGroup;
void markSyncGroup(ObjSyncGroup *, bool doNotDelete);
void gc_freeSyncGroup(ObjSyncGroup* group);

typedef struct ObjChannelContainer ObjChannelContainer;
void markChannel(ObjChannelContainer *, bool doNotDelete);
void gc_freeChannelObject(ObjChannelContainer* channel);

typedef struct ObjScanner ObjScanner;
void markScanner(ObjScanner* scanner, bool doNotDelete);

typedef struct ObjParser ObjParser;
void markParser(ObjParser* parser, bool doNotDelete);
void gc_freeParser(ObjParser* parser);

typedef struct ObjRoutine ObjRoutine;
void markRoutine(ObjRoutine *, bool doNotDelete);

typedef struct ObjPackedStorage ObjPackedStorage;
void markPackedStorage(ObjPackedStorage* storage, bool doNotDelete);
void gc_freePackedStorage(ObjPackedStorage* storage);

typedef struct DynamicObjArray DynamicObjArray;
void markDynamicObjArray(DynamicObjArray* array);
void gc_freeDynamicObjArray(DynamicObjArray* array);

typedef struct ObjFunction ObjFunction;

void printObjects(void);

#endif // cyarg_object_gc_impl_h
