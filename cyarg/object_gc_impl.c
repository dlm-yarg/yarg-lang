#include "object_gc_impl.h"

#include "common.h"
#include "heap.h"
#include "object.h"
#include "keyvaluestore.h"

#include "chunk.h"
#include "value_cell.h"
#include "vmobject.h"
#include "ast.h"
#include "yargobject.h"
#include "channel.h"
#include "packed_containers.h"
#include "yargtype.h"
#include "yargstructtype.h"
#include "routine.h"

static void markDynamicValueArray(DynamicValueArray *, bool doNotDelete);
static void markExpr(Obj *, bool doNotDelete);
static void markStmt(Obj *, bool doNotDelete);
static void gc_freeDynamicValueArray(DynamicValueArray *);

// Our GC implementation needs to reach into the details of every object.
// This file implements those details for objects that declare their structure
// in their headers.
// Objects that declare their structure in a .c must provide (if needed) a mark & free
// function.

void markValue(Value value) {
    markValueTree(&value, false);
}

void markObject(Obj *o) {
    markObjectTree(o, false);
}

void markValueCell(ValueCell *value) {
    markValueCellTree(value, false);
}


void markValueCellTree(ValueCell *cell, bool doNotDelete) {
    if (cell == NULL) return;
    markValueTree(&cell->value, doNotDelete);
    markObjectTree((Obj*)cell->cellType, doNotDelete);
}


void markDynamicObjArrayTree(DynamicObjArray *array, bool doNotDelete) {
    for (int i = 0; i < array->objectCount; i++) {
        markObjectTree(array->objects[i], doNotDelete);
    }
}

void markDynamicObjArray(DynamicObjArray* array) {
    for (int i = 0; i < array->objectCount; i++) {
        markObjectTree(array->objects[i], false);
    }
}

