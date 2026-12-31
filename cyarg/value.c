#include "value.h"

#include <stdio.h>
#include <string.h>
#include <inttypes.h>
#include <assert.h>

#include "memory.h"
#include "object.h"
#include "object_gc.h"
#include "yargtype.h"
#include "yargobject.h"
#include "yargstructtype.h"
#include "value_cell.h"
#include "packed_containers.h"
#include "routine.h"
#include "object_gc_impl.h"

bool isObjValue(Value value) {
    if (value.type == &yargTypes.implementation_obj && value.as.obj != NULL) return true;
    else if (is_obj_yargtype(value.type) && value.as.obj != NULL) return true;
    return false;
}

bool isObjType(Value value, ObjType type) {
    return isObjValue(value) && AS_OBJ(value)->type == type;
}

bool is_promotable_to_val(Obj* object) {
    if (object == NULL) return true;

    switch (object->type) {
        case OBJ_STRING:
        case OBJ_INT:
        case OBJ_CLASS:
        case OBJ_YARGTYPE:
            return true;
        default:
            return false;
    }
}

Value as_val(Obj* object) {
    if (!is_promotable_to_val(object)) {
        fatalVMError("Object is not promotable to a value.");
    }
    if (object == NULL) {
        return NIL_VAL;
    } else if (object->type == OBJ_STRING) {
        return TYPED_VAL(object, &yargTypes.string);
    } else if (object->type == OBJ_INT) {
        return TYPED_VAL(object, &yargTypes.integer);
    } else if (object->type == OBJ_CLASS) {
        return TYPED_VAL(object, &yargTypes.class_);
    } else if (object->type == OBJ_YARGTYPE) {
        return TYPED_VAL(object, &yargTypes.type);
    } else {
        fatalVMError("Unsupported object type for as_val: %d", object->type);
        return IMPL_OBJ_VAL(object);
    }
}

bool is_nil(Value value) {
    if (value.type == NULL && value.as.obj == NULL) return true;
    if (value.type == &yargTypes.implementation_obj && value.as.obj != NULL) return false;
    assert(value.type != NULL);
    switch (value.type->yt) {
        case TypePointer:
        case TypeClass:
        case TypeInstance:
        case TypeFunction:
        case TypeRoutine:
        case TypeChannel:
        case TypeSyncGroup:
        case TypeMap:
        case TypeString:
            return value.as.obj == NULL;
        default:
            return false;
    }
}

Value getPlacedValue(PlacedValue placedStorage) {
    TR_ENTRY;
    if (is_placeable_type(placedStorage.type)) {
        Value value = NIL_VAL;
        value.type = placedStorage.type;
        if (placedStorage.type == &yargTypes.dbl) {
            value.as.dbl = *(double*) placedStorage.value;
        } else if (placedStorage.type == &yargTypes.int8) {
            value.as.i8 = *(int8_t*) placedStorage.value;
        } else if (placedStorage.type == &yargTypes.uint8) {
            value.as.ui8 = *(uint8_t*) placedStorage.value;
        } else if (placedStorage.type == &yargTypes.int16) {
            value.as.i16 = *(int16_t*) placedStorage.value;
        } else if (placedStorage.type == &yargTypes.uint16) {
            value.as.ui16 = *(uint16_t*) placedStorage.value;
        } else if (placedStorage.type == &yargTypes.int32) {
            value.as.i32 = *(int32_t*) placedStorage.value;
        } else if (placedStorage.type == &yargTypes.uint32) {
            value.as.ui32 = *(uint32_t*) placedStorage.value;
        } else if (placedStorage.type == &yargTypes.int64) {
            value.as.i64 = *(int64_t*) placedStorage.value;
        } else if (placedStorage.type == &yargTypes.uint64) {
            value.as.ui64 = *(uint64_t*) placedStorage.value;
        } else if (placedStorage.type == &yargTypes.address) {
            value.as.address = *(uintptr_t*) placedStorage.value;
        } else {
            fatalVMError("Unsupported placeable type: %s", placedStorage.type->yt);
        }
        TR_EXIT(0);
        return value;
    } else {
        fatalVMError("Unsupported non-placeable type: %s", placedStorage.type->yt);
    }
    TR_EXIT(0);
    return NIL_VAL;
}

void setPlacedValue(PlacedValue lhs, Value rhs) {
    if (IS_I8(rhs)) {
        *(int8_t*)lhs.value = rhs.as.i8;
    } else if (IS_UI8(rhs)) {
        *(uint8_t*)lhs.value = rhs.as.ui8;
    } else if (IS_I16(rhs)) {
        *(int16_t*)lhs.value = rhs.as.i16;
    } else if (IS_UI16(rhs)) {
        *(uint16_t*)lhs.value = rhs.as.ui16;
    } else if (IS_I32(rhs)) {
        *(int32_t*)lhs.value = rhs.as.i32;
    } else if (IS_UI32(rhs)) {
        *(uint32_t*)lhs.value = rhs.as.ui32;
    } else if (IS_I64(rhs)) {
        *(int64_t*)lhs.value = rhs.as.i64;
    } else if (IS_UI64(rhs)) {
        *(uint64_t*)lhs.value = rhs.as.ui64;
    } else if (IS_ADDRESS(rhs)) {
        *(uintptr_t*)lhs.value = rhs.as.address;
    } else if (IS_DOUBLE(rhs)) {
        *(double*)lhs.value = rhs.as.dbl;
    } else {
        // TODO: review struct, array, and pointer handling
        fatalVMError("Unhandled type in setPlacedValue");
    }
}

Value concrete_typeof(Value a) {
    if (IS_NIL(a)) {
        return NIL_VAL;
    } else if (IS_IMPL_OBJ(a)) {
        fatalVMError("Unexpected object type");
        return NIL_VAL;
    } else {
        return YARGTYPE_VAL(a.type);
    }
}

Value duplicateValue(Value src) {
    if (IS_BIG_INT(src)) {
        Value lhs;
        allocateIntValue(&lhs, AS_BIG_SMALL_INT(src).objInt_->bigInt.d_);
        int_set_t(&AS_BIG_SMALL_INT(src).objInt_->bigInt, AS_INT(lhs));
        AS_BIG_SMALL_INT(lhs).literal_ = AS_INT(src)->literal_;
        AS_INT(lhs)->literal_ = AS_INT(src)->literal_;
        return lhs;
    } else if (IS_STRUCT(src)) {
        return duplicateStruct(src);
    } else if (IS_UNIFORMARRAY(src)) {
        return duplicateArray(src);
    } else if (IS_POINTER(src)) {
        return duplicatePointer(src);
    } else {
        return src;
    }
}

Value defaultValue(Value type) {
    if (IS_NIL(type)) {
        return NIL_VAL;
    } else {
        ObjConcreteYargType* ct = AS_YARGTYPE(type);
        Value v;
        switch (ct->yt) {
            case TypeBool: v = BOOL_VAL(false); break;
            case TypeInt: v = defaultIntValue(); break;
            case TypeDouble: v = DOUBLE_VAL(0); break;
            case TypeInt8: v = I8_VAL(0); break;
            case TypeUint8: v = UI8_VAL(0); break;
            case TypeInt16: v = I16_VAL(0); break;
            case TypeUint16: v = UI16_VAL(0); break;
            case TypeInt32: v = I32_VAL(0); break;
            case TypeUint32: v = UI32_VAL(0); break;
            case TypeInt64: v = I64_VAL(0); break;
            case TypeUint64: v = UI64_VAL(0); break;
            case TypeAddress: v = ADDRESS_VAL(0); break;
            case TypeStruct: return defaultStructValue(ct);
            case TypeArray: return defaultArrayValue(ct);
            case TypePointer: return defaultPointerValue(ct);
            case TypeMap:
            case TypeString:
            case TypeClass:
            case TypeInstance:
            case TypeFunction:
            case TypeRoutine:
            case TypeChannel:
            case TypeSyncGroup:
            case TypeYargType:
            case TypeImplementationObj:
                return NIL_VAL;
        }
        return v;
    }
}