void markObjectTree(Obj *object, bool doNotDelete) {
    assert(((uintptr_t) object & 7) == 0);
    if (object == NULL || object->isMarked) return;

#ifdef DEBUG_LOG_GC
    PRINTERR("%p mark ", (void*)object);
    printObj(object);
    PRINTERR("\n");
#endif

    if (doNotDelete) {
        object->isMarked = true;
    } else if (!object->isOwned) {
        object->isMarked = true;
        doNotDelete = true;
    }

    switch (object->type) {
    case OBJ_BOUND_METHOD: {
        ObjBoundMethod* bound = (ObjBoundMethod*)object;
        markValueTree(&bound->reciever, doNotDelete);
        markObjectTree((Obj*)bound->method, doNotDelete);
        break;
    }
    case OBJ_CLASS: {
        ObjClass* klass = (ObjClass*)object;
        markObjectTree((Obj*)klass->name, doNotDelete);
        if (doNotDelete) keyValueStoreMark(&klass->methods, doNotDelete);
        break;
    }
    case OBJ_CLOSURE: {
        ObjClosure* closure = (ObjClosure*)object;
        markObjectTree((Obj*)closure->function, doNotDelete);
        for (int i = 0; i < closure->cUpvalueCount; i++) {
            markObjectTree((Obj*)closure->upvalues[i], doNotDelete);
        }
        break;
    }
    case OBJ_FUNCTION: {
        ObjFunction* function = (ObjFunction*)object;
        markObjectTree((Obj*)function->fName, doNotDelete);
        markDynamicValueArray(&function->chunk.constants, doNotDelete);
        break;
    }
    case OBJ_INSTANCE: {
        ObjInstance* instance = (ObjInstance*)object;
        markObjectTree((Obj*)instance->klass, doNotDelete);
        keyValueStoreMark(&instance->fields, doNotDelete);
        break;
    }
    case OBJ_UPVALUE:
        markValueCellTree(&((ObjUpvalue*)object)->closed, doNotDelete);
        break;
    case OBJ_ROUTINE: {
        ObjRoutine* routine = (ObjRoutine*)object;
        markRoutine(routine, doNotDelete);
        break;
    }
    case OBJ_PACKEDSTORAGE: {
        ObjPackedStorage* storage = (ObjPackedStorage*)object;
        markPackedStorage(storage, doNotDelete);
        break;
    }
    case OBJ_PACKEDCONTAINER: {
        ObjOwningPackedContainer* container = (ObjOwningPackedContainer*)object;
        markObjectTree((Obj*)container->storage, doNotDelete);
        break;
    }
    case OBJ_UNOWNED_PACKEDCONTAINER: break;
    case OBJ_NATIVE: break;
    case OBJ_BUILTIN: break;
    case OBJ_CHANNELCONTAINER: {
        ObjChannelContainer* channel = (ObjChannelContainer*)object;
        markChannel(channel, doNotDelete);
        break;
    }
    case OBJ_STRING: break;
    case OBJ_INT: break;
    case OBJ_MAP: {
        ObjMap *map = (ObjMap *)object;
        markObjectTree((Obj *)map->type, doNotDelete);
        keyValueStoreMark(&map->entries, doNotDelete);
        break;
    }
    case OBJ_YARGTYPE: break;
    case OBJ_YARGTYPE_ARRAY: {
        ObjConcreteYargTypeArray* type = (ObjConcreteYargTypeArray*)object;
        markObjectTree((Obj *)type->element_type, doNotDelete);
        break;
    }
    case OBJ_YARGTYPE_STRUCT: {
        ObjConcreteYargTypeStruct* type = (ObjConcreteYargTypeStruct*)object;
        keyValueStoreMark(&type->field_names, doNotDelete);
        for (int i = 0; i < type->field_count; i++) {
            ObjConcreteYargType* field_type = type->field_types[i];
            markObjectTree((Obj*)field_type, doNotDelete);
        }
        break;
    }
    case OBJ_YARGTYPE_POINTER: {
        ObjConcreteYargTypePointer* type = (ObjConcreteYargTypePointer*)object;
        markObjectTree((Obj*)type->target_type, doNotDelete);
        break;
    }
    case OBJ_YARGTYPE_MAP: {
        ObjConcreteYargTypeMap* type = (ObjConcreteYargTypeMap*)object;
        markObjectTree((Obj*)type->key_type, doNotDelete);
        markObjectTree((Obj*)type->value_type, doNotDelete);
        break;
    }
    case OBJ_SYNCGROUP: markSyncGroup((ObjSyncGroup*)object, doNotDelete); break;
    case OBJ_STACKSLICE: break;
    case OBJ_AST: {
        ObjAst* ast = (ObjAst*)object;
        markObjectTree((Obj*)ast->statements, doNotDelete);
        break;
    }
    case OBJ_PLACEALIAS: {
        ObjPlaceAlias* alias = (ObjPlaceAlias*)object;
        markObjectTree((Obj*)alias->name, doNotDelete);
        markObjectTree((Obj*)alias->location, doNotDelete);
        break;
    }
    case OBJ_STMT_YIELD: // fall through
    case OBJ_STMT_RETURN:
    case OBJ_STMT_PRINT:
    case OBJ_STMT_ERROR:
    case OBJ_STMT_EXPRESSION: {
        markStmt(object, doNotDelete);
        markObjectTree((Obj*)((ObjStmtExpression*)object)->expression, doNotDelete);
        break;
    }
    case OBJ_STMT_POKE: {
        markStmt(object, doNotDelete);
        ObjStmtPoke* stmt = (ObjStmtPoke*)object;
        markObjectTree((Obj*)stmt->location, doNotDelete);
        markObjectTree((Obj*)stmt->offset, doNotDelete);
        markObjectTree((Obj*)stmt->assignment, doNotDelete);
        break;
    }
    case OBJ_STMT_VARDECLARATION: {
        markStmt(object, doNotDelete);
        ObjStmtVarDeclaration* stmt = (ObjStmtVarDeclaration*)object;
        markObjectTree((Obj*)stmt->name, doNotDelete);
        markObjectTree((Obj*)stmt->type, doNotDelete);
        markObjectTree((Obj*)stmt->initialiser, doNotDelete);
        break;
    }
    case OBJ_STMT_FIELDDECLARATION: {
        markStmt(object, doNotDelete);
        ObjStmtFieldDeclaration* stmt = (ObjStmtFieldDeclaration*)object;
        markObjectTree((Obj*)stmt->name, doNotDelete);
        markObjectTree((Obj*)stmt->type, doNotDelete);
        markObjectTree((Obj*)stmt->offset, doNotDelete);
        break;
    }
    case OBJ_STMT_PLACEDECLARATION: {
        markStmt(object, doNotDelete);
        ObjStmtPlaceDeclaration* stmt = (ObjStmtPlaceDeclaration*)object;
        markObjectTree((Obj*)stmt->type, doNotDelete);
        markDynamicObjArrayTree(&stmt->aliases, doNotDelete);
        break;
    }
    case OBJ_STMT_BLOCK: {
        ObjStmtBlock* block = (ObjStmtBlock*)object;
        markObjectTree((Obj*)block->stmt.nextStmt, doNotDelete);
        markObjectTree((Obj*)block->statements, doNotDelete);
        break;
    }
    case OBJ_STMT_IF: {
        ObjStmtIf* ctrl = (ObjStmtIf*)object;
        markObjectTree((Obj*)ctrl->stmt.nextStmt, doNotDelete);
        markObjectTree((Obj*)ctrl->test, doNotDelete);
        markObjectTree((Obj*)ctrl->ifStmt, doNotDelete);
        markObjectTree((Obj*)ctrl->elseStmt, doNotDelete);
        break;
    }
    case OBJ_STMT_FUNDECLARATION: {
        ObjStmtFunDeclaration* fun = (ObjStmtFunDeclaration*)object;
        markStmt(object, doNotDelete);
        markObjectTree((Obj*)fun->name, doNotDelete);
        markObjectTree((Obj*)fun->body, doNotDelete);
        markDynamicObjArrayTree(&fun->parameters, doNotDelete);
        break;
    }
    case OBJ_STMT_WHILE: {
        ObjStmtWhile* loop = (ObjStmtWhile*)object;
        markObjectTree((Obj*)loop->stmt.nextStmt, doNotDelete);
        markObjectTree((Obj*)loop->test, doNotDelete);
        markObjectTree((Obj*)loop->loop, doNotDelete);
        break;
    }
    case OBJ_STMT_FOR: {
        ObjStmtFor* loop = (ObjStmtFor*)object;
        markObjectTree((Obj*)loop->stmt.nextStmt, doNotDelete);
        markObjectTree((Obj*)loop->condition, doNotDelete);
        markObjectTree((Obj*)loop->initializer, doNotDelete);
        markObjectTree((Obj*)loop->loopExpression, doNotDelete);
        markObjectTree((Obj*)loop->body, doNotDelete);
        break;
    }
    case OBJ_STMT_CLASSDECLARATION: {
        ObjStmtClassDeclaration* decl = (ObjStmtClassDeclaration*)object;
        markStmt(object, doNotDelete);
        markObjectTree((Obj*)decl->name, doNotDelete);
        markObjectTree((Obj*)decl->superclass, doNotDelete);
        markDynamicObjArrayTree(&decl->methods, doNotDelete);
        break;
    }
    case OBJ_EXPR_OPERATION: {
        markExpr(object, doNotDelete);
        ObjExprOperation* expr = (ObjExprOperation*)object;
        markObjectTree((Obj*)expr->rhs, doNotDelete);
        markObjectTree((Obj*)expr->assignment, doNotDelete);
        break;
    }
    case OBJ_EXPR_GROUPING: {
        ObjExprGrouping* expr = (ObjExprGrouping*)object;
        markObjectTree((Obj*)expr->expr.nextExpr, doNotDelete);
        markObjectTree((Obj*)expr->expression, doNotDelete);
        break;
    }
    case OBJ_EXPR_NAMEDVARIABLE: {
        markExpr(object, doNotDelete);
        ObjExprNamedVariable* var = (ObjExprNamedVariable*)object;
        markObjectTree((Obj*)var->assignment, doNotDelete);
        markObjectTree((Obj*)var->name, doNotDelete);
        break;
    }
    case OBJ_EXPR_VALUE_LITERAL: {
        markExpr(object, doNotDelete);
        ObjExprValueLiteral* lit = (ObjExprValueLiteral*)object;
        markValueTree(&lit->value, doNotDelete);
        break;
    }
    case OBJ_EXPR_CALL_BUILTIN: {
        markExpr(object, doNotDelete);
        ObjExprCallBuiltin* call = (ObjExprCallBuiltin*)object;
        markObjectTree((Obj*)call->callee, doNotDelete);
        markDynamicObjArrayTree(&call->arguments, doNotDelete);
        break;
    }
    case OBJ_EXPR_CALL: {
        markExpr(object, doNotDelete);
        ObjExprCall* call = (ObjExprCall*)object;
        markDynamicObjArrayTree(&call->arguments, doNotDelete);
        break;
    }
    case OBJ_EXPR_COLLECTION_INITIALIZER: {
        markExpr(object, doNotDelete);
        ObjExprCollectionInitializer* collection = (ObjExprCollectionInitializer*)object;
        markDynamicObjArrayTree(&collection->initializers, doNotDelete);
        markObjectTree((Obj*)collection->cardinality, doNotDelete);
        break;
    }
    case OBJ_EXPR_COLLECTION_ELEMENT: {
        markExpr(object, doNotDelete);
        ObjExprCollectionElement* collection = (ObjExprCollectionElement*)object;
        markObjectTree((Obj*)collection->element, doNotDelete);
        markObjectTree((Obj*)collection->assignment, doNotDelete);
        break;
    }
    case OBJ_EXPR_BUILTIN: {
        markExpr(object, doNotDelete);
        break;
    }
    case OBJ_EXPR_DOT: {
        markExpr(object, doNotDelete);
        ObjExprDot* expr = (ObjExprDot*)object;
        markObjectTree((Obj*)expr->name, doNotDelete);
        markObjectTree((Obj*)expr->assignment, doNotDelete);
        markObjectTree((Obj*)expr->offset, doNotDelete);
        markObjectTree((Obj*)expr->call, doNotDelete);
        break;
    }
    case OBJ_EXPR_SUPER: {
        markExpr(object, doNotDelete);
        ObjExprSuper* expr = (ObjExprSuper*)object;
        markObjectTree((Obj*)expr->name, doNotDelete);
        markObjectTree((Obj*)expr->call, doNotDelete);
        break;
    }
    case OBJ_EXPR_TYPE: {
        markExpr(object, doNotDelete);
        break;
    }
    case OBJ_EXPR_TYPE_STRUCT: {
        markExpr(object, doNotDelete);
        ObjExprTypeStruct* expr = (ObjExprTypeStruct*)object;
        markDynamicValueArray(&expr->fieldsByIndex, doNotDelete);
        break;
    }
    case OBJ_EXPR_TYPE_INDEXED_COLLECTION: {
        markExpr(object, doNotDelete);
        ObjExprTypeIndexedCollection* collection = (ObjExprTypeIndexedCollection*)object;
        markObjectTree((Obj*)collection->indexing, doNotDelete);
        break;
    }
    case OBJ_EXPR_PAIR: {
        markExpr(object, doNotDelete);
        ObjExprPair* pair = (ObjExprPair*)object;
        markObjectTree((Obj*)pair->a, doNotDelete);
        markObjectTree((Obj*)pair->b, doNotDelete);
        break;
    }
    case OBJ_SCANNER: markScanner((ObjScanner*)object, doNotDelete); break;
    case OBJ_PARSER: markParser((ObjParser*)object, doNotDelete); break;
    case OBJ_COMPILER: markCompiler((ObjCompiler *)object, doNotDelete); break;
    default: break;
    }
}