void initDynamicValueArray(DynamicValueArray* array) {
    array->values = NULL;
    array->capacity = 0;
    array->count = 0;
    array->stash = NIL_VAL;
}

void appendToDynamicValueArray(DynamicValueArray* array, Value value) {
    array->stash = value;

    if (array->capacity < array->count + 1) {
        int oldCapacity = array->capacity;
        array->capacity = GROW_CAPACITY(oldCapacity);
        array->values = GROW_ARRAY(Value, array->values, array->capacity);
    }

    array->values[array->count] = value;
    array->count++;
    array->stash = NIL_VAL;
}

void freeDynamicValueArray(DynamicValueArray* array) {
    gc_free(array->values);
    initDynamicValueArray(array);
}

ObjString* concatenateStrings(ObjString* a, ObjString* b) {

    int length = a->length + b->length;
    char* chars = ALLOCATE(char, length + 1);
    memcpy(chars, a->chars, a->length);
    memcpy(chars + a->length, b->chars, b->length);
    chars[length] = '\0';

    ObjString* result = takeString(chars, length);
    return result;
}

static int doubleToString(char *s, int n, double value) {
    return snprintf(s, n, "%#g", value);
}

static int i32ToString(char *s, int n, int32_t value) {
    return snprintf(s, n, "%d", value);
}

static int ui32ToString(char *s, int n, uint32_t value) {
    return snprintf(s, n, "%u", value);
}

static int i64ToString(char *s, int n, int64_t value) {
    return snprintf(s, n, "%" PRId64, value);
}

static int ui64ToString(char *s, int n, uint64_t value) {
    return snprintf(s, n, "%" PRIu64, value);
}

static int addressToString(char *s, int n, uintptr_t value) {
    return snprintf(s, n, "%p", (void*)value);
}

static int arrayToString(char *s, int n, Value arrayVal) {
    const ObjConcreteYargTypeArray* arrayType = (const ObjConcreteYargTypeArray*)arrayVal.type;

    int l = snprintValue(s, n, &YARGTYPE_VAL(arrayType));
    l += snprintf(s + l, n - l, ":[");

    for (int i = 0; i < arrayType->cardinality; i++) {
        Value element = arrayElement(arrayVal, i);
        l += snprintValue(s + l, n - l, &element);

        if (i < arrayType->cardinality - 1) {
            l += snprintf(s + l, n - l, ", ");
        }
    }
    l += snprintf(s + l, n - l, "]");
    return l;
}

static int pointerToString(char *s, int n, Value ptrVal) {
    const ObjConcreteYargTypePointer* ptrType = (const ObjConcreteYargTypePointer*)ptrVal.type;
    const ObjPackedContainer* ptr = AS_PACKEDCONTAINER(ptrVal);

    Value targetType = ptrType->target_type ? YARGTYPE_VAL(ptrType->target_type) : NIL_VAL;
    ObjString* targetTypeStr = valueToString(targetType);

    size_t string_length = targetTypeStr->length;
    string_length += DECIMAL_DIGITS_BOUND(uintptr_t) + 4; // "<*%s:%p>"

    char* chars = ALLOCATE(char, string_length + 1);
    int l = snprintf(chars, string_length + 1, "<*%s:%p>", targetTypeStr->chars, ptr->loc);

    return l;
}

static int structToString(char *s, int n, Value stVal) {
    const ObjConcreteYargTypeStruct* structType = (const ObjConcreteYargTypeStruct*)stVal.type;
    int l = snprintf(s, n, "struct{|%zu:%zu|", structType->field_count, structType->storage_size);
    for (size_t i = 0; i < structType->field_count; i++) {
        Value f = structField(stVal, i);
        ObjString* fieldStr = valueToString(f);
        vm_value_owned(&f);

        if (i == structType->field_count - 1) {
            l += snprintf(s + l, n - l, "%s ", fieldStr->chars);
        } else {
        l += snprintf(s + l, n - l, "%s; ", fieldStr->chars);
        }
    }
    l += snprintf(s + l, n - l, "}");
    return l;
}

int snprintValue(char *s, int n, Value const *v) {
    int l;
    if (is_nil(*v)) {
        l = snprintf(s, n, "nil");
    } else if (v->type == &yargTypes.implementation_obj) {
        l = snprintObj(s, n, v->as.obj);
    } else {
        switch (v->type->yt) {
        case TypeBool:     l = snprintf(s, n, AS_BOOL(*v) ? "true" : "false"); break;
        case TypeDouble:   l = doubleToString(s, n, AS_DOUBLE(*v)); break;
        case TypeInt8:     l = i32ToString(s, n, AS_I8(*v)); break;
        case TypeUint8:    l = ui32ToString(s, n, AS_UI8(*v)); break;
        case TypeInt16:    l = i32ToString(s, n, AS_I16(*v)); break;
        case TypeUint16:   l = ui32ToString(s, n, AS_UI16(*v)); break;
        case TypeInt32:    l = i32ToString(s, n, AS_I32(*v)); break;
        case TypeUint32:   l = ui32ToString(s, n, AS_UI32(*v)); break;
        case TypeInt64:    l = i64ToString(s, n, AS_I64((*v))); break;
        case TypeUint64:   l = ui64ToString(s, n, AS_UI64(*v)); break;
        case TypeAddress:  l = addressToString(s, n, AS_ADDRESS(*v)); break;
        case TypeArray:    l = arrayToString(s, n, *v); break;
        case TypeStruct:   l = structToString(s, n, *v); break;
        case TypeYargType: l = snprintObj(s, n, v->as.obj); break;
        case TypePointer:  l = pointerToString(s, n, *v); break;
        case TypeInt: {
            char const *is = int_to_s(AS_INT(*v), s, n);
            l = (int)strlen(is);
            memmove(s, is, l + 1);
        }
            break;
        case TypeMap:
        case TypeString:
        case TypeRoutine:
        case TypeClass:
        case TypeInstance:
        case TypeFunction:
        case TypeChannel:
        case TypeSyncGroup: l = snprintObj(s, n, v->as.obj); break;
        default:            l = 0; s[0] = 0; break;
        }
    }

    return l;
}

ObjString* valueToString(Value value) {
    char s[512];
    int l = snprintValue(s, 512, &value);
    return copyString(s, l);
}

bool valuesEqual(Value a, Value b) {
    if (a.type != b.type) return false;
    if (is_nil(a) && is_nil(b)) return true;

    switch (a.type->yt) {
        case TypeBool:     return AS_BOOL(a) == AS_BOOL(b);
        case TypeDouble:   return AS_DOUBLE(a) == AS_DOUBLE(b);
        case TypeInt8:     return AS_I8(a) == AS_I8(b);
        case TypeUint8:    return AS_UI8(a) == AS_UI8(b);
        case TypeInt16:    return AS_I16(a) == AS_I16(b);
        case TypeUint16:   return AS_UI16(a) == AS_UI16(b);
        case TypeInt32:    return AS_I32(a) == AS_I32(b);
        case TypeUint32:   return AS_UI32(a) == AS_UI32(b);
        case TypeInt64:    return AS_I64(a) == AS_I64(b);
        case TypeUint64:   return AS_UI64(a) == AS_UI64(b);
        case TypeAddress:  return AS_ADDRESS(a) == AS_ADDRESS(b);
        case TypeArray:    return arraysEqual(a, b);
        case TypeStruct:   return structsEqual(a, b);
        case TypeYargType: return typesEqual(AS_YARGTYPE(a), AS_YARGTYPE(b));
        case TypePointer:  return pointersEqual(a, b);
        case TypeInt:      return int_is(AS_INT(a), AS_INT(b)) == INT_EQ;
        case TypeMap:
        case TypeString:
        case TypeRoutine:
        case TypeClass:
        case TypeInstance:
        case TypeFunction:
        case TypeChannel:
        case TypeSyncGroup:
        case TypeImplementationObj:
            return AS_OBJ(a) == AS_OBJ(b);
    }
    assert(false && "Unhandled value type in valuesEqual");
    return false;
}