void markValueTree(Value *value, bool doNotDelete) {
    if (isObjValue(*value)) {
        markObjectTree(value->as.obj, doNotDelete);
    }
    else if (IS_BIG_INT(*value)) {
        markObjectTree(&value->as.bigSmallInt.objInt_->obj, doNotDelete);
    }
    markObjectTree((Obj *)value->type, doNotDelete);
}

void gc_freeDynamicObjArray(DynamicObjArray* array) {
    gc_free(array->objects);
}

void freeObject(Obj* object) {
#ifdef DEBUG_LOG_GC
    PRINTERR("%p freeObject type %d\n", (void*)object, object->type);
#endif

    switch (object->type) {
    case OBJ_BOUND_METHOD: break;
    case OBJ_CLASS: {
        ObjClass* klass = (ObjClass*)object;
        keyValueStoreGCFree(&klass->methods);
        break;
    }
    case OBJ_CLOSURE: heap_free(((ObjClosure*)object)->upvalues); break;
    case OBJ_FUNCTION: freeFunction((ObjFunction *)object); break;
    case OBJ_INSTANCE: {
        ObjInstance* instance = (ObjInstance*)object;
        keyValueStoreGCFree(&instance->fields);
        break;
    }
    case OBJ_NATIVE: break;
    case OBJ_BUILTIN: break;
    case OBJ_ROUTINE: gc_freeRoutine((ObjRoutine*)object); break;
    case OBJ_STRING: heap_free(((ObjString*)object)->chars); break;
    case OBJ_UPVALUE: break;
    case OBJ_CHANNELCONTAINER: gc_freeChannelObject((ObjChannelContainer*)object); break;
    case OBJ_PACKEDSTORAGE: gc_freePackedStorage((ObjPackedStorage*)object); break;
    case OBJ_UNOWNED_PACKEDCONTAINER: break;
    case OBJ_PACKEDCONTAINER: break;
    case OBJ_MAP: {
        ObjMap* map = (ObjMap*)object;
        keyValueStoreGCFree(&map->entries);
        break;
    }
    case OBJ_YARGTYPE: break;
    case OBJ_YARGTYPE_ARRAY: break;
    case OBJ_YARGTYPE_STRUCT: {
        ObjConcreteYargTypeStruct* t = (ObjConcreteYargTypeStruct*)object;
        heap_free(t->field_types);
        heap_free(t->field_indexes);
        keyValueStoreGCFree(&t->field_names);
        break;
    }
    case OBJ_YARGTYPE_MAP: break;
    case OBJ_YARGTYPE_POINTER: break;
    case OBJ_SYNCGROUP: gc_freeSyncGroup((ObjSyncGroup*)object); break;
    case OBJ_STACKSLICE: break;
    case OBJ_AST: break;
    case OBJ_PLACEALIAS: break;
    case OBJ_STMT_RETURN: break;
    case OBJ_STMT_YIELD: break;
    case OBJ_STMT_PRINT: break;
    case OBJ_STMT_EXPRESSION: break;
    case OBJ_STMT_ERROR: break;
    case OBJ_STMT_POKE: break;
    case OBJ_STMT_VARDECLARATION: break;
    case OBJ_STMT_FIELDDECLARATION: break;
    case OBJ_STMT_PLACEDECLARATION: {
        ObjStmtPlaceDeclaration* stmt = (ObjStmtPlaceDeclaration*)object;
        gc_freeDynamicObjArray(&stmt->aliases);
        break;
    }
    case OBJ_STMT_BLOCK: break;
    case OBJ_STMT_IF: break;
    case OBJ_STMT_FUNDECLARATION: {
        ObjStmtFunDeclaration* fun = (ObjStmtFunDeclaration*)object;
        gc_freeDynamicObjArray(&fun->parameters);
        break;
    }
    case OBJ_STMT_WHILE: break;
    case OBJ_STMT_FOR: break;
    case OBJ_STMT_CLASSDECLARATION: {
        ObjStmtClassDeclaration* decl = (ObjStmtClassDeclaration*)object;
        gc_freeDynamicObjArray(&decl->methods);
        break;
    }
    case OBJ_EXPR_VALUE_LITERAL: break;
    case OBJ_EXPR_OPERATION: break;
    case OBJ_EXPR_GROUPING: break;
    case OBJ_EXPR_NAMEDVARIABLE: break;
    case OBJ_EXPR_CALL_BUILTIN: {
        ObjExprCallBuiltin* call = (ObjExprCallBuiltin*)object;
        gc_freeDynamicObjArray(&call->arguments);
        break;
    }
    case OBJ_EXPR_CALL: {
        ObjExprCall* call = (ObjExprCall*)object;
        gc_freeDynamicObjArray(&call->arguments);
        break;
    }
    case OBJ_EXPR_COLLECTION_INITIALIZER: {
        ObjExprCollectionInitializer* init = (ObjExprCollectionInitializer*)object;
        gc_freeDynamicObjArray(&init->initializers);
        break;
    }
    case OBJ_EXPR_COLLECTION_ELEMENT: break;
    case OBJ_EXPR_PAIR: break;
    case OBJ_EXPR_BUILTIN: break;
    case OBJ_EXPR_DOT: break;
    case OBJ_EXPR_SUPER: break;
    case OBJ_EXPR_TYPE: break;
    case OBJ_EXPR_TYPE_STRUCT: {
        ObjExprTypeStruct* expr = (ObjExprTypeStruct*)object;
        gc_freeDynamicValueArray(&expr->fieldsByIndex);
        break;
    }
    case OBJ_EXPR_TYPE_INDEXED_COLLECTION: break;
    case OBJ_INT: break;
    case OBJ_SCANNER: break;
    case OBJ_PARSER: gc_freeParser((ObjParser*)object); break;
    default: break; // todo - log
    }
//    printf("free %d %p m%do%d\n", (int)object->type, object, object->isMarked, object->isOwned);
    heap_free(object);
}

void markDynamicValueArray(DynamicValueArray* array, bool doNotDelete) {
    for (int i = 0; i < array->count; i++) {
        markValueTree(&array->values[i], doNotDelete);
    }
    markValueTree(&array->stash, doNotDelete);
}

void markExpr(Obj* expr, bool doNotDelete) {
    markObjectTree((Obj*)((ObjExpr*)expr)->nextExpr, doNotDelete);
}

void markStmt(Obj* stmt, bool doNotDelete) {
    markObjectTree((Obj*)((ObjStmt*)stmt)->nextStmt, doNotDelete);
}

void gc_freeDynamicValueArray(DynamicValueArray* array) {
    heap_free(array->values);
}