bool is_positive_integer(Value a) {
    if (IS_UI32(a) || IS_UI16(a) || IS_UI8(a)) {
        return true;
    } else if (IS_I32(a) && AS_I32(a) >= 0) {
        return true;
    } else if (IS_I16(a) && AS_I16(a) >= 0) {
        return true;
    } else if (IS_I8(a) && AS_I8(a) >= 0) {
        return true;
#if IS_64BIT
    } else if (IS_UI64(a)) {
        return true;
    } else if (IS_I64(a) && AS_I64(a) >= 0) {
        return true;
    } else if (IS_SMALL_INT(a)) {
        return AS_BIG_SMALL_INT(a).i_.neg_ == false;
    } else if (IS_INT(a)) {
        return int_is_range(AS_INT(a), 0, UINT64_MAX) == INT_WITHIN;
    }
#else
    } else if (IS_UI64(a) && AS_UI64(a) <= UINT32_MAX) {
        return true;
    } else if (IS_I64(a) && AS_I64(a) >= 0 && AS_I64(a) <= UINT32_MAX) {
        return true;
    } else if (IS_SMALL_INT(a)) {
        return AS_BIG_SMALL_INT(a).i_.neg_ == false;
    } else if (IS_INT(a)) {
        return int_is_range(AS_INT(a), 0, UINT32_MAX) == INT_WITHIN;
    }
#endif
    return false;
}

size_t as_positive_integer(Value a) {
    if (IS_I32(a)) {
        return AS_I32(a);
    } else if (IS_I8(a)) {
        return AS_I8(a);
    } else if (IS_I16(a)) {
        return AS_I16(a);
#if IS_64BIT
    } else if (IS_I64(a)) {
        return AS_I64(a);
#else
    } else if (IS_I64(a) && AS_I64(a) <= UINT32_MAX) {
        return (uint32_t) AS_I64(a);
#endif
    } else if (IS_UI32(a)) {
        return AS_UI32(a);
    } else if (IS_UI8(a)) {
        return AS_UI8(a);
    } else if (IS_UI16(a)) {
        return AS_UI16(a);
#if IS_64BIT
    } else if (IS_UI64(a)) {
        return AS_UI64(a);
    } else if (IS_SMALL_INT(a)) {
        uint32_t* i = AS_BIG_SMALL_INT(a).i_.w_;
        return (size_t) *i;
    } else if (IS_INT(a)) {
        if (int_is_range(AS_INT(a), 0, UINT64_MAX) == INT_WITHIN) {
            return int_to_u64(AS_INT(a));
        }
    }
#else
    } else if (IS_UI64(a) && AS_UI64(a) <= UINT32_MAX) {
        return (uint32_t) AS_UI64(a);
    } else if (IS_SMALL_INT(a)) {
        uint32_t* i = AS_BIG_SMALL_INT(a).i_.w_;
        return (size_t) *i;
    } else if (IS_INT(a)) {
        if (int_is_range(AS_INT(a), 0, UINT32_MAX) == INT_WITHIN) {
            return int_to_u32(AS_INT(a));
        }
    }
#endif
    fatalVMError("Value is not a positive integer.");
    return 0;
}

void allocateIntValue(Value *newBigSmallInt, size_t numDigits) {
    TR_ENTRY;
    newBigSmallInt->type = &yargTypes.integer;
    BigSmallInt *bsi = &newBigSmallInt->as.bigSmallInt;
    if (numDigits > 2) {
        bsi->objInt_ = allocateIntObject(numDigits);
        bsi->obj_ = true;
    } else {
        (void) int_init_concrete2(&bsi->i_);
    }
    TR_EXITR(0, 1);
}

void allocateIntValueFromCuint64(Value *newBigSmallInt, uint64_t number) {
    TR_ENTRY;
    size_t numDigits;
    if (number < UINT16_MAX) {
        numDigits = 1;
    } else if (number < UINT32_MAX) {
        numDigits = 2;
    } else {
        numDigits = sizeof(uint64_t) / sizeof(uint16_t);
    }
    allocateIntValue(newBigSmallInt, numDigits);
    int_set_u(number, AS_INT(*newBigSmallInt));
    TR_EXITR(0, 1);
}
