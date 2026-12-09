#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#if HAS_PTHREAD
  #include <pthread.h>
#endif /* HAS_PTHREAD */
#include <limits.h>

#include "output_internal.h"
#include "w2c2_base.h"
#include "c.h"
#include "c_name.h"
#include "c_file.h"
#include "instruction.h"
#include "typestack.h"
#include "stackdeclarations.h"
#include "labelstack.h"

static const char localNamePrefix = 'l';
static const char globalNamePrefix = 'g';
static const char memoryNamePrefix = 'm';
static const char tableNamePrefix = 't';
static const char stackNamePrefix = 's';
static const char labelNamePrefix = 'L';
static const char* const resultName = "result";

static const char* const valueTypeNames[wasmValueType_count] = {
    "U32", "U64", "F32", "F64", "V128", "wasmTableEntry", "wasmExternRef"
};

static const char* const signedTypeNames[2] = {
    "I32", "I64"
};

static const char* const shiftMaskStrings[2] = {
    "31", "63"
};

static const char valueTypeStackNames[wasmValueType_count] = {
    'i', 'j', 'f', 'd', 'v', 'r', 'e'
};

static const char* const indentation = "  ";

static
void
wasmCWriteFunctionTypeName(
    WasmOutput* file,
    const char* moduleName,
    const U32 typeIndex
) {
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "FuncType");
    wasmOutputU32(file, typeIndex);
}

static
void
wasmCWriteFunctionTypes(
    WasmOutput* file,
    const WasmModule* module,
    const char* moduleName,
    const bool declarations,
    const bool pretty
) {
    U32 typeIndex = 0;
    wasmOutputString(file, "#if W2C2_RUNTIME_CHECKS\n");
    for (; typeIndex < module->functionTypes.count; typeIndex++) {
        const WasmFunctionType type = module->functionTypes.functionTypes[typeIndex];
        if (declarations) {
            wasmOutputString(file, "extern ");
        }
        wasmOutputString(file, "const wasmFuncType ");
        wasmCWriteFunctionTypeName(file, moduleName, typeIndex);
        if (!declarations) {
            U32 index = 0;
            wasmOutputString(file, pretty ? " = {" : "={");
            wasmOutputU32(file, type.parameterCount);
            wasmOutputString(file, pretty ? ", \"" : ",\"");
            for (; index < type.parameterCount; index++) {
                wasmOutputChar(file, valueTypeStackNames[type.parameterTypes[index]]);
            }
            wasmOutputString(file, pretty ? "\", " : "\",");
            wasmOutputU32(file, type.resultCount);
            wasmOutputString(file, pretty ? ", \"" : ",\"");
            for (index = 0; index < type.resultCount; index++) {
                wasmOutputChar(file, valueTypeStackNames[type.resultTypes[index]]);
            }
            wasmOutputString(file, "\"}");
        }
        wasmOutputString(file, ";\n");
    }
    wasmOutputString(file, "#endif\n\n");
}

static
void
wasmCWriteStringContents(
    WasmOutput* file,
    const char* string,
    const size_t length
) {
    const U8* cursor = (const U8*)string;
    const U8* start = cursor;
    const U8* end;
    if (length == 0) {
        return;
    }
    end = cursor + length;
    for (; cursor < end; cursor++) {
        const U8 c = *cursor;
        if (c == '"' || c == '\\' || c == '?' || c < 0x20 || c >= 0x7F) {
            U8 escape[4];
            size_t escapeLength;
            wasmOutputWrite(file, start, (size_t)(cursor - start));
            escape[0] = '\\';
            if (c == '"' || c == '\\' || c == '?') {
                /* Escape question marks to prevent C89 trigraph conversion. */
                escape[1] = c;
                escapeLength = 2;
            } else {
                /* Three octal digits keep following digits out of the escape. */
                escape[1] = (U8)('0' + (c >> 6));
                escape[2] = (U8)('0' + ((c >> 3) & 7));
                escape[3] = (U8)('0' + (c & 7));
                escapeLength = 4;
            }
            wasmOutputWrite(file, escape, escapeLength);
            start = cursor + 1;
        }
    }
    wasmOutputWrite(file, start, (size_t)(cursor - start));
}

static
W2C2_INLINE
bool
wasmCWriteLocalName(
    WasmOutput* file,
    const U32 localIndex
) {
    wasmOutputChar(file, localNamePrefix);
    wasmOutputU32(file, localIndex);
    return !file->failed;
}

static
W2C2_INLINE
void
wasmCWriteGlobalName(
    WasmOutput* file,
    const U32 globalIndex
) {
    wasmOutputChar(file, globalNamePrefix);
    wasmOutputU32(file, globalIndex);
}


static
W2C2_INLINE
bool
wasmCWriteGlobalUse(
    WasmOutput* file,
    const WasmModule* module,
    const U32 globalIndex,
    const bool reference
) {
    if (globalIndex < module->globalImports.length) {
        if (!reference) {
            wasmOutputString(file, "(*");
        }
        wasmOutputString(file, "i->");
        wasmCWriteGlobalName(file, globalIndex);
        if (!reference) {
            wasmOutputChar(file, ')');
        }
    } else {
        if (reference) {
            wasmOutputChar(file, '&');
        }
        wasmOutputString(file, "i->");
        wasmCWriteGlobalName(file, globalIndex);
    }
    return !file->failed;
}

static
W2C2_INLINE
void
wasmCWriteMemoryName(
    WasmOutput* file,
    const U32 memoryIndex
) {
    wasmOutputChar(file, memoryNamePrefix);
    wasmOutputU32(file, memoryIndex);
}

static
W2C2_INLINE
bool
wasmCWriteMemoryUse(
    WasmOutput* file,
    const U32 memoryIndex,
    const char *variableName,
    const bool reference
) {
    if (variableName == NULL) {
        variableName = "i";
    }

    if (!reference) {
        wasmOutputString(file, "(*");
    }
    wasmOutputString(file, variableName);
    wasmOutputString(file, "->");
    wasmCWriteMemoryName(file, memoryIndex);
    if (!reference) {
        wasmOutputChar(file, ')');
    }
    return !file->failed;
}

static
void
wasmCWriteTableName(
    WasmOutput* file,
    const U32 tableIndex
) {
    wasmOutputChar(file, tableNamePrefix);
    wasmOutputU32(file, tableIndex);
}

static
W2C2_INLINE
bool
wasmCWriteTableUse(
    WasmOutput* file,
    const WasmModule* module,
    const U32 tableIndex,
    const bool reference
) {
    if (tableIndex < module->tableImports.length) {
        if (!reference) {
            wasmOutputString(file, "(*");
        }
        wasmOutputString(file, "i->");
        wasmCWriteTableName(file, tableIndex);
        if (!reference) {
            wasmOutputChar(file, ')');
        }
    } else {
        if (reference) {
            wasmOutputChar(file, '&');
        }
        wasmOutputString(file, "i->");
        wasmCWriteTableName(file, tableIndex);
    }
    return !file->failed;
}

static
W2C2_INLINE
bool
wasmCWriteFunctionUse(
    WasmOutput* file,
    const WasmModule* module,
    const char* moduleName,
    const U32 functionIndex,
    const bool reference,
    const bool prefix
) {
    if (reference) {
        wasmOutputChar(file, '&');
    }
    if (functionIndex < module->functionImports.length) {
        const WasmFunctionImport import = module->functionImports.imports[functionIndex];
        wasmCWriteFunctionImportName(file, prefix ? moduleName : NULL, import.module, import.name);
    } else {
        wasmCWriteFunctionName(file, prefix ? moduleName : NULL, functionIndex);
    }
    return !file->failed;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteReference(
    WasmOutput* file,
    const WasmModule* module,
    const char* moduleName,
    const WasmOpcode opcode,
    const WasmReferenceImmediate immediate,
    const bool multipleModules
) {
    if (opcode == wasmOpcodeRefNull) {
        wasmOutputString(file, immediate.type == wasmValueTypeExternRef ? "wasmNullExternRef" : "wasmNullFuncRef");
    } else if (opcode == wasmOpcodeGlobalGet) {
        MUST (wasmCWriteGlobalUse(file, module, immediate.index, false))
    } else {
        const U32 index = immediate.index;
        const U32 typeIndex = index < module->functionImports.length
            ? module->functionImports.imports[index].functionTypeIndex
            : module->functions.functions[index - module->functionImports.length].functionTypeIndex;
        wasmOutputString(file, "wasmFuncRefTyped((wasmFunc)");
        MUST (wasmCWriteFunctionUse(file, module, moduleName, index, true, multipleModules))
        wasmOutputString(file, ",&i->common,&");
        wasmCWriteFunctionTypeName(file, moduleName, typeIndex);
        wasmOutputChar(file, ')');
    }
    return !file->failed;
}

static
void
wasmCWriteElementSegmentName(
    WasmOutput* file,
    const U32 index
) {
    wasmOutputString(file, "elementSegment");
    wasmOutputU32(file, index);
}

static
W2C2_INLINE
bool
wasmCWriteStackName(
    WasmOutput* file,
    const U32 stackIndex,
    const WasmValueType valueType
) {
    wasmOutputChar(file, stackNamePrefix);
    wasmOutputChar(file, valueTypeStackNames[valueType]);
    wasmOutputU32(file, stackIndex);
    return !file->failed;
}

static
W2C2_INLINE
bool
WARN_UNUSED_RESULT
wasmCWriteLabelName(
    WasmOutput* output,
    const U32 labelIndex
) {
    wasmOutputChar(output, labelNamePrefix);
    wasmOutputU32(output, labelIndex);
    return !output->failed;
}

static
void
wasmCWriteResultName(
    WasmOutput* output,
    const WasmFunctionType type
) {
    U32 index;
    wasmOutputString(output, "w2c2_result_");
    for (index = 0; index < type.resultCount; index++) {
        wasmOutputChar(output, valueTypeStackNames[type.resultTypes[index]]);
    }
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteReturnType(
    WasmOutput* output,
    const WasmFunctionType type
) {
    if (type.resultCount == 0) {
        wasmOutputString(output, "void");
    } else if (type.resultCount == 1) {
        wasmOutputString(output, valueTypeNames[type.resultTypes[0]]);
    } else {
        wasmOutputString(output, "struct ");
        wasmCWriteResultName(output, type);
    }
    return !output->failed;
}

static
void
wasmCWriteResultTypes(
    WasmOutput* output,
    const WasmModule* module,
    const bool pretty
) {
    U32 index;
    for (index = 0; index < module->functionTypes.count; index++) {
        const WasmFunctionType type = module->functionTypes.functionTypes[index];
        U32 item;
        if (type.resultCount < 2) {
            continue;
        }
        wasmOutputString(output, "#ifndef ");
        wasmCWriteResultName(output, type);
        wasmOutputString(output, "_DEFINED\n#define ");
        wasmCWriteResultName(output, type);
        wasmOutputString(output, "_DEFINED\nstruct ");
        wasmCWriteResultName(output, type);
        wasmOutputString(output, " {\n");
        for (item = 0; item < type.resultCount; item++) {
            if (pretty) {
                wasmOutputString(output, indentation);
            }
            wasmOutputString(output, valueTypeNames[type.resultTypes[item]]);
            wasmOutputString(output, " v");
            wasmOutputU32(output, item);
            wasmOutputString(output, ";\n");
        }
        wasmOutputString(output, "};\n#endif\n\n");
    }
}

static
void
wasmCWriteLocalsDeclarations(
    WasmOutput* file,
    const WasmModule* module,
    const WasmFunction function,
    const bool pretty
) {
    const WasmFunctionType functionType = module->functionTypes.functionTypes[function.functionTypeIndex];
    const U32 parameterCount = functionType.parameterCount;
    const U32 localsDeclarationCount = function.localsDeclarations.declarationCount;

    U32 localIndex = 0;
    U32 localsDeclarationIndex = 0;
    for (; localsDeclarationIndex < localsDeclarationCount; localsDeclarationIndex++) {
        const WasmLocalsDeclaration localsDeclaration =
            function.localsDeclarations.declarations[localsDeclarationIndex];

        for (; localIndex < localsDeclaration.endIndex; localIndex++) {
            if (pretty) {
                wasmOutputString(file, indentation);
            }
            wasmOutputString(file, valueTypeNames[localsDeclaration.type]);
            wasmOutputChar(file, ' ');
            wasmCWriteLocalName(file, parameterCount + localIndex);
            if (localsDeclaration.type == wasmValueTypeV128 || localsDeclaration.type == wasmValueTypeFuncRef) {
                wasmOutputString(file, pretty ? " = {0};\n" : "={0};\n");
            } else {
                wasmOutputString(file, pretty ? " = 0;\n" : "=0;\n");
            }
        }
    }
}

typedef struct WasmCControlFrame {
    WasmOpcode opcode;
    /* Whether the construct began in unreachable code. */
    bool ignore;
    WasmBlockSignature signature;
    /* Whether the other arm can reach the end of an if. */
    bool armReachable;
} WasmCControlFrame;

ARRAY_TYPE(WasmCControlStack, WasmCControlFrame, wasmCControlStack, frames, frame)
ARRAY_TYPE(WasmCIndices, U32, wasmCIndices, indices, index)

typedef struct WasmCInsertion {
    size_t offset;
    U32 indent;
} WasmCInsertion;

ARRAY_TYPE(WasmCInsertions, WasmCInsertion, wasmCInsertions, insertions, insertion)

typedef struct WasmCInstanceUses {
    WasmCIndices memories;
    WasmCIndices tables;
    WasmCIndices globals;
    WasmCIndices cachedMemories;
    WasmCInsertions insertions;
} WasmCInstanceUses;

static
bool
WARN_UNUSED_RESULT
wasmCIndicesInclude(WasmCIndices* indices, const U32 value) {
    size_t index;
    for (index = 0; index < indices->length; index++) {
        if (indices->indices[index] == value) {
            return true;
        }
    }
    return wasmCIndicesAppend(indices, value);
}

typedef struct WasmCFunctionWriter {
    WasmOutput* output;
    OutputBuffer* buffer;
    WasmDiagnosticContext* diagnostics;
    WasmTypeStack* typeStack;
    WasmStackDeclarations* stackDeclarations;
    WasmLabelStack* labelStack;
    WasmCControlStack* controlStack; /* NULL for constant expressions. */
    const WasmModule* module;
    const char* moduleName;
    WasmFunction function;
    Buffer* code;
    U8* codeStart;
    U32 indent;
    bool ignore;
    bool pretty;
    bool debug;
    bool multipleModules;
    WasmDebugLines* debugLines;
    bool* usesSIMD;
    WasmCInstanceUses* instanceUses;
} WasmCFunctionWriter;

static
bool
wasmCCanCacheMemory(const WasmModule* module, const U32 memoryIndex) {
    const size_t memoryImportCount = module->memoryImports.length;
    size_t definedMemoryIndex;
    if (memoryIndex < memoryImportCount) {
        return !module->memoryImports.imports[memoryIndex].shared;
    }
    definedMemoryIndex = memoryIndex - memoryImportCount;
    return definedMemoryIndex < module->memories.count
        && !module->memories.memories[definedMemoryIndex].shared;
}

static
bool
WARN_UNUSED_RESULT
wasmCRecordMemoryRefresh(const WasmCFunctionWriter* writer) {
    WasmCInsertion refresh;
    /* A call or grow immediately before the function end has no cache users. */
    if (writer->code->length == 1 && writer->code->data[0] == wasmOpcodeEnd) {
        return true;
    }
    /* Uses after a call may not have been visited yet.
     * Insert refreshes once the complete function's cache uses are known. */
    refresh.offset = writer->buffer->length;
    refresh.indent = writer->indent;
    return wasmCInsertionsAppend(&writer->instanceUses->insertions, refresh);
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteFunctionMemoryUse(
    const WasmCFunctionWriter* writer,
    const U32 memoryIndex
) {
    MUST (wasmCIndicesInclude(&writer->instanceUses->memories, memoryIndex))
    wasmCWriteMemoryName(writer->output, memoryIndex);
    return !writer->output->failed;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteFunctionTableUse(
    const WasmCFunctionWriter* writer,
    const U32 tableIndex
) {
    if (tableIndex >= writer->module->tableImports.length) {
        return wasmCWriteTableUse(writer->output, writer->module, tableIndex, true);
    }
    MUST (wasmCIndicesInclude(&writer->instanceUses->tables, tableIndex))
    wasmCWriteTableName(writer->output, tableIndex);
    return !writer->output->failed;
}

static
WasmGlobalType
wasmCGetGlobalType(const WasmModule* module, const U32 globalIndex) {
    return globalIndex < module->globalImports.length
        ? module->globalImports.imports[globalIndex].globalType
        : module->globals.globals[globalIndex - module->globalImports.length].type;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteFunctionGlobalUse(
    const WasmCFunctionWriter* writer,
    const U32 globalIndex
) {
    const WasmGlobalType type = wasmCGetGlobalType(writer->module, globalIndex);
    /* Constant expressions run during initialization.
     * Defined mutable globals already use a fixed offset from the instance. */
    if (writer->instanceUses == NULL
        || (type.mutable && globalIndex >= writer->module->globalImports.length)) {
        return wasmCWriteGlobalUse(writer->output, writer->module, globalIndex, false);
    }
    MUST (wasmCIndicesInclude(&writer->instanceUses->globals, globalIndex))
    if (type.mutable) wasmOutputString(writer->output, "(*");
    wasmCWriteGlobalName(writer->output, globalIndex);
    if (type.mutable) wasmOutputChar(writer->output, ')');
    return !writer->output->failed;
}

static
W2C2_INLINE
bool
WARN_UNUSED_RESULT
wasmCWriteIndent(
    const WasmCFunctionWriter* writer
) {
    if (writer->pretty) {
        const U32 indent = writer->indent;
        U32 index = 0;
        for (; index <= indent; index++) {
            wasmOutputString(writer->output, indentation);
            MUST (!writer->output->failed)
        }
    }
    return !writer->output->failed;
}

static
W2C2_INLINE
bool
WARN_UNUSED_RESULT
wasmCWrite(
    const WasmCFunctionWriter* writer,
    const char* string
) {
    wasmOutputString(writer->output, string);
    return !writer->output->failed;
}


static
W2C2_INLINE
bool
WARN_UNUSED_RESULT
wasmCWriteChar(
    const WasmCFunctionWriter* writer,
    const char c
) {
    wasmOutputChar(writer->output, c);
    return !writer->output->failed;
}

static
W2C2_INLINE
bool
WARN_UNUSED_RESULT
wasmCWriteAssign(
    const WasmCFunctionWriter* writer
) {
    if (writer->pretty) {
        return wasmCWrite(writer, " = ");
    } else {
        return wasmCWriteChar(writer, '=');
    }
}

static
W2C2_INLINE
bool
WARN_UNUSED_RESULT
wasmCWriteComma(
    const WasmCFunctionWriter* writer
) {
    if (writer->pretty) {
        return wasmCWrite(writer, ", ");
    } else {
        return wasmCWriteChar(writer, ',');
    }
}

static
W2C2_INLINE
bool
WARN_UNUSED_RESULT
wasmCWritePlus(
    const WasmCFunctionWriter* writer
) {
    if (writer->pretty) {
        return wasmCWrite(writer, " + ");
    } else {
        return wasmCWriteChar(writer, '+');
    }
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteCallResults(
    const WasmCFunctionWriter* writer,
    const WasmFunctionType functionType
) {
    U32 resultIndex;
    for (resultIndex = 0; resultIndex < functionType.resultCount; resultIndex++) {
        const WasmValueType resultType = functionType.resultTypes[resultIndex];
        if (functionType.resultCount > 1) {
            const U32 resultStackIndex = assertSizeU32(writer->typeStack->length);
            MUST (wasmStackDeclarationsSet(writer->stackDeclarations, resultStackIndex, resultType))
            MUST (wasmCWriteIndent(writer))
            MUST (wasmCWriteStackName(writer->output, resultStackIndex, resultType))
            MUST (wasmCWriteAssign(writer))
            MUST (wasmCWrite(writer, resultName))
            MUST (wasmCWrite(writer, ".v"))
            wasmOutputU32(writer->output, resultIndex);
            MUST (wasmCWrite(writer, ";\n"))
        }
        MUST (wasmTypeStackAppend(writer->typeStack, resultType))
    }
    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteCallExpr(
    WasmCFunctionWriter* writer
) {
    WasmCallInstruction instruction;
    if (!wasmCallInstructionRead(writer->code, &instruction)) {
        wasmDiagnosticReportInvalidInstruction(
            writer->diagnostics,
            wasmDiagnosticOpcodeUnprefixed,
            (U32)wasmOpcodeCall
        );
        return false;
    }

    if (!writer->ignore) {
        WasmFunctionType functionType;
        MUST (wasmModuleGetFunctionType(writer->module, instruction.funcIndex, &functionType))
        {
            const U32 parameterCount = functionType.parameterCount;
            const U32 resultCount = functionType.resultCount;

            MUST (wasmCWriteIndent(writer))

            if (resultCount > 1) {
                MUST (wasmCWrite(writer, "{\n"))
                writer->indent++;
                MUST (wasmCWriteIndent(writer))
                MUST (wasmCWriteReturnType(writer->output, functionType))
                MUST (wasmCWriteChar(writer, ' '))
                MUST (wasmCWrite(writer, resultName))
                MUST (wasmCWrite(writer, ";\n"))
                MUST (wasmCWriteIndent(writer))
                MUST (wasmCWrite(writer, resultName))
                MUST (wasmCWriteAssign(writer))
            } else if (resultCount == 1) {
                const WasmValueType resultType = functionType.resultTypes[0];

                const U32 resultStackIndex = assertSizeU32(writer->typeStack->length - parameterCount);

                MUST (wasmStackDeclarationsSet(writer->stackDeclarations, resultStackIndex, resultType))
                MUST (wasmCWriteStackName(writer->output, resultStackIndex, resultType))
                MUST (wasmCWriteAssign(writer))
            }

            MUST (wasmCWriteFunctionUse(
                writer->output,
                writer->module,
                writer->moduleName,
                instruction.funcIndex,
                false,
                writer->multipleModules
            ))

            MUST (wasmCWrite(writer, "(instance"))
            {
                U32 parameterIndex = 0;
                for (; parameterIndex < parameterCount; parameterIndex++) {
                    const WasmValueType parameterType = functionType.parameterTypes[parameterIndex];
                    const U32 paramStackIndex = wasmTypeStackGetTopIndex(
                        writer->typeStack,
                        parameterCount - parameterIndex - 1
                    );
                    MUST (wasmCWriteComma(writer))
                    MUST (wasmCWriteStackName(writer->output, paramStackIndex, parameterType))
                }
            }
            MUST (wasmCWrite(writer, ");\n"))

            MUST (wasmCRecordMemoryRefresh(writer))
            wasmTypeStackDrop(writer->typeStack, parameterCount);
            MUST (wasmCWriteCallResults(writer, functionType))
            if (resultCount > 1) {
                writer->indent--;
                MUST (wasmCWriteIndent(writer))
                MUST (wasmCWrite(writer, "}\n"))
            }
        }
    }

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteStackArguments(
    const WasmCFunctionWriter* writer,
    const U32 count
) {
    U32 index;
    for (index = 0; index < count; index++) {
        const U32 slot = wasmTypeStackGetTopIndex(writer->typeStack, count - index - 1);
        MUST (wasmCWriteComma(writer))
        MUST (wasmCWriteStackName(writer->output, slot, writer->typeStack->valueTypes[slot]))
    }
    return true;
}

static
W2C2_INLINE
void
wasmCWriteTableType(
    WasmOutput* file,
    const WasmValueType elementType
) {
    wasmOutputString(file, elementType == wasmValueTypeExternRef ? "wasmExternTable" : "wasmTable");
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteTableCall(
    const WasmCFunctionWriter* writer,
    const char* operation,
    const U32 tableIndex,
    const U32 parameterCount,
    const WasmValueType resultType
) {
    if (!writer->ignore) {
        const WasmValueType elementType = wasmModuleGetTableType(writer->module, tableIndex);
        const U32 base = assertSizeU32(writer->typeStack->length - parameterCount);
        MUST (wasmCWriteIndent(writer))
        if (resultType != wasmValueType_count) {
            MUST (wasmStackDeclarationsSet(writer->stackDeclarations, base, resultType))
            MUST (wasmCWriteStackName(writer->output, base, resultType))
            MUST (wasmCWriteAssign(writer))
        }
        wasmCWriteTableType(writer->output, elementType);
        MUST (wasmCWrite(writer, operation))
        MUST (wasmCWriteChar(writer, '('))
        MUST (wasmCWriteFunctionTableUse(writer, tableIndex))
        MUST (wasmCWriteStackArguments(writer, parameterCount))
        MUST (wasmCWrite(writer, ");\n"))
        wasmTypeStackDrop(writer->typeStack, parameterCount);
        if (resultType != wasmValueType_count) {
            MUST (wasmTypeStackAppend(writer->typeStack, resultType))
        }
    }
    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteTableCopyExpr(
    const WasmCFunctionWriter* writer,
    const WasmMiscOpcode opcode
) {
    U32 destination;
    U32 source;
    if (opcode == wasmMiscOpcodeTableInit) {
        MUST (leb128ReadU32(writer->code, &source))
        MUST (leb128ReadU32(writer->code, &destination))
    } else {
        MUST (leb128ReadU32(writer->code, &destination))
        MUST (leb128ReadU32(writer->code, &source))
    }
    if (!writer->ignore) {
        const WasmValueType elementType = wasmModuleGetTableType(writer->module, destination);
        MUST (wasmCWriteIndent(writer))
        wasmCWriteTableType(writer->output, elementType);
        MUST (wasmCWrite(writer, opcode == wasmMiscOpcodeTableInit ? "Init(" : "Copy("))
        MUST (wasmCWriteFunctionTableUse(writer, destination))
        MUST (wasmCWriteComma(writer))
        if (opcode == wasmMiscOpcodeTableInit) {
            const WasmElementSegment segment = writer->module->elementSegments.elementSegments[source];
            const U32 count = segment.mode == wasmElementSegmentPassive ? segment.elementCount : 0;
            if (count != 0) {
                MUST (wasmCWrite(writer, "i->"))
                wasmCWriteElementSegmentName(writer->output, source);
            } else {
                MUST (wasmCWrite(writer, "NULL"))
            }
            MUST (wasmCWrite(writer, ",WASM_ELEMENT_SEGMENT_SIZE(i,"))
            wasmOutputU32(writer->output, source);
            MUST (wasmCWriteChar(writer, ','))
            wasmOutputU32(writer->output, count);
            MUST (wasmCWriteChar(writer, ')'))
        } else {
            MUST (wasmCWriteFunctionTableUse(writer, source))
        }
        MUST (wasmCWriteStackArguments(writer, 3))
        MUST (wasmCWrite(writer, ");\n"))
        wasmTypeStackDrop(writer->typeStack, 3);
    }
    return true;
}

/* A NULL module name selects wasmModuleInstance*. */
static
bool
wasmCWriteParameters(
    WasmOutput* file,
    const char* moduleName,
    const WasmFunctionType functionType,
    const bool writeParameterNames,
    const bool pretty
) {
    wasmOutputChar(file, '(');
    if (moduleName != NULL) {
        wasmCWriteModuleName(file, moduleName);
        wasmOutputString(file, "Instance*");
        if (writeParameterNames) {
            wasmOutputString(file, pretty ? " i" : "i");
        }
    } else {
        wasmOutputString(file, writeParameterNames ? "wasmModuleInstance* instance" : "wasmModuleInstance*");
    }
    {
        U32 parameterIndex = 0;
        for (; parameterIndex < functionType.parameterCount; parameterIndex++) {
            const WasmValueType parameterType = functionType.parameterTypes[parameterIndex];
            const char* parameterTypeName = valueTypeNames[parameterType];
            if (pretty) {
                wasmOutputString(file, ", ");
            } else {
                wasmOutputChar(file, ',');
            }
            wasmOutputString(file, parameterTypeName);
            if (writeParameterNames) {
                wasmOutputChar(file, ' ');
                wasmCWriteLocalName(file, parameterIndex);
            }
        }
    }
    wasmOutputChar(file, ')');
    return !file->failed;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteCallIndirectExpr(
    WasmCFunctionWriter* writer
) {
    WasmCallIndirectInstruction instruction;
    if (!wasmCallIndirectInstructionRead(writer->code, &instruction)) {
        wasmDiagnosticReportInvalidInstruction(
            writer->diagnostics,
            wasmDiagnosticOpcodeUnprefixed,
            (U32)wasmOpcodeCallIndirect
        );
        return false;
    }

    if (!writer->ignore) {
        const WasmFunctionType functionType = writer->module->functionTypes.functionTypes[instruction.functionTypeIndex];

        const U32 parameterCount = functionType.parameterCount;
        const U32 resultCount = functionType.resultCount;
        MUST (wasmCWriteIndent(writer))
        MUST (wasmCWrite(writer, "{\n"))
        writer->indent++;
        MUST (wasmCWriteIndent(writer))
        if (resultCount > 1) {
            MUST (wasmCWriteReturnType(writer->output, functionType))
            MUST (wasmCWriteChar(writer, ' '))
            MUST (wasmCWrite(writer, resultName))
            MUST (wasmCWrite(writer, ";\n"))
            MUST (wasmCWriteIndent(writer))
        }
        MUST (wasmCWrite(writer, "wasmTableEntry entry"))
        MUST (wasmCWriteAssign(writer))
        MUST (wasmCWrite(writer, "wasmTableGet("))
        MUST (wasmCWriteFunctionTableUse(writer, instruction.tableIndex))
        MUST (wasmCWriteComma(writer))
        {
            const U32 stackIndex0 = wasmTypeStackGetTopIndex(writer->typeStack, 0);
            MUST (wasmCWriteStackName(writer->output, stackIndex0, wasmValueTypeI32))
        }
        MUST (wasmCWriteComma(writer))
        MUST (wasmCWrite(writer, "&"))
        wasmCWriteFunctionTypeName(writer->output, writer->moduleName, instruction.functionTypeIndex);
        MUST (wasmCWrite(writer, ");\n"))
        MUST (wasmCWriteIndent(writer))

        if (resultCount > 1) {
            MUST (wasmCWrite(writer, resultName))
            MUST (wasmCWriteAssign(writer))
        } else if (resultCount == 1) {
            const WasmValueType resultType = functionType.resultTypes[0];

            const U32 resultStackIndex = assertSizeU32(writer->typeStack->length - parameterCount - 1);

            MUST (wasmStackDeclarationsSet(writer->stackDeclarations, resultStackIndex, resultType))
            MUST (wasmCWriteStackName(writer->output, resultStackIndex, resultType))
            MUST (wasmCWriteAssign(writer))
        }

        MUST (wasmCWrite(writer, "(("))
        MUST (wasmCWriteReturnType(writer->output, functionType))
        MUST (wasmCWrite(writer, " (*)"))

        MUST (wasmCWriteParameters(
            writer->output, NULL, functionType, false, writer->pretty
        ))

        MUST (wasmCWrite(writer, ")entry.func)(entry.instance"))

        {
            U32 parameterIndex = 0;
            for (; parameterIndex < parameterCount; parameterIndex++) {
                const WasmValueType parameterType = functionType.parameterTypes[parameterIndex];
                const U32 paramStackIndex = wasmTypeStackGetTopIndex(
                    writer->typeStack,
                    parameterCount - parameterIndex
                );
                MUST (wasmCWriteComma(writer))
                MUST (wasmCWriteStackName(writer->output, paramStackIndex, parameterType))
            }
        }
        MUST (wasmCWrite(writer, ");\n"))

        MUST (wasmCRecordMemoryRefresh(writer))
        wasmTypeStackDrop(writer->typeStack, parameterCount + 1);
        MUST (wasmCWriteCallResults(writer, functionType))
        writer->indent--;
        MUST (wasmCWriteIndent(writer))
        MUST (wasmCWrite(writer, "}\n"))
    }

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteLocalGetExpr(
    const WasmCFunctionWriter* writer
) {
    WasmLocalInstruction instruction;
    if (!wasmLocalInstructionRead(writer->code, &instruction)) {
        wasmDiagnosticReportInvalidInstruction(
            writer->diagnostics,
            wasmDiagnosticOpcodeUnprefixed,
            (U32)wasmOpcodeLocalGet
        );
        return false;
    }

    if (!writer->ignore) {
        WasmValueType localType = 0;
        const bool gotType = wasmModuleFunctionGetLocalType(
            writer->module,
            writer->function,
            instruction.localIndex,
            &localType
        );
        if (!gotType) {
            wasmDiagnosticReportInvalidLocalIndex(
                writer->diagnostics,
                wasmDiagnosticOpcodeUnprefixed,
                (U32)wasmOpcodeLocalGet,
                instruction.localIndex
            );
            return false;
        }
        MUST (wasmTypeStackAppend(writer->typeStack, localType))
        {
            const U32 stackIndex0 = wasmTypeStackGetTopIndex(writer->typeStack, 0);
            MUST (wasmStackDeclarationsSet(writer->stackDeclarations, stackIndex0, localType))

            MUST (wasmCWriteIndent(writer))
            MUST (wasmCWriteStackName(writer->output, stackIndex0, localType))
            MUST (wasmCWriteAssign(writer))
            MUST (wasmCWriteLocalName(writer->output, instruction.localIndex))
            MUST (wasmCWrite(writer, ";\n"))
        }
    }

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteLocalAssignmentExpr(
    const WasmCFunctionWriter* writer,
    const WasmOpcode opcode
) {
    WasmLocalInstruction instruction;
    if (!wasmLocalInstructionRead(writer->code, &instruction)) {
        wasmDiagnosticReportInvalidInstruction(
            writer->diagnostics,
            wasmDiagnosticOpcodeUnprefixed,
            (U32)opcode
        );
        return false;
    }

    if (!writer->ignore) {
        WasmValueType localType = 0;
        const bool gotType = wasmModuleFunctionGetLocalType(
            writer->module,
            writer->function,
            instruction.localIndex,
            &localType
        );
        if (!gotType) {
            wasmDiagnosticReportInvalidLocalIndex(
                writer->diagnostics,
                wasmDiagnosticOpcodeUnprefixed,
                (U32)opcode,
                instruction.localIndex
            );
            return false;
        }
        {
            const U32 stackIndex0 = wasmTypeStackGetTopIndex(writer->typeStack, 0);
            MUST (wasmStackDeclarationsSet(writer->stackDeclarations, stackIndex0, localType))

            MUST (wasmCWriteIndent(writer))
            MUST (wasmCWriteLocalName(writer->output, instruction.localIndex))
            MUST (wasmCWriteAssign(writer))
            MUST (wasmCWriteStackName(writer->output, stackIndex0, localType))
            MUST (wasmCWrite(writer, ";\n"))
        }
        if (opcode == wasmOpcodeLocalSet) {
            wasmTypeStackDrop(writer->typeStack, 1);
        }
    }

    return true;
}


static
bool
WARN_UNUSED_RESULT
wasmCWriteGlobalGetExpr(
    const WasmCFunctionWriter* writer
) {
    static const WasmOpcode opcode = wasmOpcodeGlobalGet;

    WasmGlobalInstruction instruction;
    if (!wasmGlobalInstructionRead(writer->code, &instruction)) {
        wasmDiagnosticReportInvalidInstruction(
            writer->diagnostics,
            wasmDiagnosticOpcodeUnprefixed,
            (U32)opcode
        );
        return false;
    }

    if (!writer->ignore) {
        WasmValueType globalType = 0;
        const bool gotType = wasmModuleGetGlobalType(
            writer->module,
            instruction.globalIndex,
            &globalType
        );
        if (!gotType) {
            wasmDiagnosticReportInvalidGlobalIndex(
                writer->diagnostics,
                wasmDiagnosticOpcodeUnprefixed,
                (U32)opcode,
                instruction.globalIndex
            );
            return false;
        }
        MUST (wasmTypeStackAppend(writer->typeStack, globalType))
        {
            const U32 stackIndex0 = wasmTypeStackGetTopIndex(writer->typeStack, 0);
            MUST (wasmStackDeclarationsSet(writer->stackDeclarations, stackIndex0, globalType))

            MUST (wasmCWriteIndent(writer))
            MUST (wasmCWriteStackName(writer->output, stackIndex0, globalType))
            MUST (wasmCWriteAssign(writer))
            MUST (wasmCWriteFunctionGlobalUse(writer, instruction.globalIndex))
            MUST (wasmCWrite(writer, ";\n"))
        }
    }

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteGlobalSetExpr(
    const WasmCFunctionWriter* writer
) {
    static const WasmOpcode opcode = wasmOpcodeGlobalSet;

    WasmGlobalInstruction instruction;
    if (!wasmGlobalInstructionRead(writer->code, &instruction)) {
        wasmDiagnosticReportInvalidInstruction(
            writer->diagnostics,
            wasmDiagnosticOpcodeUnprefixed,
            (U32)opcode
        );
        return false;
    }

    if (!writer->ignore) {
        WasmValueType globalType = 0;
        const bool gotType = wasmModuleGetGlobalType(
            writer->module,
            instruction.globalIndex,
            &globalType
        );
        if (!gotType) {
            wasmDiagnosticReportInvalidGlobalIndex(
                writer->diagnostics,
                wasmDiagnosticOpcodeUnprefixed,
                (U32)opcode,
                instruction.globalIndex
            );
            return false;
        }
        {
            const U32 stackIndex0 = wasmTypeStackGetTopIndex(writer->typeStack, 0);
            MUST (wasmStackDeclarationsSet(writer->stackDeclarations, stackIndex0, globalType))

            MUST (wasmCWriteIndent(writer))
            MUST (wasmCWriteFunctionGlobalUse(writer, instruction.globalIndex))
            MUST (wasmCWriteAssign(writer))
            MUST (wasmCWriteStackName(writer->output, stackIndex0, globalType))
            MUST (wasmCWrite(writer, ";\n"))
        }
        wasmTypeStackDrop(writer->typeStack, 1);
    }

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteLiteral(
    WasmOutput* output,
    const WasmValueType valueType,
    const WasmValue value,
    WasmDiagnosticContext* diagnostics
) {
    switch (valueType) {
        case wasmValueTypeI32: {
            wasmOutputI32(output, value.i32);
            wasmOutputChar(output, 'U');
            break;
        }
        case wasmValueTypeI64: {
            wasmOutputString(output, "W2C2_LL(");
            wasmOutputI64(output, value.i64);
            wasmOutputString(output, "U)");
            break;
        }
        case wasmValueTypeF32: {
            wasmOutputString(output, "f32_reinterpret_i32(0x");
            wasmOutputU32Hex(output, (U32)value.i32);
            wasmOutputString(output, "U)");
            break;
        }
        case wasmValueTypeF64: {
            wasmOutputString(output, "f64_reinterpret_i64(W2C2_LL(0x");
            wasmOutputU64Hex(output, (U64)value.i64);
            wasmOutputString(output, "U))");
            break;
        }
        case wasmValueTypeV128: {
            U32 lane = 0;
            wasmOutputString(output, "w2c2_v128_const(");
            for (; lane < 16; lane++) {
                if (lane != 0) wasmOutputChar(output, ',');
                wasmOutputI32(output, value.v128[lane] < 128
                    ? (I32)value.v128[lane] : (I32)value.v128[lane] - 256);
            }
            wasmOutputChar(output, ')');
            break;
        }
        default:
            wasmDiagnosticReportUnsupportedValueType(diagnostics, valueType);
            return false;
    }

    return !output->failed;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteConstExpr(
    const WasmCFunctionWriter* writer,
    const WasmOpcode opcode
) {
    WasmConstInstruction instruction;
    if (!wasmConstInstructionRead(writer->code, opcode, &instruction)) {
        wasmDiagnosticReportInvalidInstruction(
            writer->diagnostics,
            wasmDiagnosticOpcodeUnprefixed,
            (U32)opcode
        );
        return false;
    }

    if (!writer->ignore) {
        const WasmValueType resultType = wasmOpcodeResultType(opcode);

        MUST (wasmTypeStackAppend(writer->typeStack, resultType))
        {
            const U32 stackIndex0 = wasmTypeStackGetTopIndex(writer->typeStack, 0);
            MUST (wasmStackDeclarationsSet(writer->stackDeclarations, stackIndex0, resultType))
            MUST (wasmCWriteIndent(writer))
            MUST (wasmCWriteStackName(writer->output, stackIndex0, resultType))
            MUST (wasmCWriteAssign(writer))
            MUST (wasmCWriteLiteral(writer->output, resultType, instruction.value, writer->diagnostics))
            MUST (wasmCWrite(writer, ";\n"))
        }
    }

    return true;
}

typedef enum WasmCMemoryAccess {
    wasmCMemoryAccessScalar,
    wasmCMemoryAccessAtomic,
    wasmCMemoryAccessSIMD
} WasmCMemoryAccess;

static
bool
WARN_UNUSED_RESULT
wasmCWriteMemoryAddress(
    const WasmCFunctionWriter* writer,
    const U32 stackIndex,
    const U32 offset,
    const WasmCMemoryAccess access
) {
    if (offset != 0) {
        MUST (wasmCWrite(writer, access == wasmCMemoryAccessScalar
            ? "(WasmScalarAddress)" : "(WasmMemoryAddress)"))
    }
    MUST (wasmCWriteStackName(writer->output, stackIndex, wasmValueTypeI32))
    if (offset != 0) {
        MUST (wasmCWritePlus(writer))
        wasmOutputU32(writer->output, offset);
        MUST (wasmCWriteChar(writer, 'U'))
    }
    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteMemoryAccessStart(
    const WasmCFunctionWriter* writer,
    const U32 memoryIndex,
    const WasmCMemoryAccess access
) {
    const bool cached = access != wasmCMemoryAccessAtomic && wasmCCanCacheMemory(writer->module, memoryIndex);
    if (cached) MUST (wasmCWrite(writer, "_cached"))
    MUST (wasmCWriteChar(writer, '('))
    MUST (wasmCWriteFunctionMemoryUse(writer, memoryIndex))
    if (cached) {
        MUST (wasmCIndicesInclude(&writer->instanceUses->cachedMemories, memoryIndex))
        MUST (wasmCWrite(writer, "Data"))
        MUST (wasmCWriteComma(writer))
        wasmCWriteMemoryName(writer->output, memoryIndex);
        MUST (wasmCWrite(writer, "Size"))
    }
    return wasmCWriteComma(writer);
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteLoad(
    const WasmCFunctionWriter* writer,
    const WasmMemoryArgumentInstruction instruction,
    const char* functionName,
    WasmValueType resultType,
    const WasmCMemoryAccess access
) {
    const U32 stackIndex0 = wasmTypeStackGetTopIndex(writer->typeStack, 0);
    MUST (wasmStackDeclarationsSet(writer->stackDeclarations, stackIndex0, resultType))
    MUST (wasmCWriteIndent(writer))
    MUST (wasmCWriteStackName(writer->output, stackIndex0, resultType))
    MUST (wasmCWriteAssign(writer))
    MUST (wasmCWrite(writer, functionName))
    MUST (wasmCWriteMemoryAccessStart(writer, 0, access))
    MUST (wasmCWriteMemoryAddress(writer, stackIndex0, instruction.offset, access))
    MUST (wasmCWrite(writer, ");\n"))

    wasmTypeStackDrop(writer->typeStack, 1);

    MUST (wasmTypeStackAppend(writer->typeStack, resultType))

    return true;
}

typedef struct WasmSIMDInstructionInfo {
    U32 opcode;
    WasmValueType result;
    U32 argumentCount;
    WasmValueType arguments[3];
    U32 memoryBytes;
    U32 immediateBytes;
    U32 laneCount;
    const char* function;
} WasmSIMDInstructionInfo;

static const WasmSIMDInstructionInfo wasmSIMDInstructions[] = {
#define SIMD(code, name, result, argc, a, b, c, bytes, immediate, lanes, function) \
    {code, result, argc, {a, b, c}, bytes, immediate, lanes, function},
#include "simd_opcodes.def"
#undef SIMD
};

static bool
wasmCWriteSIMDExpr(const WasmCFunctionWriter* writer) {
    U32 opcode = 0;
    size_t low = 0;
    size_t high = sizeof(wasmSIMDInstructions) / sizeof(wasmSIMDInstructions[0]);
    const WasmSIMDInstructionInfo* info = NULL;
    WasmMemoryArgumentInstruction memarg = {0, 0};
    WasmValue value;
    U8 immediate[sizeof(value.v128)] = {0};
    U32 argument = 0;
    U32 base = 0;
    bool replaceLane;
    if (!leb128ReadU32(writer->code, &opcode)) return false;
    while (low < high) {
        const size_t index = low + (high - low) / 2;
        if (wasmSIMDInstructions[index].opcode < opcode) {
            low = index + 1;
        } else if (wasmSIMDInstructions[index].opcode > opcode) {
            high = index;
        } else {
            info = &wasmSIMDInstructions[index];
            break;
        }
    }
    if (info == NULL) {
        wasmDiagnosticReportUnsupportedOpcode(writer->diagnostics, wasmDiagnosticOpcodeSIMD, opcode);
        return false;
    }
    if (info->memoryBytes != 0) {
        U32 alignment = 0;
        U32 width = info->memoryBytes;
        while (width > 1) { alignment++; width >>= 1; }
        if (!wasmMemoryArgumentInstructionRead(writer->code, &memarg)
            || memarg.align > alignment
            || (writer->module->memories.count == 0 && writer->module->memoryImports.length == 0)) goto invalid;
    }
    for (; argument < info->immediateBytes; argument++) {
        if (!bufferReadByte(writer->code, &immediate[argument])) goto invalid;
        if (info->laneCount && immediate[argument] >= info->laneCount) goto invalid;
        if (opcode == wasmSIMDOpcodeI8x16Shuffle
            && immediate[argument] >= 2 * sizeof(value.v128)) goto invalid;
    }
    *writer->usesSIMD = true;
    /* Immediates must still be consumed and validated in unreachable code. */
    if (writer->ignore) return true;
    if (writer->typeStack->length < info->argumentCount) goto invalid;
    base = assertSizeU32(writer->typeStack->length - info->argumentCount);
    for (argument = 0; argument < info->argumentCount; argument++) {
        if (writer->typeStack->valueTypes[base + argument] != info->arguments[argument]) goto invalid;
    }
    if (info->result != wasmValueType_count) {
        MUST (wasmStackDeclarationsSet(writer->stackDeclarations, base, info->result))
    }
    MUST (wasmCWriteIndent(writer))
    if (info->result != wasmValueType_count) {
        MUST (wasmCWriteStackName(writer->output, base, info->result))
        MUST (wasmCWriteAssign(writer))
    }
    if (opcode == wasmSIMDOpcodeV128Const) {
        memcpy(value.v128, immediate, sizeof(value.v128));
        MUST (wasmCWriteLiteral(writer->output, wasmValueTypeV128, value, writer->diagnostics))
    } else {
        if (info->result != wasmValueTypeV128 && info->result != wasmValueType_count) {
            MUST (wasmCWriteChar(writer, '('))
            MUST (wasmCWrite(writer, valueTypeNames[info->result]))
            MUST (wasmCWriteChar(writer, ')'))
        }
        MUST (wasmCWrite(writer, info->function))
        if (info->memoryBytes && info->laneCount) wasmOutputU32(writer->output, immediate[0]);
        if (info->memoryBytes) {
            MUST (wasmCWriteMemoryAccessStart(writer, 0, wasmCMemoryAccessSIMD))
            MUST (wasmCWriteMemoryAddress(writer, base, memarg.offset, wasmCMemoryAccessSIMD))
            if (info->argumentCount == 2) {
                MUST (wasmCWriteComma(writer))
                MUST (wasmCWriteStackName(writer->output, base + 1, wasmValueTypeV128))
            }
        } else {
            MUST (wasmCWriteChar(writer, '('))
            replaceLane = info->laneCount != 0 && info->argumentCount == 2;
            for (argument = 0; argument < info->argumentCount; argument++) {
                if (argument != 0) MUST (wasmCWriteComma(writer))
                if (replaceLane && argument == 1) {
                    wasmOutputU32(writer->output, immediate[0]);
                    MUST (wasmCWriteComma(writer))
                }
                /* SIMD scalar operands are signed lane values. Explicit casts
                 * preserve the Wasm bit pattern without implicit narrowing. */
                if (info->arguments[argument] == wasmValueTypeI32
                    && opcode >= wasmSIMDOpcodeI8x16Splat && opcode <= wasmSIMDOpcodeF64x2ReplaceLane) {
                    const char* cast = (opcode == wasmSIMDOpcodeI8x16Splat
                        || opcode == wasmSIMDOpcodeI8x16ReplaceLane) ? "(I8)"
                        : (opcode == wasmSIMDOpcodeI16x8Splat
                        || opcode == wasmSIMDOpcodeI16x8ReplaceLane) ? "(I16)" : "(I32)";
                    MUST (wasmCWrite(writer, cast))
                } else if (info->arguments[argument] == wasmValueTypeI64) {
                    MUST (wasmCWrite(writer, "(I64)"))
                }
                MUST (wasmCWriteStackName(writer->output, base + argument, info->arguments[argument]))
            }
            if (!replaceLane) {
                for (argument = 0; argument < info->immediateBytes; argument++) {
                    MUST (wasmCWriteComma(writer))
                    wasmOutputU32(writer->output, immediate[argument]);
                }
            }
        }
        MUST (wasmCWriteChar(writer, ')'))
    }
    MUST (wasmCWrite(writer, ";\n"))
    wasmTypeStackDrop(writer->typeStack, info->argumentCount);
    if (info->result != wasmValueType_count) MUST (wasmTypeStackAppend(writer->typeStack, info->result))
    return true;
invalid:
    wasmDiagnosticReportInvalidInstruction(writer->diagnostics, wasmDiagnosticOpcodeSIMD, opcode);
    return false;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteLoadExpr(
    const WasmCFunctionWriter* writer,
    const WasmOpcode opcode
) {
    WasmMemoryArgumentInstruction instruction;

    if (!wasmMemoryArgumentInstructionRead(writer->code, &instruction)) {
        wasmDiagnosticReportInvalidInstruction(
            writer->diagnostics,
            wasmDiagnosticOpcodeUnprefixed,
            (U32)opcode
        );
        return false;
    }

    if (!writer->ignore) {
        WasmValueType resultType = 0;
        char* functionName = NULL;
        switch (opcode) {
            case wasmOpcodeI32Load: {
                resultType = wasmValueTypeI32;
                functionName = "i32_load";
                break;
            }
            case wasmOpcodeI64Load: {
                resultType = wasmValueTypeI64;
                functionName = "i64_load";
                break;
            }
            case wasmOpcodeF32Load: {
                resultType = wasmValueTypeF32;
                functionName = "f32_load";
                break;
            }
            case wasmOpcodeF64Load: {
                resultType = wasmValueTypeF64;
                functionName = "f64_load";
                break;
            }
            case wasmOpcodeI32Load8S: {
                resultType = wasmValueTypeI32;
                functionName = "i32_load8_s";
                break;
            }
            case wasmOpcodeI64Load8S: {
                resultType = wasmValueTypeI64;
                functionName = "i64_load8_s";
                break;
            }
            case wasmOpcodeI32Load8U: {
                resultType = wasmValueTypeI32;
                functionName = "i32_load8_u";
                break;
            }
            case wasmOpcodeI64Load8U: {
                resultType = wasmValueTypeI64;
                functionName = "i64_load8_u";
                break;
            }
            case wasmOpcodeI32Load16S: {
                resultType = wasmValueTypeI32;
                functionName = "i32_load16_s";
                break;
            }
            case wasmOpcodeI64Load16S: {
                resultType = wasmValueTypeI64;
                functionName = "i64_load16_s";
                break;
            }
            case wasmOpcodeI32Load16U: {
                resultType = wasmValueTypeI32;
                functionName = "i32_load16_u";
                break;
            }
            case wasmOpcodeI64Load16U: {
                resultType = wasmValueTypeI64;
                functionName = "i64_load16_u";
                break;
            }
            case wasmOpcodeI64Load32S: {
                resultType = wasmValueTypeI64;
                functionName = "i64_load32_s";
                break;
            }
            case wasmOpcodeI64Load32U: {
                resultType = wasmValueTypeI64;
                functionName = "i64_load32_u";
                break;
            }
            default: {
                wasmDiagnosticReportUnsupportedOpcode(
                    writer->diagnostics,
                    wasmDiagnosticOpcodeUnprefixed,
                    (U32)opcode
                );
                return false;
            }
        }

        MUST (wasmCWriteLoad(
            writer,
            instruction,
            functionName,
            resultType,
            wasmCMemoryAccessScalar
        ))
    }

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteStore(
    const WasmCFunctionWriter* writer,
    const WasmMemoryArgumentInstruction instruction,
    const char* functionName,
    const WasmCMemoryAccess access
) {
    const U32 stackIndex0 = wasmTypeStackGetTopIndex(writer->typeStack, 0);
    const U32 stackIndex1 = wasmTypeStackGetTopIndex(writer->typeStack, 1);

    MUST (wasmCWriteIndent(writer))
    MUST (wasmCWrite(writer, functionName))
    MUST (wasmCWriteMemoryAccessStart(writer, 0, access))
    MUST (wasmCWriteMemoryAddress(writer, stackIndex1, instruction.offset, access))
    MUST (wasmCWriteComma(writer))
    MUST (wasmCWriteStackName(
        writer->output,
        stackIndex0,
        writer->typeStack->valueTypes[stackIndex0]
    ))
    MUST (wasmCWrite(writer, ");\n"))

    wasmTypeStackDrop(writer->typeStack, 2);

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteStoreExpr(
    const WasmCFunctionWriter* writer,
    const WasmOpcode opcode
) {
    WasmMemoryArgumentInstruction instruction;
    if (!wasmMemoryArgumentInstructionRead(writer->code, &instruction)) {
        wasmDiagnosticReportInvalidInstruction(
            writer->diagnostics,
            wasmDiagnosticOpcodeUnprefixed,
            (U32)opcode
        );
        return false;
    }

    if (!writer->ignore) {
        char* functionName = NULL;
        switch (opcode) {
            case wasmOpcodeI32Store: {
                functionName = "i32_store";
                break;
            }
            case wasmOpcodeI64Store: {
                functionName = "i64_store";
                break;
            }
            case wasmOpcodeF32Store: {
                functionName = "f32_store";
                break;
            }
            case wasmOpcodeF64Store: {
                functionName = "f64_store";
                break;
            }
            case wasmOpcodeI32Store8: {
                functionName = "i32_store8";
                break;
            }
            case wasmOpcodeI64Store8: {
                functionName = "i64_store8";
                break;
            }
            case wasmOpcodeI32Store16: {
                functionName = "i32_store16";
                break;
            }
            case wasmOpcodeI64Store16: {
                functionName = "i64_store16";
                break;
            }
            case wasmOpcodeI64Store32: {
                functionName = "i64_store32";
                break;
            }
            default: {
                wasmDiagnosticReportUnsupportedOpcode(
                    writer->diagnostics,
                    wasmDiagnosticOpcodeUnprefixed,
                    (U32)opcode
                );
                return false;
            }
        }

        MUST (wasmCWriteStore(writer, instruction, functionName, wasmCMemoryAccessScalar))
    }

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteMemorySizeExpr(
    const WasmCFunctionWriter* writer
) {
    WasmMemoryInstruction instruction;
    if (!wasmMemoryInstructionRead(writer->code, &instruction)) {
        wasmDiagnosticReportInvalidInstruction(
            writer->diagnostics,
            wasmDiagnosticOpcodeUnprefixed,
            (U32)wasmOpcodeMemorySize
        );
        return false;
    }

    {
        static const U32 expectedMemoryIndex = 0;
        if (instruction.memoryIndex != expectedMemoryIndex) {
            wasmDiagnosticReportUnexpectedMemoryIndex(
                writer->diagnostics,
                wasmDiagnosticOpcodeUnprefixed,
                (U32)wasmOpcodeMemorySize,
                1,
                expectedMemoryIndex,
                instruction.memoryIndex
            );
            return false;
        }
    }

    if (!writer->ignore) {
        static const WasmValueType resultType = wasmValueTypeI32;

        MUST (wasmTypeStackAppend(writer->typeStack, resultType))
        {
            const U32 stackIndex0 = wasmTypeStackGetTopIndex(writer->typeStack, 0);
            MUST (wasmStackDeclarationsSet(writer->stackDeclarations, stackIndex0, resultType))

            MUST (wasmCWriteIndent(writer))
            MUST (wasmCWriteStackName(
                writer->output,
                stackIndex0,
                resultType
            ))
            MUST (wasmCWriteAssign(writer))
            MUST (wasmCWrite(writer, "wasmMemorySize("))
            MUST (wasmCWriteFunctionMemoryUse(writer, instruction.memoryIndex))
            MUST (wasmCWrite(writer, ");\n"))
        }
    }

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteMemoryGrowExpr(
    const WasmCFunctionWriter* writer
) {
    WasmMemoryInstruction instruction;
    if (!wasmMemoryInstructionRead(writer->code, &instruction)) {
        wasmDiagnosticReportInvalidInstruction(
            writer->diagnostics,
            wasmDiagnosticOpcodeUnprefixed,
            (U32)wasmOpcodeMemoryGrow
        );
        return false;
    }

    {
        static const U32 expectedMemoryIndex = 0;
        if (instruction.memoryIndex != expectedMemoryIndex) {
            wasmDiagnosticReportUnexpectedMemoryIndex(
                writer->diagnostics,
                wasmDiagnosticOpcodeUnprefixed,
                (U32)wasmOpcodeMemoryGrow,
                1,
                expectedMemoryIndex,
                instruction.memoryIndex
            );
            return false;
        }
    }

    if (!writer->ignore) {
        static const WasmValueType resultType = wasmValueTypeI32;

        {
            const U32 stackIndex0 = wasmTypeStackGetTopIndex(writer->typeStack, 0);
            MUST (wasmStackDeclarationsSet(writer->stackDeclarations, stackIndex0, resultType))

            MUST (wasmCWriteIndent(writer))
            MUST (wasmCWriteStackName(writer->output, stackIndex0, resultType))
            MUST (wasmCWriteAssign(writer))
            MUST (wasmCWrite(writer, "wasmMemoryGrow("))
            MUST (wasmCWriteFunctionMemoryUse(writer, instruction.memoryIndex))
            MUST (wasmCWriteComma(writer))
            MUST (wasmCWriteStackName(
                writer->output,
                stackIndex0,
                writer->typeStack->valueTypes[stackIndex0]
            ))
            MUST (wasmCWrite(writer, ");\n"))
        }
        MUST (wasmCRecordMemoryRefresh(writer))
    }

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteMemoryInitExpr(
    const WasmCFunctionWriter* writer
) {
    WasmMemoryInitInstruction instruction;
    if (!wasmMemoryInitInstructionRead(writer->code, &instruction)) {
        wasmDiagnosticReportInvalidInstruction(
            writer->diagnostics,
            wasmDiagnosticOpcodeMisc,
            (U32)wasmMiscOpcodeMemoryInit
        );
        return false;
    }

    if (!writer->ignore) {
        const U32 stackIndex0 = wasmTypeStackGetTopIndex(writer->typeStack, 0);
        const U32 stackIndex1 = wasmTypeStackGetTopIndex(writer->typeStack, 1);
        const U32 stackIndex2 = wasmTypeStackGetTopIndex(writer->typeStack, 2);

        MUST (wasmCWriteIndent(writer))
        MUST (wasmCWrite(writer, "wasmMemoryInit("))
        MUST (wasmCWriteFunctionMemoryUse(writer, instruction.memoryIndex))
        MUST (wasmCWriteComma(writer))
        MUST (wasmCWriteStackName(
            writer->output,
            stackIndex2,
            writer->typeStack->valueTypes[stackIndex2]
        ))
        MUST (wasmCWriteComma(writer))
        wasmCWriteDataSegmentName(writer->output, writer->moduleName, instruction.dataSegmentIndex);
        MUST (wasmCWrite(writer, ",WASM_DATA_SEGMENT_SIZE(i,"))
        wasmOutputU32(writer->output, instruction.dataSegmentIndex);
        MUST (wasmCWriteChar(writer, ','))
        wasmOutputU64(writer->output, writer->module->dataSegments.dataSegments[instruction.dataSegmentIndex].bytes.length);
        MUST (wasmCWrite(writer, "),"))
        MUST (wasmCWriteStackName(
            writer->output,
            stackIndex1,
            writer->typeStack->valueTypes[stackIndex1]
        ))
        MUST (wasmCWriteComma(writer))
        MUST (wasmCWriteStackName(
            writer->output,
            stackIndex0,
            writer->typeStack->valueTypes[stackIndex0]
        ))
        MUST (wasmCWrite(writer, ");\n"))

        wasmTypeStackDrop(writer->typeStack, 3);
    }

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteMemoryCopyExpr(
    const WasmCFunctionWriter* writer
) {
    WasmMemoryCopyInstruction instruction;
    if (!wasmMemoryCopyInstructionRead(writer->code, &instruction)) {
        wasmDiagnosticReportInvalidInstruction(
            writer->diagnostics,
            wasmDiagnosticOpcodeMisc,
            (U32)wasmMiscOpcodeMemoryCopy
        );
        return false;
    }

    /* Validate */
    {
        static const U32 expectedMemoryIndex = 0;
        if (instruction.memoryIndex1 != expectedMemoryIndex) {
            wasmDiagnosticReportUnexpectedMemoryIndex(
                writer->diagnostics,
                wasmDiagnosticOpcodeMisc,
                (U32)wasmMiscOpcodeMemoryCopy,
                1,
                expectedMemoryIndex,
                instruction.memoryIndex1
            );
            return false;
        }

        if (instruction.memoryIndex2 != expectedMemoryIndex) {
            wasmDiagnosticReportUnexpectedMemoryIndex(
                writer->diagnostics,
                wasmDiagnosticOpcodeMisc,
                (U32)wasmMiscOpcodeMemoryCopy,
                2,
                expectedMemoryIndex,
                instruction.memoryIndex2
            );
            return false;
        }
    }

    if (!writer->ignore) {
        const U32 stackIndex0 = wasmTypeStackGetTopIndex(writer->typeStack, 0);
        const U32 stackIndex1 = wasmTypeStackGetTopIndex(writer->typeStack, 1);
        const U32 stackIndex2 = wasmTypeStackGetTopIndex(writer->typeStack, 2);

        MUST (wasmCWriteIndent(writer))
        MUST (wasmCWrite(writer, "wasmMemoryCopy("))
        MUST (wasmCWriteFunctionMemoryUse(writer, instruction.memoryIndex1))
        MUST (wasmCWriteComma(writer))
        MUST (wasmCWriteFunctionMemoryUse(writer, instruction.memoryIndex2))
        MUST (wasmCWriteComma(writer))
        MUST (wasmCWriteStackName(
            writer->output,
            stackIndex2,
            writer->typeStack->valueTypes[stackIndex2]
        ))
        MUST (wasmCWriteComma(writer))
        MUST (wasmCWriteStackName(
            writer->output,
            stackIndex1,
            writer->typeStack->valueTypes[stackIndex1]
        ))
        MUST (wasmCWriteComma(writer))
        MUST (wasmCWriteStackName(
            writer->output,
            stackIndex0,
            writer->typeStack->valueTypes[stackIndex0]
        ))
        MUST (wasmCWrite(writer, ");\n"))

        wasmTypeStackDrop(writer->typeStack, 3);
    }

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteMemoryFillExpr(
    const WasmCFunctionWriter* writer
) {
    WasmMemoryInstruction instruction;

    if (!wasmMemoryInstructionRead(writer->code, &instruction)) {
        wasmDiagnosticReportInvalidInstruction(
            writer->diagnostics,
            wasmDiagnosticOpcodeMisc,
            (U32)wasmMiscOpcodeMemoryFill
        );
        return false;
    }

    {
        static const U32 expectedMemoryIndex = 0;
        if (instruction.memoryIndex != expectedMemoryIndex) {
            wasmDiagnosticReportUnexpectedMemoryIndex(
                writer->diagnostics,
                wasmDiagnosticOpcodeMisc,
                (U32)wasmMiscOpcodeMemoryFill,
                1,
                expectedMemoryIndex,
                instruction.memoryIndex
            );
            return false;
        }
    }

    if (!writer->ignore) {
        const U32 stackIndex0 = wasmTypeStackGetTopIndex(writer->typeStack, 0);
        const U32 stackIndex1 = wasmTypeStackGetTopIndex(writer->typeStack, 1);
        const U32 stackIndex2 = wasmTypeStackGetTopIndex(writer->typeStack, 2);

        MUST (wasmCWriteIndent(writer))
        MUST (wasmCWrite(writer, "wasmMemoryFill("))
        MUST (wasmCWriteFunctionMemoryUse(writer, instruction.memoryIndex))
        MUST (wasmCWriteComma(writer))
        MUST (wasmCWriteStackName(
            writer->output,
            stackIndex2,
            writer->typeStack->valueTypes[stackIndex2]
        ))
        MUST (wasmCWriteComma(writer))
        MUST (wasmCWriteStackName(
            writer->output,
            stackIndex1,
            writer->typeStack->valueTypes[stackIndex1]
        ))
        MUST (wasmCWriteComma(writer))
        MUST (wasmCWriteStackName(
            writer->output,
            stackIndex0,
            writer->typeStack->valueTypes[stackIndex0]
        ))
        MUST (wasmCWrite(writer, ");\n"))

        wasmTypeStackDrop(writer->typeStack, 3);
    }

    return true;
}


static
bool
WARN_UNUSED_RESULT
wasmCWriteUnaryExpr(
    const WasmCFunctionWriter* writer,
    const WasmValueType resultType,
    const char* operator
) {
    const U32 stackIndex0 = wasmTypeStackGetTopIndex(writer->typeStack, 0);

    MUST (wasmStackDeclarationsSet(writer->stackDeclarations, stackIndex0, resultType))

    MUST (wasmCWriteIndent(writer))
    MUST (wasmCWriteStackName(writer->output, stackIndex0, resultType))
    MUST (wasmCWriteAssign(writer))
    MUST (wasmCWrite(writer, operator))
    MUST (wasmCWriteChar(writer, '('))
    MUST (wasmCWriteStackName(
        writer->output,
        stackIndex0,
        writer->typeStack->valueTypes[stackIndex0]
    ))
    MUST (wasmCWrite(writer, ");\n"))

    wasmTypeStackDrop(writer->typeStack, 1);
    MUST (wasmTypeStackAppend(writer->typeStack, resultType))

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteInfixBinaryExpr(
    const WasmCFunctionWriter* writer,
    const WasmValueType resultType,
    const char* operator,
    const bool assignmentAllowed
) {
    const U32 stackIndex1 = wasmTypeStackGetTopIndex(writer->typeStack, 1);
    const U32 stackIndex0 = wasmTypeStackGetTopIndex(writer->typeStack, 0);

    MUST (wasmStackDeclarationsSet(writer->stackDeclarations, stackIndex1, resultType))

    MUST (wasmCWriteIndent(writer))
    MUST (wasmCWriteStackName(writer->output, stackIndex1, resultType))

    if (assignmentAllowed) {
        if (writer->pretty) {
            MUST (wasmCWriteChar(writer, ' '))
        }
        MUST (wasmCWrite(writer, operator))
        MUST (wasmCWriteChar(writer, '='))
        if (writer->pretty) {
            MUST (wasmCWriteChar(writer, ' '))
        }
    } else {
        MUST (wasmCWriteAssign(writer))
        MUST (wasmCWriteStackName(
            writer->output,
            stackIndex1,
            writer->typeStack->valueTypes[stackIndex1]
        ))
        MUST (wasmCWriteChar(writer, ' '))
        MUST (wasmCWrite(writer, operator))
        MUST (wasmCWriteChar(writer, ' '))
    }
    MUST (wasmCWriteStackName(
        writer->output,
        stackIndex0,
        writer->typeStack->valueTypes[stackIndex0]
    ))
    MUST (wasmCWrite(writer, ";\n"))

    wasmTypeStackDrop(writer->typeStack, 2);

    MUST (wasmTypeStackAppend(writer->typeStack, resultType))

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteSignedInfixBinaryExpr(
    const WasmCFunctionWriter* writer,
    const WasmOpcode opcode,
    const char* operator
) {
    const WasmValueType resultType = wasmOpcodeResultType(opcode);
    const WasmValueType parameter1Type = wasmOpcodeParameter1Type(opcode);

    const U32 stackIndex1 = wasmTypeStackGetTopIndex(writer->typeStack, 1);
    const U32 stackIndex0 = wasmTypeStackGetTopIndex(writer->typeStack, 0);

    MUST (wasmStackDeclarationsSet(writer->stackDeclarations, stackIndex1, resultType))

    MUST (wasmCWriteIndent(writer))
    MUST (wasmCWriteStackName(writer->output, stackIndex1, resultType))
    if (writer->pretty) {
        MUST (wasmCWrite(writer, " = ("))
    } else {
        MUST (wasmCWrite(writer, "=("))
    }
    MUST (wasmCWrite(writer, valueTypeNames[parameter1Type]))
    MUST (wasmCWrite(writer, ")(("))
    MUST (wasmCWrite(writer, signedTypeNames[parameter1Type]))
    MUST (wasmCWriteChar(writer, ')'))
    MUST (wasmCWriteStackName(
        writer->output,
        stackIndex1,
        writer->typeStack->valueTypes[stackIndex1]
    ))
    if (writer->pretty) {
        MUST (wasmCWriteChar(writer, ' '))
    }
    MUST (wasmCWrite(writer, operator))
    if (writer->pretty) {
        MUST (wasmCWrite(writer, " ("))
    } else {
        MUST (wasmCWriteChar(writer, '('))
    }
    MUST (wasmCWrite(writer, signedTypeNames[parameter1Type]))
    MUST (wasmCWriteChar(writer, ')'))
    MUST (wasmCWriteStackName(
        writer->output,
        stackIndex0,
        writer->typeStack->valueTypes[stackIndex0]
    ))
    MUST (wasmCWrite(writer, ");\n"))

    wasmTypeStackDrop(writer->typeStack, 2);
    MUST (wasmTypeStackAppend(writer->typeStack, resultType))

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWritePrefixBinaryExpr(
    const WasmCFunctionWriter* writer,
    const WasmValueType resultType,
    const char* operator
) {
    const U32 stackIndex1 = wasmTypeStackGetTopIndex(writer->typeStack, 1);
    const U32 stackIndex0 = wasmTypeStackGetTopIndex(writer->typeStack, 0);

    MUST (wasmStackDeclarationsSet(writer->stackDeclarations, stackIndex1, resultType))

    MUST (wasmCWriteIndent(writer))
    MUST (wasmCWriteStackName(writer->output, stackIndex1, resultType))
    MUST (wasmCWriteAssign(writer))
    MUST (wasmCWrite(writer, operator))
    MUST (wasmCWriteChar(writer, '('))
    MUST (wasmCWriteStackName(
        writer->output,
        stackIndex1,
        writer->typeStack->valueTypes[stackIndex1]
    ))
    MUST (wasmCWriteComma(writer))
    MUST (wasmCWriteStackName(
        writer->output,
        stackIndex0,
        writer->typeStack->valueTypes[stackIndex0]
    ))
    MUST (wasmCWrite(writer, ");\n"))

    wasmTypeStackDrop(writer->typeStack, 2);
    MUST (wasmTypeStackAppend(writer->typeStack, resultType))

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteSignedShiftRightExpr(
    const WasmCFunctionWriter* writer,
    const WasmOpcode opcode
) {
    const WasmValueType resultType = wasmOpcodeResultType(opcode);

    const U32 stackIndex1 = wasmTypeStackGetTopIndex(writer->typeStack, 1);
    const U32 stackIndex0 = wasmTypeStackGetTopIndex(writer->typeStack, 0);

    MUST (wasmStackDeclarationsSet(
        writer->stackDeclarations,
        stackIndex1,
        writer->typeStack->valueTypes[stackIndex1]
    ))

    MUST (wasmCWriteIndent(writer))
    MUST (wasmCWriteStackName(
        writer->output,
        stackIndex1,
        writer->typeStack->valueTypes[stackIndex1]
    ))
    if (writer->pretty) {
        MUST (wasmCWrite(writer, " = ("))
    } else {
        MUST (wasmCWrite(writer, "=("))
    }
    MUST (wasmCWrite(writer, valueTypeNames[resultType]))
    MUST (wasmCWrite(writer, ")(("))
    MUST (wasmCWrite(writer, signedTypeNames[resultType]))
    MUST (wasmCWriteChar(writer, ')'))
    MUST (wasmCWriteStackName(
        writer->output,
        stackIndex1,
        writer->typeStack->valueTypes[stackIndex1]
    ))
    if (writer->pretty) {
        MUST (wasmCWrite(writer, " >> ("))
    } else {
        MUST (wasmCWrite(writer, ">>("))
    }
    MUST (wasmCWriteStackName(
        writer->output,
        stackIndex0,
        writer->typeStack->valueTypes[stackIndex0]
    ))
    if (writer->pretty) {
        MUST (wasmCWrite(writer, " & "))
    } else {
        MUST (wasmCWriteChar(writer, '&'))
    }
    MUST (wasmCWrite(writer, shiftMaskStrings[resultType]))
    MUST (wasmCWrite(writer, "));\n"))

    wasmTypeStackDrop(writer->typeStack, 1);

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteUnsignedShiftRightExpr(
    const WasmCFunctionWriter* writer,
    const WasmOpcode opcode
) {
    const WasmValueType resultType = wasmOpcodeResultType(opcode);

    const U32 stackIndex1 = wasmTypeStackGetTopIndex(writer->typeStack, 1);
    const U32 stackIndex0 = wasmTypeStackGetTopIndex(writer->typeStack, 0);

    MUST (wasmStackDeclarationsSet(
        writer->stackDeclarations,
        stackIndex1,
        writer->typeStack->valueTypes[stackIndex1]
    ))

    MUST (wasmCWriteIndent(writer))
    MUST (wasmCWriteStackName(
        writer->output,
        stackIndex1,
        writer->typeStack->valueTypes[stackIndex1]
    ))
    if (writer->pretty) {
        MUST (wasmCWrite(writer, " >>= ("))
    } else {
        MUST (wasmCWrite(writer, ">>=("))
    }
    MUST (wasmCWriteStackName(
        writer->output,
        stackIndex0,
        writer->typeStack->valueTypes[stackIndex0]
    ))
    if (writer->pretty) {
        MUST (wasmCWrite(writer, " & "))
    } else {
        MUST (wasmCWriteChar(writer, '&'))
    }
    MUST (wasmCWrite(writer, shiftMaskStrings[resultType]))
    MUST (wasmCWrite(writer, ");\n"))

    wasmTypeStackDrop(writer->typeStack, 1);

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteShiftLeftExpr(
    const WasmCFunctionWriter* writer,
    const WasmOpcode opcode
) {
    const WasmValueType resultType = wasmOpcodeResultType(opcode);

    const U32 stackIndex1 = wasmTypeStackGetTopIndex(writer->typeStack, 1);
    const U32 stackIndex0 = wasmTypeStackGetTopIndex(writer->typeStack, 0);

    MUST (wasmStackDeclarationsSet(
        writer->stackDeclarations,
        stackIndex1,
        writer->typeStack->valueTypes[stackIndex1]
    ))

    MUST (wasmCWriteIndent(writer))
    MUST (wasmCWriteStackName(
        writer->output,
        stackIndex1,
        writer->typeStack->valueTypes[stackIndex1]
    ))
    if (writer->pretty) {
        MUST (wasmCWrite(writer, " <<= ("))
    } else {
        MUST (wasmCWrite(writer, "<<=("))
    }
    MUST (wasmCWriteStackName(
        writer->output,
        stackIndex0,
        writer->typeStack->valueTypes[stackIndex0]
    ))
    if (writer->pretty) {
        MUST (wasmCWrite(writer, " & "))
    } else {
        MUST (wasmCWriteChar(writer, '&'))
    }
    MUST (wasmCWrite(writer, shiftMaskStrings[resultType]))
    MUST (wasmCWrite(writer, ");\n"))

    wasmTypeStackDrop(writer->typeStack, 1);

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteLabel(
    const WasmCFunctionWriter* writer,
    const U32 labelIndex
) {
    MUST (wasmCWriteIndent(writer))
    MUST (wasmCWriteLabelName(writer->output, labelIndex))
    MUST (wasmCWrite(writer, ":;\n"))

    return true;
}

/*
 * Inline types borrow storage from the caller's signature.
 * Keep the signature stable while using the returned pointer.
 */
static
const WasmValueType*
wasmCSignatureTypes(
    const WasmModule* module,
    const WasmBlockSignature* signature,
    const bool parameters,
    U32* count
) {
    if (signature->indexed) {
        const WasmFunctionType type = module->functionTypes.functionTypes[signature->typeIndex];
        *count = parameters ? type.parameterCount : type.resultCount;
        return parameters ? type.parameterTypes : type.resultTypes;
    }
    *count = parameters || signature->type == wasmValueType_count ? 0 : 1;
    return &signature->type;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteControlStart(
    WasmCFunctionWriter* writer,
    const WasmOpcode opcode
) {
    WasmCControlFrame frame;
    WasmLabel label;
    U32 parameterCount;
    frame.opcode = opcode;
    frame.ignore = writer->ignore;
    /* An omitted else passes the original parameters through. */
    frame.armReachable = opcode == wasmOpcodeIf;

    if (!wasmReadBlockSignature(writer->code, &frame.signature)) {
        wasmDiagnosticReportInvalidBlockType(writer->diagnostics, (U32)opcode);
        return false;
    }
    if (!wasmCControlStackAppend(writer->controlStack, frame)) {
        wasmDiagnosticReportAllocationFailed(writer->diagnostics);
        return false;
    }
    if (frame.ignore) {
        return true;
    }

    if (opcode == wasmOpcodeIf) {
        const U32 condition = wasmTypeStackGetTopIndex(writer->typeStack, 0);
        MUST (wasmCWriteIndent(writer))
        MUST (wasmCWrite(writer, writer->pretty ? "if (" : "if("))
        MUST (wasmCWriteStackName(writer->output, condition, wasmValueTypeI32))
        MUST (wasmCWrite(writer, writer->pretty ? ") {\n" : "){\n"))
        wasmTypeStackDrop(writer->typeStack, 1);
    }

    wasmCSignatureTypes(writer->module, &frame.signature, true, &parameterCount);
    MUST (wasmLabelStackPush(
        writer->labelStack,
        writer->typeStack->length - parameterCount,
        frame.signature,
        opcode == wasmOpcodeLoop,
        &label
    ))

    if (opcode == wasmOpcodeLoop) {
        MUST (wasmCWriteLabel(writer, label.index))
        MUST (wasmCWrite(writer, "W2C2_LOOP_START\n"))
    }
    if (opcode != wasmOpcodeBlock || writer->pretty) {
        if (opcode != wasmOpcodeIf) {
            MUST (wasmCWriteIndent(writer))
            MUST (wasmCWrite(writer, "{\n"))
        }
        writer->indent++;
    }
    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteControlEnd(
    WasmCFunctionWriter* writer,
    const WasmOpcode opcode
) {
    WasmCControlFrame frame = writer->controlStack->frames[writer->controlStack->length - 1];
    WasmLabel label;
    const WasmValueType* types;
    U32 count;
    U32 index;
    bool reachable = !writer->ignore;

    if (opcode == wasmOpcodeEnd) {
        writer->controlStack->length--;
    }
    if (frame.ignore) {
        return true;
    }

    label = writer->labelStack->labels.labels[writer->labelStack->labels.length - 1];
    writer->typeStack->length = label.typeStackLength;

    if (frame.opcode != wasmOpcodeBlock || writer->pretty) {
        writer->indent--;
        MUST (wasmCWriteIndent(writer))
        MUST (wasmCWrite(writer, opcode == wasmOpcodeElse ? "}" : "}\n"))
    }
    if (opcode == wasmOpcodeElse) {
        frame.armReachable = reachable;
        writer->controlStack->frames[writer->controlStack->length - 1] = frame;
        writer->ignore = false;
        types = wasmCSignatureTypes(writer->module, &frame.signature, true, &count);
        for (index = 0; index < count; index++) {
            MUST (wasmTypeStackAppend(writer->typeStack, types[index]))
        }
        MUST (wasmCWrite(writer, writer->pretty ? " else {\n" : "else{\n"))
        writer->indent++;
        return true;
    }

    if (frame.opcode != wasmOpcodeLoop) {
        reachable = reachable || label.branched;
        MUST (wasmCWriteLabel(writer, label.index))
    }
    writer->ignore = !(reachable || frame.armReachable);
    wasmLabelStackPop(writer->labelStack);
    types = wasmCSignatureTypes(writer->module, &frame.signature, false, &count);
    for (index = 0; index < count; index++) {
        MUST (wasmTypeStackAppend(writer->typeStack, types[index]))
    }

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteGoto(
    const WasmCFunctionWriter* writer,
    const U32 labelStackIndex
) {
    WasmLabel* label = &writer->labelStack->labels.labels[labelStackIndex];
    U32 count;
    const WasmValueType* types = wasmCSignatureTypes(writer->module, &label->signature, label->parameters, &count);
    const size_t source = writer->typeStack->length - count;

    label->branched = true;
    MUST (wasmCWriteIndent(writer))

    if (source != label->typeStackLength) {
        U32 index;
        /*
         * Destinations are below their sources.
         * Copy in increasing slot order to preserve overlapping source values.
         */
        for (index = 0; index < count; index++) {
            const U32 destination = assertSizeU32(label->typeStackLength + index);
            MUST (wasmStackDeclarationsSet(writer->stackDeclarations, destination, types[index]))
            MUST (wasmCWriteStackName(writer->output, destination, types[index]))
            MUST (wasmCWriteAssign(writer))
            MUST (wasmCWriteStackName(writer->output, assertSizeU32(source + index), types[index]))
            MUST (wasmCWrite(writer, writer->pretty ? "; " : ";"))
        }
    }

    MUST (wasmCWrite(writer, "goto "))
    MUST (wasmCWriteLabelName(writer->output, label->index))
    MUST (wasmCWrite(writer, ";\n"))
    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteSelectExpr(
    const WasmCFunctionWriter* writer
) {
    const U32 stackIndex0 = wasmTypeStackGetTopIndex(writer->typeStack, 0);
    const U32 stackIndex1 = wasmTypeStackGetTopIndex(writer->typeStack, 1);
    const U32 stackIndex2 = wasmTypeStackGetTopIndex(writer->typeStack, 2);

    /* same as 2 */
    const WasmValueType resultType = writer->typeStack->valueTypes[stackIndex1];

    MUST (wasmStackDeclarationsSet(writer->stackDeclarations, stackIndex2, resultType))

    MUST (wasmCWriteIndent(writer))
    MUST (wasmCWriteStackName(
        writer->output,
        stackIndex2,
        resultType
    ))
    MUST (wasmCWriteAssign(writer))
    MUST (wasmCWriteStackName(
        writer->output,
        stackIndex0,
        writer->typeStack->valueTypes[stackIndex0]
    ))
    if (writer->pretty) {
        MUST (wasmCWrite(writer, " ? "))
    } else {
        MUST (wasmCWriteChar(writer, '?'))
    }
    MUST (wasmCWriteStackName(
        writer->output,
        stackIndex2,
        writer->typeStack->valueTypes[stackIndex2]
    ))
    if (writer->pretty) {
        MUST (wasmCWrite(writer, " : "))
    } else {
        MUST (wasmCWriteChar(writer, ':'))
    }
    MUST (wasmCWriteStackName(
        writer->output,
        stackIndex1,
        writer->typeStack->valueTypes[stackIndex1]
    ))
    MUST (wasmCWrite(writer, ";\n"))

    wasmTypeStackDrop(writer->typeStack, 3);

    MUST (wasmTypeStackAppend(writer->typeStack, resultType))

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteBranchExpr(
    const WasmCFunctionWriter* writer
) {
    WasmBranchInstruction instruction;
    if (!wasmBranchInstructionRead(writer->code, &instruction)) {
        wasmDiagnosticReportInvalidInstruction(
            writer->diagnostics,
            wasmDiagnosticOpcodeUnprefixed,
            (U32)wasmOpcodeBr
        );
        return false;
    }

    if (!writer->ignore) {
        const U32 labelIndex = wasmLabelStackGetTopIndex(writer->labelStack, instruction.labelIndex);
        MUST (wasmCWriteGoto(writer, labelIndex))
    }

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteBranchIfExpr(
    WasmCFunctionWriter* writer
) {
    WasmBranchInstruction instruction;
    if (!wasmBranchInstructionRead(writer->code, &instruction)) {
        wasmDiagnosticReportInvalidInstruction(
            writer->diagnostics,
            wasmDiagnosticOpcodeUnprefixed,
            (U32)wasmOpcodeBrIf
        );
        return false;
    }

    if (!writer->ignore) {

        const U32 stackIndex0 = wasmTypeStackGetTopIndex(writer->typeStack, 0);
        MUST (wasmCWriteIndent(writer))
        if (writer->pretty) {
            MUST (wasmCWrite(writer, "if ("))
        } else {
            MUST (wasmCWrite(writer, "if("))
        }
        MUST (wasmCWriteStackName(
            writer->output,
            stackIndex0,
            writer->typeStack->valueTypes[stackIndex0]
        ))
        if (writer->pretty) {
            MUST (wasmCWrite(writer, ") {\n"))
        } else {
            MUST (wasmCWrite(writer, "){\n"))
        }

        writer->indent++;

        wasmTypeStackDrop(writer->typeStack, 1);

        {
            const U32 labelIndex = wasmLabelStackGetTopIndex(writer->labelStack, instruction.labelIndex);
            MUST (wasmCWriteGoto(writer, labelIndex))
        }

        writer->indent--;
        MUST (wasmCWriteIndent(writer))
        MUST (wasmCWrite(writer, "}\n"))
    }

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteBranchTableExpr(
    WasmCFunctionWriter* writer
) {
    WasmBranchTableInstruction instruction;
    bool result = false;
    if (!wasmBranchTableInstructionRead(writer->code, &instruction)) {
        wasmDiagnosticReportInvalidInstruction(
            writer->diagnostics,
            wasmDiagnosticOpcodeUnprefixed,
            (U32)wasmOpcodeBrTable
        );
        return false;
    }

    if (!writer->ignore) {
        const U32 stackIndex0 = wasmTypeStackGetTopIndex(writer->typeStack, 0);

        MUST_OR_GOTO (cleanup, wasmCWriteIndent(writer))
        if (writer->pretty) {
            MUST_OR_GOTO (cleanup, wasmCWrite(writer, "switch ("))
        } else {
            MUST_OR_GOTO (cleanup, wasmCWrite(writer, "switch("))
        }
        MUST_OR_GOTO (cleanup, wasmCWriteStackName(
            writer->output,
            stackIndex0,
            writer->typeStack->valueTypes[stackIndex0]
        ))
        if (writer->pretty) {
            MUST_OR_GOTO (cleanup, wasmCWrite(writer, ") {\n"))
        } else {
            MUST_OR_GOTO (cleanup, wasmCWrite(writer, "){\n"))
        }

        wasmTypeStackDrop(writer->typeStack, 1);

        {
            U32 index = 0;
            for (; index < instruction.labelIndexCount; index++) {
                MUST_OR_GOTO (cleanup, wasmCWriteIndent(writer))
                MUST_OR_GOTO (cleanup, wasmCWrite(writer, "case "))
                wasmOutputU32(writer->output, index);
                MUST_OR_GOTO (cleanup, wasmCWrite(writer, ":\n"))
                writer->indent++;
                {
                    const U32 labelIndex = wasmLabelStackGetTopIndex(
                        writer->labelStack,
                        instruction.labelIndices[index]
                    );
                    MUST_OR_GOTO (cleanup, wasmCWriteGoto(writer, labelIndex))
                }
                writer->indent--;
            }
        }

        MUST_OR_GOTO (cleanup, wasmCWriteIndent(writer))
        MUST_OR_GOTO (cleanup, wasmCWrite(writer, "default:\n"))
        writer->indent++;
        {
            const U32 labelIndex = wasmLabelStackGetTopIndex(
                writer->labelStack,
                instruction.defaultLabelIndex
            );
            MUST_OR_GOTO (cleanup, wasmCWriteGoto(writer, labelIndex))
        }
        writer->indent--;

        MUST_OR_GOTO (cleanup, wasmCWriteIndent(writer))
        MUST_OR_GOTO (cleanup, wasmCWrite(writer, "}\n"))
    }

    result = true;

cleanup:
    wasmBranchTableInstructionFree(instruction);
    return result;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteDebugLine(
    WasmOutput* output,
    const WasmDebugLine* debugLine
) {
    /* C89 supports #line numbers from 1 through 32767.
     * Skip source locations outside that range.
     */
    if (debugLine->number == 0 || debugLine->number > 32767) {
        return !output->failed;
    }
    wasmOutputString(output, "#line ");
    wasmOutputU64(output, debugLine->number);
    wasmOutputString(output, " \"");
    wasmCWriteStringContents(output, debugLine->path, strlen(debugLine->path));
    wasmOutputString(output, "\"\n");
    return !output->failed;
}


static
const WasmDebugLine*
wasmCGetDebugLine(
    WasmDebugLines* debugLines,
    const size_t absoluteAddress
) {
    if (debugLines->length == 0) {
        return NULL;
    }

    while (debugLines->length > 1
           && debugLines->debugLines[1].address <= absoluteAddress) {
        debugLines->length--;
        debugLines->debugLines++;
    }

    if (absoluteAddress < debugLines->debugLines[0].address) {
        return NULL;
    }

    return debugLines->debugLines;
}

static
WasmDebugLines
wasmCDebugLinesAtAddress(
    WasmDebugLines debugLines,
    const size_t absoluteAddress
) {
    size_t low = 0;
    size_t high = debugLines.length;
    while (low < high) {
        const size_t middle = low + (high - low) / 2;
        if (debugLines.debugLines[middle].address <= absoluteAddress) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }

    /*
     * Keep the last applicable row,
     * or the first row if the address precedes the table.
     */
    if (low > 0) {
        low--;
        debugLines.debugLines += low;
        debugLines.length -= low;
    }

    return debugLines;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteMemoryAtomicNotifyExpr(
    const WasmCFunctionWriter* writer
) {
    static const WasmThreadsOpcode opcode = wasmThreadsOpcodeMemoryAtomicNotify;

    WasmMemoryArgumentInstruction instruction;

    if (!wasmMemoryArgument32InstructionRead(writer->code, &instruction)) {
        wasmDiagnosticReportInvalidInstruction(
            writer->diagnostics,
            wasmDiagnosticOpcodeThreads,
            (U32)opcode
        );
        return false;
    }

    if (!writer->ignore) {
        const U32 stackIndex0 = wasmTypeStackGetTopIndex(writer->typeStack, 0);
        const U32 stackIndex1 = wasmTypeStackGetTopIndex(writer->typeStack, 1);

        static const WasmValueType resultType = wasmValueTypeI32;

        MUST (wasmStackDeclarationsSet(writer->stackDeclarations, stackIndex1, resultType))

        MUST (wasmCWriteIndent(writer))
        MUST (wasmCWriteStackName(writer->output, stackIndex1, resultType))
        MUST (wasmCWriteAssign(writer))
        MUST (wasmCWrite(writer, "wasmMemoryAtomicNotify("))
        MUST (wasmCWriteFunctionMemoryUse(writer, 0))
        MUST (wasmCWriteComma(writer))
        MUST (wasmCWriteMemoryAddress(writer, stackIndex1, instruction.offset, wasmCMemoryAccessAtomic))
        MUST (wasmCWriteComma(writer))
        MUST (wasmCWriteStackName(
                writer->output,
                stackIndex0,
                writer->typeStack->valueTypes[stackIndex0]
        ))
        MUST (wasmCWrite(writer, ");\n"))

        wasmTypeStackDrop(writer->typeStack, 2);

        MUST (wasmTypeStackAppend(writer->typeStack, resultType))
    }

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteMemoryAtomicWaitExpr(
    const WasmCFunctionWriter* writer,
    const WasmMemoryArgumentInstruction instruction,
    const bool isWait64
) {
    if (!writer->ignore) {
        const U32 stackIndex0 = wasmTypeStackGetTopIndex(writer->typeStack, 0);
        const U32 stackIndex1 = wasmTypeStackGetTopIndex(writer->typeStack, 1);
        const U32 stackIndex2 = wasmTypeStackGetTopIndex(writer->typeStack, 2);

        static const WasmValueType resultType = wasmValueTypeI32;

        MUST (wasmStackDeclarationsSet(writer->stackDeclarations, stackIndex2, resultType))

        MUST (wasmCWriteIndent(writer))
        MUST (wasmCWriteStackName(writer->output, stackIndex2, resultType))
        MUST (wasmCWriteAssign(writer))
        MUST (wasmCWrite(writer, "wasmMemoryAtomicWait("))
        MUST (wasmCWriteFunctionMemoryUse(writer, 0))
        MUST (wasmCWriteComma(writer))
        MUST (wasmCWriteMemoryAddress(writer, stackIndex2, instruction.offset, wasmCMemoryAccessAtomic))
        MUST (wasmCWriteComma(writer))
        MUST (wasmCWriteStackName(
                writer->output,
                stackIndex1,
                writer->typeStack->valueTypes[stackIndex1]
        ))
        MUST (wasmCWriteComma(writer))
        MUST (wasmCWriteStackName(
                writer->output,
                stackIndex0,
                writer->typeStack->valueTypes[stackIndex0]
        ))
        MUST (wasmCWriteComma(writer))
        MUST (wasmCWrite(writer, isWait64 ? "true" : "false"))
        MUST (wasmCWrite(writer, ");\n"))

        wasmTypeStackDrop(writer->typeStack, 3);

        MUST (wasmTypeStackAppend(writer->typeStack, resultType))
    }

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteMemoryAtomicWait32Expr(
    const WasmCFunctionWriter* writer
) {
    static const WasmThreadsOpcode opcode = wasmThreadsOpcodeMemoryAtomicWait32;

    WasmMemoryArgumentInstruction instruction;

    if (!wasmMemoryArgument32InstructionRead(writer->code, &instruction)) {
        wasmDiagnosticReportInvalidInstruction(
            writer->diagnostics,
            wasmDiagnosticOpcodeThreads,
            (U32)opcode
        );
        return false;
    }

    MUST (wasmCWriteMemoryAtomicWaitExpr(writer, instruction, false))

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteMemoryAtomicWait64Expr(
    const WasmCFunctionWriter* writer
) {
    static const WasmThreadsOpcode opcode = wasmThreadsOpcodeMemoryAtomicWait64;

    WasmMemoryArgumentInstruction instruction;

    if (!wasmMemoryArgument64InstructionRead(writer->code, &instruction)) {
        wasmDiagnosticReportInvalidInstruction(
            writer->diagnostics,
            wasmDiagnosticOpcodeThreads,
            (U32)opcode
        );
        return false;
    }

    MUST (wasmCWriteMemoryAtomicWaitExpr(writer, instruction, true))

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteAtomicFenceExpr(
    const WasmCFunctionWriter* writer
) {
    static const WasmThreadsOpcode opcode = wasmThreadsOpcodeAtomicFence;

    U8 immediate = 0;
    MUST (bufferReadByte(writer->code, &immediate) > 0)
    if (immediate != 0x0) {
        wasmDiagnosticReportInvalidInstruction(
            writer->diagnostics,
            wasmDiagnosticOpcodeThreads,
            (U32)opcode
        );
        return false;
    }

    if (!writer->ignore) {
        MUST (wasmCWriteIndent(writer))
        MUST (wasmCWrite(writer, "atomic_fence();\n"))
    }

    return true;
}

bool
WARN_UNUSED_RESULT
wasmCWriteAtomicLoadExpr(
    const WasmCFunctionWriter* writer,
    const WasmThreadsOpcode opcode
) {
    WasmMemoryArgumentInstruction instruction;

    if (!wasmMemoryArgumentInstructionRead(writer->code, &instruction)) {
        wasmDiagnosticReportInvalidInstruction(
            writer->diagnostics,
            wasmDiagnosticOpcodeThreads,
            (U32)opcode
        );
        return false;
    }

    if (!writer->ignore) {
        U32 expectedAlign = 0;
        WasmValueType resultType = 0;
        char* functionName = NULL;
        switch (opcode) {
            case wasmThreadsOpcodeI32AtomicLoad: {
                expectedAlign = WASM_MEMARG32_ALIGN;
                resultType = wasmValueTypeI32;
                functionName = "i32_atomic_load";
                break;
            }
            case wasmThreadsOpcodeI64AtomicLoad: {
                expectedAlign = WASM_MEMARG64_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_load";
                break;
            }
            case wasmThreadsOpcodeI32AtomicLoad8U: {
                expectedAlign = WASM_MEMARG8_ALIGN;
                resultType = wasmValueTypeI32;
                functionName = "i32_atomic_load8_u";
                break;
            }
            case wasmThreadsOpcodeI32AtomicLoad16U: {
                expectedAlign = WASM_MEMARG16_ALIGN;
                resultType = wasmValueTypeI32;
                functionName = "i32_atomic_load16_u";
                break;
            }
            case wasmThreadsOpcodeI64AtomicLoad8U: {
                expectedAlign = WASM_MEMARG8_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_load8_u";
                break;
            }
            case wasmThreadsOpcodeI64AtomicLoad16U: {
                expectedAlign = WASM_MEMARG16_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_load16_u";
                break;
            }
            case wasmThreadsOpcodeI64AtomicLoad32U: {
                expectedAlign = WASM_MEMARG32_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_load32_u";
                break;
            }
            default: {
                wasmDiagnosticReportUnsupportedOpcode(
                    writer->diagnostics,
                    wasmDiagnosticOpcodeThreads,
                    (U32)opcode
                );
                return false;
            }
        }

        if (instruction.align != expectedAlign) {
            wasmDiagnosticReportInvalidAlignment(
                writer->diagnostics,
                wasmDiagnosticOpcodeThreads,
                (U32)opcode,
                expectedAlign,
                instruction.align
            );
            return false;
        }

        MUST (wasmCWriteLoad(
            writer,
            instruction,
            functionName,
            resultType,
            wasmCMemoryAccessAtomic
        ))
    }

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteAtomicStoreExpr(
    const WasmCFunctionWriter* writer,
    const WasmThreadsOpcode opcode
) {
    WasmMemoryArgumentInstruction instruction;
    if (!wasmMemoryArgumentInstructionRead(writer->code, &instruction)) {
        wasmDiagnosticReportInvalidInstruction(
            writer->diagnostics,
            wasmDiagnosticOpcodeThreads,
            (U32)opcode
        );
        return false;
    }

    if (!writer->ignore) {
        U32 expectedAlign = 0;
        char* functionName = NULL;
        switch (opcode) {
            case wasmThreadsOpcodeI32AtomicStore: {
                expectedAlign = WASM_MEMARG32_ALIGN;
                functionName = "i32_atomic_store";
                break;
            }
            case wasmThreadsOpcodeI64AtomicStore: {
                expectedAlign = WASM_MEMARG64_ALIGN;
                functionName = "i64_atomic_store";
                break;
            }
            case wasmThreadsOpcodeI32AtomicStore8: {
                expectedAlign = WASM_MEMARG8_ALIGN;
                functionName = "i32_atomic_store8";
                break;
            }
            case wasmThreadsOpcodeI64AtomicStore8: {
                expectedAlign = WASM_MEMARG8_ALIGN;
                functionName = "i64_atomic_store8";
                break;
            }
            case wasmThreadsOpcodeI32AtomicStore16: {
                expectedAlign = WASM_MEMARG16_ALIGN;
                functionName = "i32_atomic_store16";
                break;
            }
            case wasmThreadsOpcodeI64AtomicStore16: {
                expectedAlign = WASM_MEMARG16_ALIGN;
                functionName = "i64_atomic_store16";
                break;
            }
            case wasmThreadsOpcodeI64AtomicStore32: {
                expectedAlign = WASM_MEMARG32_ALIGN;
                functionName = "i64_atomic_store32";
                break;
            }
            default: {
                wasmDiagnosticReportUnsupportedOpcode(
                    writer->diagnostics,
                    wasmDiagnosticOpcodeThreads,
                    (U32)opcode
                );
                return false;
            }
        }

        if (instruction.align != expectedAlign) {
            wasmDiagnosticReportInvalidAlignment(
                writer->diagnostics,
                wasmDiagnosticOpcodeThreads,
                (U32)opcode,
                expectedAlign,
                instruction.align
            );
            return false;
        }

        MUST (wasmCWriteStore(writer, instruction, functionName, wasmCMemoryAccessAtomic))
    }

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteAtomicRMWExpr(
    const WasmCFunctionWriter* writer,
    const WasmThreadsOpcode opcode
) {
    WasmMemoryArgumentInstruction instruction;
    if (!wasmMemoryArgumentInstructionRead(writer->code, &instruction)) {
        wasmDiagnosticReportInvalidInstruction(
            writer->diagnostics,
            wasmDiagnosticOpcodeThreads,
            (U32)opcode
        );
        return false;
    }

    if (!writer->ignore) {
        U32 expectedAlign = 0;
        WasmValueType resultType = 0;
        char *functionName = NULL;
        switch (opcode) {
            /* Add */
            case wasmThreadsOpcodeI32AtomicRMWAdd: {
                expectedAlign = WASM_MEMARG32_ALIGN;
                resultType = wasmValueTypeI32;
                functionName = "i32_atomic_rmw_add";
                break;
            }
            case wasmThreadsOpcodeI64AtomicRMWAdd: {
                expectedAlign = WASM_MEMARG64_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_rmw_add";
                break;
            }
            case wasmThreadsOpcodeI32AtomicRMW8AddU: {
                expectedAlign = WASM_MEMARG8_ALIGN;
                resultType = wasmValueTypeI32;
                functionName = "i32_atomic_rmw8_add_u";
                break;
            }
            case wasmThreadsOpcodeI32AtomicRMW16AddU: {
                expectedAlign = WASM_MEMARG16_ALIGN;
                resultType = wasmValueTypeI32;
                functionName = "i32_atomic_rmw16_add_u";
                break;
            }
            case wasmThreadsOpcodeI64AtomicRMW8AddU: {
                expectedAlign = WASM_MEMARG8_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_rmw8_add_u";
                break;
            }
            case wasmThreadsOpcodeI64AtomicRMW16AddU: {
                expectedAlign = WASM_MEMARG16_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_rmw16_add_u";
                break;
            }
            case wasmThreadsOpcodeI64AtomicRMW32AddU: {
                expectedAlign = WASM_MEMARG32_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_rmw32_add_u";
                break;
            }
            /* Sub */
            case wasmThreadsOpcodeI32AtomicRMWSub: {
                expectedAlign = WASM_MEMARG32_ALIGN;
                resultType = wasmValueTypeI32;
                functionName = "i32_atomic_rmw_sub";
                break;
            }
            case wasmThreadsOpcodeI64AtomicRMWSub: {
                expectedAlign = WASM_MEMARG64_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_rmw_sub";
                break;
            }
            case wasmThreadsOpcodeI32AtomicRMW8SubU: {
                expectedAlign = WASM_MEMARG8_ALIGN;
                resultType = wasmValueTypeI32;
                functionName = "i32_atomic_rmw8_sub_u";
                break;
            }
            case wasmThreadsOpcodeI32AtomicRMW16SubU: {
                expectedAlign = WASM_MEMARG16_ALIGN;
                resultType = wasmValueTypeI32;
                functionName = "i32_atomic_rmw16_sub_u";
                break;
            }
            case wasmThreadsOpcodeI64AtomicRMW8SubU: {
                expectedAlign = WASM_MEMARG8_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_rmw8_sub_u";
                break;
            }
            case wasmThreadsOpcodeI64AtomicRMW16SubU: {
                expectedAlign = WASM_MEMARG16_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_rmw16_sub_u";
                break;
            }
            case wasmThreadsOpcodeI64AtomicRMW32SubU: {
                expectedAlign = WASM_MEMARG32_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_rmw32_sub_u";
                break;
            }
            /* And */
            case wasmThreadsOpcodeI32AtomicRMWAnd: {
                expectedAlign = WASM_MEMARG32_ALIGN;
                resultType = wasmValueTypeI32;
                functionName = "i32_atomic_rmw_and";
                break;
            }
            case wasmThreadsOpcodeI64AtomicRMWAnd: {
                expectedAlign = WASM_MEMARG64_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_rmw_and";
                break;
            }
            case wasmThreadsOpcodeI32AtomicRMW8AndU: {
                expectedAlign = WASM_MEMARG8_ALIGN;
                resultType = wasmValueTypeI32;
                functionName = "i32_atomic_rmw8_and_u";
                break;
            }
            case wasmThreadsOpcodeI32AtomicRMW16AndU: {
                expectedAlign = WASM_MEMARG16_ALIGN;
                resultType = wasmValueTypeI32;
                functionName = "i32_atomic_rmw16_and_u";
                break;
            }
            case wasmThreadsOpcodeI64AtomicRMW8AndU: {
                expectedAlign = WASM_MEMARG8_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_rmw8_and_u";
                break;
            }
            case wasmThreadsOpcodeI64AtomicRMW16AndU: {
                expectedAlign = WASM_MEMARG16_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_rmw16_and_u";
                break;
            }
            case wasmThreadsOpcodeI64AtomicRMW32AndU: {
                expectedAlign = WASM_MEMARG32_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_rmw32_and_u";
                break;
            }
            /* Or */
            case wasmThreadsOpcodeI32AtomicRMWOr: {
                expectedAlign = WASM_MEMARG32_ALIGN;
                resultType = wasmValueTypeI32;
                functionName = "i32_atomic_rmw_or";
                break;
            }
            case wasmThreadsOpcodeI64AtomicRMWOr: {
                expectedAlign = WASM_MEMARG64_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_rmw_or";
                break;
            }
            case wasmThreadsOpcodeI32AtomicRMW8OrU: {
                expectedAlign = WASM_MEMARG8_ALIGN;
                resultType = wasmValueTypeI32;
                functionName = "i32_atomic_rmw8_or_u";
                break;
            }
            case wasmThreadsOpcodeI32AtomicRMW16OrU: {
                expectedAlign = WASM_MEMARG16_ALIGN;
                resultType = wasmValueTypeI32;
                functionName = "i32_atomic_rmw16_or_u";
                break;
            }
            case wasmThreadsOpcodeI64AtomicRMW8OrU: {
                expectedAlign = WASM_MEMARG8_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_rmw8_or_u";
                break;
            }
            case wasmThreadsOpcodeI64AtomicRMW16OrU: {
                expectedAlign = WASM_MEMARG16_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_rmw16_or_u";
                break;
            }
            case wasmThreadsOpcodeI64AtomicRMW32OrU: {
                expectedAlign = WASM_MEMARG32_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_rmw32_or_u";
                break;
            }
            /* Xor */
            case wasmThreadsOpcodeI32AtomicRMWXor: {
                expectedAlign = WASM_MEMARG32_ALIGN;
                resultType = wasmValueTypeI32;
                functionName = "i32_atomic_rmw_xor";
                break;
            }
            case wasmThreadsOpcodeI64AtomicRMWXor: {
                expectedAlign = WASM_MEMARG64_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_rmw_xor";
                break;
            }
            case wasmThreadsOpcodeI32AtomicRMW8XorU: {
                expectedAlign = WASM_MEMARG8_ALIGN;
                resultType = wasmValueTypeI32;
                functionName = "i32_atomic_rmw8_xor_u";
                break;
            }
            case wasmThreadsOpcodeI32AtomicRMW16XorU: {
                expectedAlign = WASM_MEMARG16_ALIGN;
                resultType = wasmValueTypeI32;
                functionName = "i32_atomic_rmw16_xor_u";
                break;
            }
            case wasmThreadsOpcodeI64AtomicRMW8XorU: {
                expectedAlign = WASM_MEMARG8_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_rmw8_xor_u";
                break;
            }
            case wasmThreadsOpcodeI64AtomicRMW16XorU: {
                expectedAlign = WASM_MEMARG16_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_rmw16_xor_u";
                break;
            }
            case wasmThreadsOpcodeI64AtomicRMW32XorU: {
                expectedAlign = WASM_MEMARG32_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_rmw32_xor_u";
                break;
            }
            /* Xchg */
            case wasmThreadsOpcodeI32AtomicRMWXchg: {
                expectedAlign = WASM_MEMARG32_ALIGN;
                resultType = wasmValueTypeI32;
                functionName = "i32_atomic_rmw_xchg";
                break;
            }
            case wasmThreadsOpcodeI64AtomicRMWXchg: {
                expectedAlign = WASM_MEMARG64_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_rmw_xchg";
                break;
            }
            case wasmThreadsOpcodeI32AtomicRMW8XchgU: {
                expectedAlign = WASM_MEMARG8_ALIGN;
                resultType = wasmValueTypeI32;
                functionName = "i32_atomic_rmw8_xchg_u";
                break;
            }
            case wasmThreadsOpcodeI32AtomicRMW16XchgU: {
                expectedAlign = WASM_MEMARG16_ALIGN;
                resultType = wasmValueTypeI32;
                functionName = "i32_atomic_rmw16_xchg_u";
                break;
            }
            case wasmThreadsOpcodeI64AtomicRMW8XchgU: {
                expectedAlign = WASM_MEMARG8_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_rmw8_xchg_u";
                break;
            }
            case wasmThreadsOpcodeI64AtomicRMW16XchgU: {
                expectedAlign = WASM_MEMARG16_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_rmw16_xchg_u";
                break;
            }
            case wasmThreadsOpcodeI64AtomicRMW32XchgU: {
                expectedAlign = WASM_MEMARG32_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_rmw32_xchg_u";
                break;
            }
            default: {
                wasmDiagnosticReportUnsupportedOpcode(
                    writer->diagnostics,
                    wasmDiagnosticOpcodeThreads,
                    (U32)opcode
                );
                return false;
            }
        }

        if (instruction.align != expectedAlign) {
            wasmDiagnosticReportInvalidAlignment(
                writer->diagnostics,
                wasmDiagnosticOpcodeThreads,
                (U32)opcode,
                expectedAlign,
                instruction.align
            );
            return false;
        }

        {
            const U32 stackIndex1 = wasmTypeStackGetTopIndex(writer->typeStack, 1);
            const U32 stackIndex0 = wasmTypeStackGetTopIndex(writer->typeStack, 0);

            MUST (wasmStackDeclarationsSet(writer->stackDeclarations, stackIndex1, resultType))

            MUST (wasmCWriteIndent(writer))
            MUST (wasmCWriteStackName(writer->output, stackIndex1, resultType))
            MUST (wasmCWriteAssign(writer))
            MUST (wasmCWrite(writer, functionName))
            MUST (wasmCWriteChar(writer, '('))
            MUST (wasmCWriteFunctionMemoryUse(writer, 0))
            MUST (wasmCWriteComma(writer))
            MUST (wasmCWriteMemoryAddress(writer, stackIndex1, instruction.offset, wasmCMemoryAccessAtomic))
            MUST (wasmCWriteComma(writer))
            MUST (wasmCWriteStackName(
                writer->output,
                stackIndex0,
                writer->typeStack->valueTypes[stackIndex0]
            ))
            MUST (wasmCWrite(writer, ");\n"))

            wasmTypeStackDrop(writer->typeStack, 2);
            MUST (wasmTypeStackAppend(writer->typeStack, resultType))
        }
    }

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteAtomicRMWCmpxchgExpr(
    const WasmCFunctionWriter* writer,
    const WasmThreadsOpcode opcode
) {
    WasmMemoryArgumentInstruction instruction;
    if (!wasmMemoryArgumentInstructionRead(writer->code, &instruction)) {
        wasmDiagnosticReportInvalidInstruction(
            writer->diagnostics,
            wasmDiagnosticOpcodeThreads,
            (U32)opcode
        );
        return false;
    }

    if (!writer->ignore) {
        U32 expectedAlign = 0;
        WasmValueType resultType = 0;
        char *functionName = NULL;
        switch (opcode) {
            case wasmThreadsOpcodeI32AtomicRMWCmpxchg: {
                expectedAlign = WASM_MEMARG32_ALIGN;
                resultType = wasmValueTypeI32;
                functionName = "i32_atomic_rmw_cmpxchg";
                break;
            }
            case wasmThreadsOpcodeI64AtomicRMWCmpxchg: {
                expectedAlign = WASM_MEMARG64_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_rmw_cmpxchg";
                break;
            }
            case wasmThreadsOpcodeI32AtomicRMW8CmpxchgU: {
                expectedAlign = WASM_MEMARG8_ALIGN;
                resultType = wasmValueTypeI32;
                functionName = "i32_atomic_rmw8_cmpxchg_u";
                break;
            }
            case wasmThreadsOpcodeI32AtomicRMW16CmpxchgU: {
                expectedAlign = WASM_MEMARG16_ALIGN;
                resultType = wasmValueTypeI32;
                functionName = "i32_atomic_rmw16_cmpxchg_u";
                break;
            }
            case wasmThreadsOpcodeI64AtomicRMW8CmpxchgU: {
                expectedAlign = WASM_MEMARG8_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_rmw8_cmpxchg_u";
                break;
            }
            case wasmThreadsOpcodeI64AtomicRMW16CmpxchgU: {
                expectedAlign = WASM_MEMARG16_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_rmw16_cmpxchg_u";
                break;
            }
            case wasmThreadsOpcodeI64AtomicRMW32CmpxchgU: {
                expectedAlign = WASM_MEMARG32_ALIGN;
                resultType = wasmValueTypeI64;
                functionName = "i64_atomic_rmw32_cmpxchg_u";
                break;
            }
            default: {
                wasmDiagnosticReportUnsupportedOpcode(
                    writer->diagnostics,
                    wasmDiagnosticOpcodeThreads,
                    (U32)opcode
                );
                return false;
            }
        }

        if (instruction.align != expectedAlign) {
            wasmDiagnosticReportInvalidAlignment(
                writer->diagnostics,
                wasmDiagnosticOpcodeThreads,
                (U32)opcode,
                expectedAlign,
                instruction.align
            );
            return false;
        }

        {
            const U32 stackIndex2 = wasmTypeStackGetTopIndex(writer->typeStack, 2);
            const U32 stackIndex1 = wasmTypeStackGetTopIndex(writer->typeStack, 1);
            const U32 stackIndex0 = wasmTypeStackGetTopIndex(writer->typeStack, 0);

            MUST (wasmStackDeclarationsSet(writer->stackDeclarations, stackIndex2, resultType))

            MUST (wasmCWriteIndent(writer))
            MUST (wasmCWriteStackName(writer->output, stackIndex2, resultType))
            MUST (wasmCWriteAssign(writer))
            MUST (wasmCWrite(writer, functionName))
            MUST (wasmCWriteChar(writer, '('))
            MUST (wasmCWriteFunctionMemoryUse(writer, 0))
            MUST (wasmCWriteComma(writer))
            MUST (wasmCWriteMemoryAddress(writer, stackIndex2, instruction.offset, wasmCMemoryAccessAtomic))
            MUST (wasmCWriteComma(writer))
            MUST (wasmCWriteStackName(
                    writer->output,
                    stackIndex1,
                    writer->typeStack->valueTypes[stackIndex1]
            ))
            MUST (wasmCWriteComma(writer))
            MUST (wasmCWriteStackName(
                    writer->output,
                    stackIndex0,
                    writer->typeStack->valueTypes[stackIndex0]
            ))
            MUST (wasmCWrite(writer, ");\n"))

            wasmTypeStackDrop(writer->typeStack, 3);
            MUST (wasmTypeStackAppend(writer->typeStack, resultType))
        }
    }

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteCode(
    WasmCFunctionWriter* writer
) {
    WasmOpcode opcode = wasmOpcodeUnreachable;
    while (true) {
        if (writer->debug) {
            const size_t relativeAddress = writer->function.code.length - writer->code->length;
            const size_t absoluteAddress = writer->function.start + relativeAddress;
            const WasmDebugLine* debugLine = wasmCGetDebugLine(
                writer->debugLines,
                absoluteAddress
            );
            if (debugLine != NULL) {
                MUST (wasmCWriteDebugLine(writer->output, debugLine))
            }
        }

        if (!wasmOpcodeRead(writer->code, &opcode)) {
            break;
        }

        switch (opcode) {
            case wasmOpcodeSIMDPrefix:
                MUST (wasmCWriteSIMDExpr(writer))
                break;
            case wasmOpcodeNop:
                break;
            case wasmOpcodeElse:
            case wasmOpcodeEnd:
                if (writer->controlStack == NULL || writer->controlStack->length == 0) {
                    return true;
                }
                MUST (wasmCWriteControlEnd(writer, opcode))
                break;
            case wasmOpcodeIf:
            case wasmOpcodeBlock:
            case wasmOpcodeLoop:
                MUST (wasmCWriteControlStart(writer, opcode))
                break;
            case wasmOpcodeCall: {
                MUST (wasmCWriteCallExpr(writer))
                break;
            }
            case wasmOpcodeCallIndirect: {
                MUST (wasmCWriteCallIndirectExpr(writer))
                break;
            }
            case wasmOpcodeBr: {
                MUST (wasmCWriteBranchExpr(writer))
                writer->ignore = true;
                break;
            }
            case wasmOpcodeBrIf: {
                MUST (wasmCWriteBranchIfExpr(writer))
                break;
            }
            case wasmOpcodeBrTable: {
                MUST (wasmCWriteBranchTableExpr(writer))
                writer->ignore = true;
                break;
            }
            case wasmOpcodeLocalGet: {
                MUST (wasmCWriteLocalGetExpr(writer))
                break;
            }
            case wasmOpcodeLocalSet:
            case wasmOpcodeLocalTee: {
                MUST (wasmCWriteLocalAssignmentExpr(writer, opcode))
                break;
            }
            case wasmOpcodeGlobalGet: {
                MUST (wasmCWriteGlobalGetExpr(writer))
                break;
            }
            case wasmOpcodeGlobalSet: {
                MUST (wasmCWriteGlobalSetExpr(writer))
                break;
            }
            case wasmOpcodeI32Const:
            case wasmOpcodeI64Const:
            case wasmOpcodeF32Const:
            case wasmOpcodeF64Const: {
                MUST (wasmCWriteConstExpr(writer, opcode))
                break;
            }
            case wasmOpcodeI32Load:
            case wasmOpcodeI64Load:
            case wasmOpcodeF32Load:
            case wasmOpcodeF64Load:
            case wasmOpcodeI32Load8S:
            case wasmOpcodeI32Load8U:
            case wasmOpcodeI32Load16S:
            case wasmOpcodeI32Load16U:
            case wasmOpcodeI64Load8S:
            case wasmOpcodeI64Load8U:
            case wasmOpcodeI64Load16S:
            case wasmOpcodeI64Load16U:
            case wasmOpcodeI64Load32S:
            case wasmOpcodeI64Load32U: {
                MUST (wasmCWriteLoadExpr(writer, opcode))
                break;
            }
            case wasmOpcodeI32Store:
            case wasmOpcodeI64Store:
            case wasmOpcodeF32Store:
            case wasmOpcodeF64Store:
            case wasmOpcodeI32Store8:
            case wasmOpcodeI32Store16:
            case wasmOpcodeI64Store8:
            case wasmOpcodeI64Store16:
            case wasmOpcodeI64Store32: {
                MUST (wasmCWriteStoreExpr(writer, opcode))
                break;
            }
            case wasmOpcodeMemorySize: {
                MUST (wasmCWriteMemorySizeExpr(writer))
                break;
            }
            case wasmOpcodeMemoryGrow: {
                MUST (wasmCWriteMemoryGrowExpr(writer))
                break;
            }
            case wasmOpcodeThreadsPrefix: {
                WasmThreadsOpcode threadsOpcode = 0;
                MUST (leb128ReadU32(writer->code, (U32*)&threadsOpcode) > 0)

                switch (threadsOpcode) {
                    case wasmThreadsOpcodeMemoryAtomicNotify: {
                        MUST (wasmCWriteMemoryAtomicNotifyExpr(writer))
                        break;
                    }
                    case wasmThreadsOpcodeMemoryAtomicWait32: {
                        MUST (wasmCWriteMemoryAtomicWait32Expr(writer))
                        break;
                    }
                    case wasmThreadsOpcodeMemoryAtomicWait64: {
                        MUST (wasmCWriteMemoryAtomicWait64Expr(writer))
                        break;
                    }
                    case wasmThreadsOpcodeAtomicFence: {
                        MUST (wasmCWriteAtomicFenceExpr(writer))
                        break;
                    }
                    case wasmThreadsOpcodeI32AtomicLoad:
                    case wasmThreadsOpcodeI64AtomicLoad:
                    case wasmThreadsOpcodeI32AtomicLoad8U:
                    case wasmThreadsOpcodeI32AtomicLoad16U:
                    case wasmThreadsOpcodeI64AtomicLoad8U:
                    case wasmThreadsOpcodeI64AtomicLoad16U:
                    case wasmThreadsOpcodeI64AtomicLoad32U: {
                        MUST (wasmCWriteAtomicLoadExpr(writer, threadsOpcode))
                        break;
                    }
                    case wasmThreadsOpcodeI32AtomicStore:
                    case wasmThreadsOpcodeI64AtomicStore:
                    case wasmThreadsOpcodeI32AtomicStore8:
                    case wasmThreadsOpcodeI32AtomicStore16:
                    case wasmThreadsOpcodeI64AtomicStore8:
                    case wasmThreadsOpcodeI64AtomicStore16:
                    case wasmThreadsOpcodeI64AtomicStore32: {
                        MUST (wasmCWriteAtomicStoreExpr(writer, threadsOpcode))
                        break;
                    }
                    case wasmThreadsOpcodeI32AtomicRMWAdd:
                    case wasmThreadsOpcodeI64AtomicRMWAdd:
                    case wasmThreadsOpcodeI32AtomicRMW8AddU:
                    case wasmThreadsOpcodeI32AtomicRMW16AddU:
                    case wasmThreadsOpcodeI64AtomicRMW8AddU:
                    case wasmThreadsOpcodeI64AtomicRMW16AddU:
                    case wasmThreadsOpcodeI64AtomicRMW32AddU:
                    case wasmThreadsOpcodeI32AtomicRMWSub:
                    case wasmThreadsOpcodeI64AtomicRMWSub:
                    case wasmThreadsOpcodeI32AtomicRMW8SubU:
                    case wasmThreadsOpcodeI32AtomicRMW16SubU:
                    case wasmThreadsOpcodeI64AtomicRMW8SubU:
                    case wasmThreadsOpcodeI64AtomicRMW16SubU:
                    case wasmThreadsOpcodeI64AtomicRMW32SubU:
                    case wasmThreadsOpcodeI32AtomicRMWAnd:
                    case wasmThreadsOpcodeI64AtomicRMWAnd:
                    case wasmThreadsOpcodeI32AtomicRMW8AndU:
                    case wasmThreadsOpcodeI32AtomicRMW16AndU:
                    case wasmThreadsOpcodeI64AtomicRMW8AndU:
                    case wasmThreadsOpcodeI64AtomicRMW16AndU:
                    case wasmThreadsOpcodeI64AtomicRMW32AndU:
                    case wasmThreadsOpcodeI32AtomicRMWOr:
                    case wasmThreadsOpcodeI64AtomicRMWOr:
                    case wasmThreadsOpcodeI32AtomicRMW8OrU:
                    case wasmThreadsOpcodeI32AtomicRMW16OrU:
                    case wasmThreadsOpcodeI64AtomicRMW8OrU:
                    case wasmThreadsOpcodeI64AtomicRMW16OrU:
                    case wasmThreadsOpcodeI64AtomicRMW32OrU:
                    case wasmThreadsOpcodeI32AtomicRMWXor:
                    case wasmThreadsOpcodeI64AtomicRMWXor:
                    case wasmThreadsOpcodeI32AtomicRMW8XorU:
                    case wasmThreadsOpcodeI32AtomicRMW16XorU:
                    case wasmThreadsOpcodeI64AtomicRMW8XorU:
                    case wasmThreadsOpcodeI64AtomicRMW16XorU:
                    case wasmThreadsOpcodeI64AtomicRMW32XorU:
                    case wasmThreadsOpcodeI32AtomicRMWXchg:
                    case wasmThreadsOpcodeI64AtomicRMWXchg:
                    case wasmThreadsOpcodeI32AtomicRMW8XchgU:
                    case wasmThreadsOpcodeI32AtomicRMW16XchgU:
                    case wasmThreadsOpcodeI64AtomicRMW8XchgU:
                    case wasmThreadsOpcodeI64AtomicRMW16XchgU:
                    case wasmThreadsOpcodeI64AtomicRMW32XchgU: {
                        MUST (wasmCWriteAtomicRMWExpr(writer, threadsOpcode))
                        break;
                    }
                    case wasmThreadsOpcodeI32AtomicRMWCmpxchg:
                    case wasmThreadsOpcodeI64AtomicRMWCmpxchg:
                    case wasmThreadsOpcodeI32AtomicRMW8CmpxchgU:
                    case wasmThreadsOpcodeI32AtomicRMW16CmpxchgU:
                    case wasmThreadsOpcodeI64AtomicRMW8CmpxchgU:
                    case wasmThreadsOpcodeI64AtomicRMW16CmpxchgU:
                    case wasmThreadsOpcodeI64AtomicRMW32CmpxchgU: {
                        MUST (wasmCWriteAtomicRMWCmpxchgExpr(writer, threadsOpcode))
                        break;
                    }
                    default:
                        wasmDiagnosticReportUnsupportedOpcode(
                            writer->diagnostics,
                            wasmDiagnosticOpcodeThreads,
                            (U32)threadsOpcode
                        );
                        return false;
                }

                break;
            }
            case wasmOpcodeRefNull:
            case wasmOpcodeRefFunc: {
                WasmReferenceImmediate immediate;
                MUST (wasmReferenceInstructionRead(writer->code, opcode, &immediate))
                if (!writer->ignore) {
                    const WasmValueType type = opcode == wasmOpcodeRefNull ? immediate.type : wasmValueTypeFuncRef;
                    const U32 slot = assertSizeU32(writer->typeStack->length);
                    MUST (wasmStackDeclarationsSet(writer->stackDeclarations, slot, type))
                    MUST (wasmCWriteIndent(writer))
                    MUST (wasmCWriteStackName(writer->output, slot, type))
                    MUST (wasmCWriteAssign(writer))
                    MUST (wasmCWriteReference(writer->output, writer->module, writer->moduleName,
                        opcode, immediate, writer->multipleModules))
                    MUST (wasmCWrite(writer, ";\n"))
                    MUST (wasmTypeStackAppend(writer->typeStack, type))
                }
                break;
            }
            case wasmOpcodeTableGet:
            case wasmOpcodeTableSet: {
                U32 tableIndex;
                WasmValueType resultType;
                MUST (leb128ReadU32(writer->code, &tableIndex))
                resultType = opcode == wasmOpcodeTableGet
                    ? wasmModuleGetTableType(writer->module, tableIndex)
                    : wasmValueType_count;
                MUST (wasmCWriteTableCall(writer,
                    opcode == wasmOpcodeTableGet ? "GetRef" : "SetRef", tableIndex,
                    opcode == wasmOpcodeTableGet ? 1 : 2,
                    resultType))
                break;
            }
            case wasmOpcodeSelectTyped: {
                U32 count;
                U32 index;
                MUST (leb128ReadU32(writer->code, &count))
                for (index = 0; index < count; index++) {
                    WasmValueType type;
                    MUST (wasmReadValueType(writer->code, &type))
                }
                if (!writer->ignore) {
                    MUST (wasmCWriteSelectExpr(writer))
                }
                break;
            }
            case wasmOpcodeMiscPrefix: {
                WasmMiscOpcode miscOpcode = 0;
                MUST (leb128ReadU32(writer->code, (U32*)&miscOpcode) > 0)

                switch (miscOpcode) {
                    case wasmMiscOpcodeMemoryInit: {
                        MUST (wasmCWriteMemoryInitExpr(writer))
                        break;
                    }
                    case wasmMiscOpcodeDataDrop: {
                        /* TODO: refactor into instruction read function */
                        U32 dataIndex = 0;
                        MUST (leb128ReadU32(writer->code, &dataIndex) > 0)

                        if (!writer->ignore) {
                            MUST (wasmCWriteIndent(writer))
                            MUST (wasmCWrite(writer, "WASM_DATA_DROP(i,"))
                            wasmOutputU32(writer->output, dataIndex);
                            MUST (wasmCWrite(writer, ");\n"))
                        }
                        break;
                    }
                    case wasmMiscOpcodeMemoryCopy: {
                        MUST (wasmCWriteMemoryCopyExpr(writer))
                        continue;
                    }
                    case wasmMiscOpcodeMemoryFill: {
                        MUST (wasmCWriteMemoryFillExpr(writer))
                        continue;
                    }
                    case wasmMiscOpcodeTableInit:
                    case wasmMiscOpcodeTableCopy: {
                        MUST (wasmCWriteTableCopyExpr(writer, miscOpcode))
                        break;
                    }
                    case wasmMiscOpcodeElemDrop: {
                        U32 index;
                        MUST (leb128ReadU32(writer->code, &index))
                        if (!writer->ignore) {
                            MUST (wasmCWriteIndent(writer))
                            MUST (wasmCWrite(writer, "WASM_ELEM_DROP(i,"))
                            wasmOutputU32(writer->output, index);
                            MUST (wasmCWrite(writer, ");\n"))
                        }
                        break;
                    }
                    case wasmMiscOpcodeTableGrow:
                    case wasmMiscOpcodeTableSize:
                    case wasmMiscOpcodeTableFill: {
                        U32 tableIndex;
                        MUST (leb128ReadU32(writer->code, &tableIndex))
                        switch (miscOpcode) {
                            case wasmMiscOpcodeTableGrow:
                                MUST (wasmCWriteTableCall(writer, "Grow", tableIndex, 2, wasmValueTypeI32))
                                break;
                            case wasmMiscOpcodeTableSize:
                                MUST (wasmCWriteTableCall(writer, "Size", tableIndex, 0, wasmValueTypeI32))
                                break;
                            default:
                                MUST (wasmCWriteTableCall(writer, "Fill", tableIndex, 3, wasmValueType_count))
                                break;
                        }
                        break;
                    }
                    default:
                        if (writer->ignore) {
                            break;
                        }

                        switch (miscOpcode) {
                            case wasmMiscOpcodeI32TruncSatF32S: {
                                MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI32, "I32_TRUNC_SAT_S_F32"))
                                break;
                            }
                            case wasmMiscOpcodeI64TruncSatF32S: {
                                MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI64, "I64_TRUNC_SAT_S_F32"))
                                break;
                            }
                            case wasmMiscOpcodeI32TruncSatF64S: {
                                MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI32, "I32_TRUNC_SAT_S_F64"))
                                break;
                            }
                            case wasmMiscOpcodeI64TruncSatF64S: {
                                MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI64, "I64_TRUNC_SAT_S_F64"))
                                break;
                            }
                            case wasmMiscOpcodeI32TruncSatF32U: {
                                MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI32, "I32_TRUNC_SAT_U_F32"))
                                break;
                            }
                            case wasmMiscOpcodeI64TruncSatF32U: {
                                MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI64, "I64_TRUNC_SAT_U_F32"))
                                break;
                            }
                            case wasmMiscOpcodeI32TruncSatF64U: {
                                MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI32, "I32_TRUNC_SAT_U_F64"))
                                break;
                            }
                            case wasmMiscOpcodeI64TruncSatF64U: {
                                MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI64, "I64_TRUNC_SAT_U_F64"))
                                break;
                            }
                            default: {
                                wasmDiagnosticReportUnsupportedOpcode(
                                    writer->diagnostics,
                                    wasmDiagnosticOpcodeMisc,
                                    (U32)miscOpcode
                                );
                                return false;
                            }
                        }

                        break;
                }

                break;
            }
            default: {
                if (writer->ignore) {
                    break;
                }

                switch (opcode) {
                    case wasmOpcodeDrop: {
                        U32 slot;
                        MUST (writer->typeStack->length > 0)
                        slot = wasmTypeStackGetTopIndex(writer->typeStack, 0);
                        MUST (wasmCWriteIndent(writer))
                        MUST (wasmCWrite(writer, "(void)"))
                        MUST (wasmCWriteStackName(writer->output, slot, writer->typeStack->valueTypes[slot]))
                        MUST (wasmCWrite(writer, ";\n"))
                        wasmTypeStackDrop(writer->typeStack, 1);
                        break;
                    }
                    case wasmOpcodeUnreachable: {
                        MUST (wasmCWriteIndent(writer))
                        MUST (wasmCWrite(writer, "UNREACHABLE;\n"))
                        writer->ignore = true;
                        break;
                    }
                    case wasmOpcodeRefIsNull: {
                        const U32 slot = wasmTypeStackGetTopIndex(writer->typeStack, 0);
                        const WasmValueType type = writer->typeStack->valueTypes[slot];
                        MUST (wasmStackDeclarationsSet(writer->stackDeclarations, slot, wasmValueTypeI32))
                        MUST (wasmCWriteIndent(writer))
                        MUST (wasmCWriteStackName(writer->output, slot, wasmValueTypeI32))
                        MUST (wasmCWriteAssign(writer))
                        MUST (wasmCWriteStackName(writer->output, slot, type))
                        if (type == wasmValueTypeFuncRef) {
                            MUST (wasmCWrite(writer, ".func"))
                        }
                        MUST (wasmCWrite(writer, " == NULL;\n"))
                        writer->typeStack->valueTypes[slot] = wasmValueTypeI32;
                        break;
                    }
                    case wasmOpcodeSelect: {
                        MUST (wasmCWriteSelectExpr(writer))
                        break;
                    }
                    case wasmOpcodeReturn: {
                        MUST (wasmCWriteGoto(writer, 0))
                        writer->ignore = true;
                        break;
                    }
                    case wasmOpcodeI32Eq:
                    case wasmOpcodeI64Eq:
                    case wasmOpcodeF32Eq:
                    case wasmOpcodeF64Eq: {
                        MUST (wasmCWriteInfixBinaryExpr(writer, wasmValueTypeI32, "==", false))
                        break;
                    }
                    case wasmOpcodeI32Ne:
                    case wasmOpcodeI64Ne:
                    case wasmOpcodeF32Ne:
                    case wasmOpcodeF64Ne: {
                        MUST (wasmCWriteInfixBinaryExpr(writer, wasmValueTypeI32, "!=", false))
                        break;
                    }
                    case wasmOpcodeI32LtS:
                    case wasmOpcodeI64LtS: {
                        MUST (wasmCWriteSignedInfixBinaryExpr(writer, opcode, "<"))
                        break;
                    }
                    case wasmOpcodeI32LtU:
                    case wasmOpcodeI64LtU:
                    case wasmOpcodeF32Lt:
                    case wasmOpcodeF64Lt: {
                        MUST (wasmCWriteInfixBinaryExpr(writer, wasmValueTypeI32, "<", false))
                        break;
                    }
                    case wasmOpcodeI32LeS:
                    case wasmOpcodeI64LeS: {
                        MUST (wasmCWriteSignedInfixBinaryExpr(writer, opcode, "<="))
                        break;
                    }
                    case wasmOpcodeI32LeU:
                    case wasmOpcodeI64LeU:
                    case wasmOpcodeF32Le:
                    case wasmOpcodeF64Le: {
                        MUST (wasmCWriteInfixBinaryExpr(writer, wasmValueTypeI32, "<=", false))
                        break;
                    }
                    case wasmOpcodeI32GtS:
                    case wasmOpcodeI64GtS: {
                        MUST (wasmCWriteSignedInfixBinaryExpr(writer, opcode, ">"))
                        break;
                    }
                    case wasmOpcodeI32GtU:
                    case wasmOpcodeI64GtU:
                    case wasmOpcodeF32Gt:
                    case wasmOpcodeF64Gt: {
                        MUST (wasmCWriteInfixBinaryExpr(writer, wasmValueTypeI32, ">", false))
                        break;
                    }
                    case wasmOpcodeI32GeS:
                    case wasmOpcodeI64GeS: {
                        MUST (wasmCWriteSignedInfixBinaryExpr(writer, opcode, ">="))
                        break;
                    }
                    case wasmOpcodeI32GeU:
                    case wasmOpcodeI64GeU:
                    case wasmOpcodeF32Ge:
                    case wasmOpcodeF64Ge: {
                        MUST (wasmCWriteInfixBinaryExpr(writer, wasmValueTypeI32, ">=", false))
                        break;
                    }
                    case wasmOpcodeI32Add: {
                        MUST (wasmCWriteInfixBinaryExpr(writer, wasmValueTypeI32, "+", true))
                        break;
                    }
                    case wasmOpcodeI64Add: {
                        MUST (wasmCWriteInfixBinaryExpr(writer, wasmValueTypeI64, "+", true))
                        break;
                    }
                    case wasmOpcodeF32Add: {
                        MUST (wasmCWriteInfixBinaryExpr(writer, wasmValueTypeF32, "+", true))
                        break;
                    }
                    case wasmOpcodeF64Add: {
                        MUST (wasmCWriteInfixBinaryExpr(writer, wasmValueTypeF64, "+", true))
                        break;
                    }
                    case wasmOpcodeI32Sub: {
                        MUST (wasmCWriteInfixBinaryExpr(writer, wasmValueTypeI32, "-", true))
                        break;
                    }
                    case wasmOpcodeI64Sub: {
                        MUST (wasmCWriteInfixBinaryExpr(writer, wasmValueTypeI64, "-", true))
                        break;
                    }
                    case wasmOpcodeF32Sub: {
                        MUST (wasmCWriteInfixBinaryExpr(writer, wasmValueTypeF32, "-", true))
                        break;
                    }
                    case wasmOpcodeF64Sub: {
                       MUST (wasmCWriteInfixBinaryExpr(writer, wasmValueTypeF64, "-", true))
                        break;
                    }
                    case wasmOpcodeI32Mul: {
                        MUST (wasmCWriteInfixBinaryExpr(writer, wasmValueTypeI32, "*", true))
                        break;
                    }
                    case wasmOpcodeI64Mul: {
                        MUST (wasmCWriteInfixBinaryExpr(writer, wasmValueTypeI64, "*", true))
                        break;
                    }
                    case wasmOpcodeF32Mul: {
                        MUST (wasmCWriteInfixBinaryExpr(writer, wasmValueTypeF32, "*", true))
                        break;
                    }
                    case wasmOpcodeF64Mul: {
                        MUST (wasmCWriteInfixBinaryExpr(writer, wasmValueTypeF64, "*", true))
                        break;
                    }
                    case wasmOpcodeI32DivS: {
                        MUST (wasmCWritePrefixBinaryExpr(writer, wasmValueTypeI32, "I32_DIV_S"))
                        break;
                    }
                    case wasmOpcodeI64DivS: {
                        MUST (wasmCWritePrefixBinaryExpr(writer, wasmValueTypeI64, "I64_DIV_S"))
                        break;
                    }
                    case wasmOpcodeI32DivU: {
                        MUST (wasmCWritePrefixBinaryExpr(writer, wasmValueTypeI32, "DIV_U"))
                        break;
                    }
                    case wasmOpcodeI64DivU: {
                        MUST (wasmCWritePrefixBinaryExpr(writer, wasmValueTypeI64, "DIV_U"))
                        break;
                    }
                    case wasmOpcodeF32Div: {
                        MUST (wasmCWriteInfixBinaryExpr(writer, wasmValueTypeF32, "/", true))
                        break;
                    }
                    case wasmOpcodeF64Div: {
                        MUST (wasmCWriteInfixBinaryExpr(writer, wasmValueTypeF64, "/", true))
                        break;
                    }
                    case wasmOpcodeI32Eqz:
                    case wasmOpcodeI64Eqz: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI32, "!"))
                        break;
                    }
                    case wasmOpcodeI32And: {
                        MUST (wasmCWriteInfixBinaryExpr(writer, wasmValueTypeI32, "&", true))
                        break;
                    }
                    case wasmOpcodeI64And: {
                        MUST (wasmCWriteInfixBinaryExpr(writer, wasmValueTypeI64, "&", true))
                        break;
                    }
                    case wasmOpcodeI32Or: {
                        MUST (wasmCWriteInfixBinaryExpr(writer, wasmValueTypeI32, "|", true))
                        break;
                    }
                    case wasmOpcodeI64Or: {
                        MUST (wasmCWriteInfixBinaryExpr(writer, wasmValueTypeI64, "|", true))
                        break;
                    }
                    case wasmOpcodeI32Xor: {
                        MUST (wasmCWriteInfixBinaryExpr(writer, wasmValueTypeI32, "^", true))
                        break;
                    }
                    case wasmOpcodeI64Xor: {
                        MUST (wasmCWriteInfixBinaryExpr(writer, wasmValueTypeI64, "^", true))
                        break;
                    }
                    case wasmOpcodeI32RemS: {
                        MUST (wasmCWritePrefixBinaryExpr(writer, wasmValueTypeI32, "I32_REM_S"))
                        break;
                    }
                    case wasmOpcodeI64RemS: {
                        MUST (wasmCWritePrefixBinaryExpr(writer, wasmValueTypeI64, "I64_REM_S"))
                        break;
                    }
                    case wasmOpcodeI32RemU: {
                        MUST (wasmCWritePrefixBinaryExpr(writer, wasmValueTypeI32, "REM_U"))
                        break;
                    }
                    case wasmOpcodeI64RemU: {
                        MUST (wasmCWritePrefixBinaryExpr(writer, wasmValueTypeI64, "REM_U"))
                        break;
                    }
                    case wasmOpcodeI32Clz: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI32, "I32_CLZ"))
                        break;
                    }
                    case wasmOpcodeI64Clz: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI64, "I64_CLZ"))
                        break;
                    }
                    case wasmOpcodeI32Ctz: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI32, "I32_CTZ"))
                        break;
                    }
                    case wasmOpcodeI64Ctz: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI64, "I64_CTZ"))
                        break;
                    }
                    case wasmOpcodeI32PopCnt: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI32, "I32_POPCNT"))
                        break;
                    }
                    case wasmOpcodeI64PopCnt: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI64, "I64_POPCNT"))
                        break;
                    }
                    case wasmOpcodeF32Neg: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeF32, "-"))
                        break;
                    }
                    case wasmOpcodeF64Neg: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeF64, "-"))
                        break;
                    }
                    case wasmOpcodeF32Abs: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeF32, "fabsf"))
                        break;
                    }
                    case wasmOpcodeF64Abs: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeF64, "fabs"))
                        break;
                    }
                    case wasmOpcodeF32Sqrt: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeF32, "sqrtf"))
                        break;
                    }
                    case wasmOpcodeF64Sqrt: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeF64, "sqrt"))
                        break;
                    }
                    case wasmOpcodeF32Ceil: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeF32, "ceilf"))
                        break;
                    }
                    case wasmOpcodeF64Ceil: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeF64, "ceil"))
                        break;
                    }
                    case wasmOpcodeF32Floor: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeF32, "floorf"))
                        break;
                    }
                    case wasmOpcodeF64Floor: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeF64, "floor"))
                        break;
                    }
                    case wasmOpcodeF32Trunc: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeF32, "truncf"))
                        break;
                    }
                    case wasmOpcodeF64Trunc: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeF64, "trunc"))
                        break;
                    }
                    case wasmOpcodeF32Nearest: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeF32, "nearbyintf"))
                        break;
                    }
                    case wasmOpcodeF64Nearest: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeF64, "nearbyint"))
                        break;
                    }
                    case wasmOpcodeI32Extend8S: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI32, "(U32)(U32)(I8)(U8)"));
                        break;
                    }
                    case wasmOpcodeI32Extend16S: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI32, "(U32)(I32)(I16)(U16)"));
                        break;
                    }
                    case wasmOpcodeI64Extend8S: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI64, "(U64)(I64)(I8)(U8)"));
                        break;
                    }
                    case wasmOpcodeI64Extend16S: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI64, "(U64)(I64)(I16)(U16)"));
                        break;
                    }
                    case wasmOpcodeI64Extend32S: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI64, "(U64)(I64)(I32)(U32)"));
                        break;
                    }
                    case wasmOpcodeI32Shl:
                    case wasmOpcodeI64Shl: {
                        MUST (wasmCWriteShiftLeftExpr(writer, opcode))
                        break;
                    }
                    case wasmOpcodeI32ShrS:
                    case wasmOpcodeI64ShrS: {
                        MUST (wasmCWriteSignedShiftRightExpr(writer, opcode))
                        break;
                    }
                    case wasmOpcodeI32ShrU:
                    case wasmOpcodeI64ShrU: {
                        MUST (wasmCWriteUnsignedShiftRightExpr(writer, opcode))
                        break;
                    }
                    case wasmOpcodeI32Rotl: {
                        MUST (wasmCWritePrefixBinaryExpr(writer, wasmValueTypeI32, "I32_ROTL"))
                        break;
                    }
                    case wasmOpcodeI64Rotl: {
                        MUST (wasmCWritePrefixBinaryExpr(writer, wasmValueTypeI64, "I64_ROTL"))
                        break;
                    }
                    case wasmOpcodeI32Rotr: {
                        MUST (wasmCWritePrefixBinaryExpr(writer, wasmValueTypeI32, "I32_ROTR"))
                        break;
                    }
                    case wasmOpcodeI64Rotr: {
                        MUST (wasmCWritePrefixBinaryExpr(writer, wasmValueTypeI64, "I64_ROTR"))
                        break;
                    }
                    case wasmOpcodeF32Min: {
                        MUST (wasmCWritePrefixBinaryExpr(writer, wasmValueTypeF32, "FMIN"))
                        break;
                    }
                    case wasmOpcodeF64Min: {
                        MUST (wasmCWritePrefixBinaryExpr(writer, wasmValueTypeF64, "FMIN"))
                        break;
                    }
                    case wasmOpcodeF32Max: {
                        MUST (wasmCWritePrefixBinaryExpr(writer, wasmValueTypeF32, "FMAX"))
                        break;
                    }
                    case wasmOpcodeF64Max: {
                        MUST (wasmCWritePrefixBinaryExpr(writer, wasmValueTypeF64, "FMAX"))
                        break;
                    }
                    case wasmOpcodeF32CopySign: {
                        MUST (wasmCWritePrefixBinaryExpr(writer, wasmValueTypeF32, "copysignf"))
                        break;
                    }
                    case wasmOpcodeF64CopySign: {
                        MUST (wasmCWritePrefixBinaryExpr(writer,  wasmValueTypeF64, "copysign"))
                        break;
                    }
                    case wasmOpcodeI64ExtendI32S: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI64, "(U64)(I64)(I32)"))
                        break;
                    }
                    case wasmOpcodeI64ExtendI32U: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI64, "(U64)"))
                        break;
                    }
                    case wasmOpcodeI32WrapI64: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI32, "(U32)"))
                        break;
                    }
                    case wasmOpcodeI32TruncF32S: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI32, "I32_TRUNC_S_F32"))
                        break;
                    }
                    case wasmOpcodeI64TruncF32S: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI64, "I64_TRUNC_S_F32"))
                        break;
                    }
                    case wasmOpcodeI32TruncF64S: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI32, "I32_TRUNC_S_F64"))
                        break;
                    }
                    case wasmOpcodeI64TruncF64S: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI64, "I64_TRUNC_S_F64"))
                        break;
                    }
                    case wasmOpcodeI32TruncF32U: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI32, "I32_TRUNC_U_F32"))
                        break;
                    }
                    case wasmOpcodeI64TruncF32U: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI64, "I64_TRUNC_U_F32"))
                        break;
                    }
                    case wasmOpcodeI32TruncF64U: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI32, "I32_TRUNC_U_F64"))
                        break;
                    }
                    case wasmOpcodeI64TruncF64U: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI64, "I64_TRUNC_U_F64"))
                        break;
                    }
                    case wasmOpcodeF32ConvertI32S: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeF32, "(F32)(I32)"))
                        break;
                    }
                    case wasmOpcodeF32ConvertI64S: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeF32, "(F32)(I64)"))
                        break;
                    }
                    case wasmOpcodeF32ConvertI32U: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeF32, "(F32)"))
                        break;
                    }
                    case wasmOpcodeF32DemoteF64: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeF32, "f32_demote_f64"))
                        break;
                    }
                    case wasmOpcodeF32ConvertI64U: {
                        /* TODO */
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeF32, "(F32)"))
                        break;
                    }
                    case wasmOpcodeF64ConvertI32S: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeF64, "(F64)(I32)"))
                        break;
                    }
                    case wasmOpcodeF64ConvertI64S: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeF64, "(F64)(I64)"))
                        break;
                    }
                    case wasmOpcodeF64ConvertI32U: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeF64, "(F64)"))
                        break;
                    }
                    case wasmOpcodeF64PromoteF32: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeF64, "f64_promote_f32"))
                        break;
                    }
                    case wasmOpcodeF64ConvertI64U: {
                        /* TODO */
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeF64, "(F64)"))
                        break;
                    }
                    case wasmOpcodeF32ReinterpretI32: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeF32, "f32_reinterpret_i32"))
                        break;
                    }
                    case wasmOpcodeI32ReinterpretF32: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI32, "i32_reinterpret_f32"))
                        break;
                    }
                    case wasmOpcodeF64ReinterpretI64: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeF64, "f64_reinterpret_i64"))
                        break;
                    }
                    case wasmOpcodeI64ReinterpretF64: {
                        MUST (wasmCWriteUnaryExpr(writer, wasmValueTypeI64, "i64_reinterpret_f64"))
                        break;
                    }
                    default: {
                        wasmDiagnosticReportUnsupportedOpcode(
                            writer->diagnostics,
                            wasmDiagnosticOpcodeUnprefixed,
                            (U32)opcode
                        );
                        return false;
                    }
                }
            }
        }
    }

    return true;
}

static
void
wasmCWriteStackDeclarations(
    WasmOutput* file,
    const WasmStackDeclarations* stackDeclarations,
    const bool pretty
) {
    WasmValueType testType = 0;
    for (; testType < wasmValueType_count; testType++) {
        U32 written = 0;

        U32 stackDeclarationIndex = 0;
        for (; stackDeclarationIndex < stackDeclarations->length; stackDeclarationIndex++) {
            if (!wasmStackDeclarationsIsSet(stackDeclarations, stackDeclarationIndex, testType)) {
                continue;
            }
            if (written == 0) {
                if (pretty) {
                    wasmOutputString(file, indentation);
                }
                wasmOutputString(file, valueTypeNames[testType]);
                wasmOutputChar(file, ' ');
            } else {
                if (pretty) {
                    wasmOutputString(file, ", ");
                } else {
                    wasmOutputChar(file, ',');
                }
            }

            wasmCWriteStackName(file, stackDeclarationIndex, testType);

            written++;
        }

        if (written > 0) {
            wasmOutputString(file, ";\n");
        }
    }
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteFunctionReturn(
    WasmCFunctionWriter* writer,
    const WasmFunctionType type
) {
    U32 index;
    const bool reachable = !writer->ignore || writer->labelStack->labels.labels[0].branched;
    if (type.resultCount == 0) {
        return true;
    }
    MUST (wasmCWriteIndent(writer))
    if (type.resultCount > 1) {
        MUST (wasmCWrite(writer, "{\n"))
        writer->indent++;
        MUST (wasmCWriteIndent(writer))
        MUST (wasmCWriteReturnType(writer->output, type))
        MUST (wasmCWriteChar(writer, ' '))
        MUST (wasmCWrite(writer, resultName))
        MUST (wasmCWrite(writer, ";\n"))
    }
    for (index = 0; index < type.resultCount; index++) {
        if (type.resultCount > 1) {
            MUST (wasmCWriteIndent(writer))
            MUST (wasmCWrite(writer, resultName))
            MUST (wasmCWrite(writer, ".v"))
            wasmOutputU32(writer->output, index);
            MUST (wasmCWriteAssign(writer))
        } else {
            MUST (wasmCWrite(writer, "return "))
        }
        if (reachable) {
            MUST (wasmStackDeclarationsSet(writer->stackDeclarations, index, type.resultTypes[index]))
            MUST (wasmCWriteStackName(writer->output, index, type.resultTypes[index]))
        } else {
            /* Supply a typed return value for an unreachable exit. */
            MUST (wasmCWrite(writer, type.resultTypes[index] == wasmValueTypeV128
                ? "simde_wasm_i32x4_splat(0)" : type.resultTypes[index] == wasmValueTypeFuncRef
                    ? "wasmNullFuncRef" : "0"))
        }
        MUST (wasmCWrite(writer, ";\n"))
    }
    if (type.resultCount > 1) {
        MUST (wasmCWriteIndent(writer))
        MUST (wasmCWrite(writer, "return "))
        MUST (wasmCWrite(writer, resultName))
        MUST (wasmCWrite(writer, ";\n"))
        writer->indent--;
        MUST (wasmCWriteIndent(writer))
        MUST (wasmCWrite(writer, "}\n"))
    }
    return true;
}

static bool WARN_UNUSED_RESULT
wasmCWriteFunctionSignature(
    WasmOutput*, const WasmModule*, const char*, const WasmFunction,
    const U32, const bool, const bool, const bool
);

static
void
wasmCWriteMemoryCache(
    WasmOutput* file,
    const U32 memoryIndex,
    const U32 indent,
    const bool pretty,
    const bool declaration
) {
    static const char* const types[] = {"U8* ", "U64 "};
    static const char* const names[] = {"Data", "Size"};
    static const char* const fields[] = {"->data;\n", "->size;\n"};
    U32 field;
    for (field = 0; field < 2; field++) {
        U32 level;
        if (pretty) {
            for (level = 0; level <= indent; level++) {
                wasmOutputString(file, indentation);
            }
        }
        if (declaration) wasmOutputString(file, types[field]);
        wasmCWriteMemoryName(file, memoryIndex);
        wasmOutputString(file, names[field]);
        wasmOutputString(file, pretty ? " = " : "=");
        wasmCWriteMemoryName(file, memoryIndex);
        wasmOutputString(file, fields[field]);
    }
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteFunctionBody(
    WasmOutput* file,
    OutputBuffer* buffer,
    WasmTypeStack* typeStack,
    WasmStackDeclarations* stackDeclarations,
    WasmLabelStack* labelStack,
    WasmCControlStack* controlStack,
    WasmCInstanceUses* instanceUses,
    const WasmModule* module,
    const char* moduleName,
    const WasmFunction function,
    const U32 moduleFunctionIndex,
    WasmDebugLines* debugLines,
    const bool pretty,
    const bool debug,
    const bool multipleModules,
    WasmDiagnosticContext* diagnostics
) {
    Buffer code = function.code;
    bool usesSIMD = false;
    U32 localDeclaration;
    size_t resourceUse;
    WasmLabel label = wasmEmptyLabel;
    WasmBlockSignature signature = wasmEmptyBlockSignature;

    const WasmFunctionType functionType =
        module->functionTypes.functionTypes[function.functionTypeIndex];

    signature.indexed = true;
    signature.typeIndex = function.functionTypeIndex;

    if (buffer->data == NULL && !outputBufferInitialize(buffer)) {
        wasmDiagnosticReportAllocationFailed(diagnostics);
        return false;
    }
    buffer->length = 0;
    buffer->data[0] = 0;

    {
        WasmOutput output = wasmOutputForBuffer(buffer, diagnostics);
        WasmCFunctionWriter writer;
        writer.output = &output;
        writer.buffer = buffer;
        writer.diagnostics = diagnostics;
        writer.typeStack = typeStack;
        writer.stackDeclarations = stackDeclarations;
        writer.labelStack = labelStack;
        writer.controlStack = controlStack;
        writer.module = module;
        writer.moduleName = moduleName;
        writer.function = function;
        writer.code = &code;
        writer.codeStart = code.data;
        writer.indent = 0;
        writer.ignore = false;
        writer.pretty = pretty;
        writer.debug = debug;
        writer.multipleModules = multipleModules;
        writer.debugLines = debugLines;
        writer.usesSIMD = &usesSIMD;
        writer.instanceUses = instanceUses;

        MUST (wasmLabelStackPush(writer.labelStack, 0, signature, false, &label))
        MUST (wasmCWriteCode(&writer))
        MUST (wasmCWriteLabel(&writer, label.index))
        MUST (wasmCWriteFunctionReturn(&writer, functionType))
    }

    for (localDeclaration = 0; localDeclaration < function.localsDeclarations.declarationCount; localDeclaration++) {
        if (function.localsDeclarations.declarations[localDeclaration].type == wasmValueTypeV128) usesSIMD = true;
    }
    if (usesSIMD) wasmOutputString(file, "#include \"w2c2_simd.h\"\n");
    MUST (wasmCWriteFunctionSignature(file, module, moduleName, function,
        moduleFunctionIndex, true, pretty, multipleModules))
    wasmOutputString(file, " {\n");
    if (pretty) {
        wasmOutputString(file, indentation);
    }
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "Instance* i = (");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "Instance*)instance;\n");
    /* Memory objects remain at fixed addresses for the instance lifetime.
     * Cache their pointers to avoid reloading instance fields after stores.
     * Keep data and size in the object:
     * memory.grow can change them directly or through a call. */
    for (resourceUse = 0; resourceUse < instanceUses->memories.length; resourceUse++) {
        const U32 memoryIndex = instanceUses->memories.indices[resourceUse];
        if (pretty) {
            wasmOutputString(file, indentation);
        }
        wasmOutputString(file, "wasmMemory* ");
        wasmCWriteMemoryName(file, memoryIndex);
        wasmOutputString(file, pretty ? " = " : "=");
        MUST (wasmCWriteMemoryUse(file, memoryIndex, NULL, true))
        wasmOutputString(file, ";\n");
    }
    /* Cache nonshared data and size until a call or memory.grow.
     * Shared memories continue to use the original synchronized helpers. */
    for (resourceUse = 0; resourceUse < instanceUses->cachedMemories.length; resourceUse++) {
        const U32 memoryIndex = instanceUses->cachedMemories.indices[resourceUse];
        wasmCWriteMemoryCache(file, memoryIndex, 0, pretty, true);
    }
    /* Imported table objects remain fixed,
     * but calls and table.grow can change their entries, buffer, and size. */
    for (resourceUse = 0; resourceUse < instanceUses->tables.length; resourceUse++) {
        const U32 tableIndex = instanceUses->tables.indices[resourceUse];
        if (pretty) wasmOutputString(file, indentation);
        wasmCWriteTableType(file, wasmModuleGetTableType(module, tableIndex));
        wasmOutputString(file, "* ");
        wasmCWriteTableName(file, tableIndex);
        wasmOutputString(file, pretty ? " = " : "=");
        MUST (wasmCWriteTableUse(file, module, tableIndex, true))
        wasmOutputString(file, ";\n");
    }
    /* Immutable global values remain fixed after initialization.
     * Cache only the pointer for mutable imports:
     * global.set and calls must observe and update the shared storage. */
    for (resourceUse = 0; resourceUse < instanceUses->globals.length; resourceUse++) {
        const U32 globalIndex = instanceUses->globals.indices[resourceUse];
        const WasmGlobalType type = wasmCGetGlobalType(module, globalIndex);
        if (pretty) wasmOutputString(file, indentation);
        wasmOutputString(file, valueTypeNames[type.valueType]);
        wasmOutputString(file, type.mutable ? "* " : " ");
        wasmCWriteGlobalName(file, globalIndex);
        wasmOutputString(file, pretty ? " = " : "=");
        MUST (wasmCWriteGlobalUse(file, module, globalIndex, type.mutable))
        wasmOutputString(file, ";\n");
    }
    wasmCWriteLocalsDeclarations(file, module, function, pretty);
    wasmCWriteStackDeclarations(file, stackDeclarations, pretty);
    {
        size_t offset = 0;
        size_t insertionIndex;
        for (insertionIndex = 0; insertionIndex < instanceUses->insertions.length; insertionIndex++) {
            const WasmCInsertion insertion = instanceUses->insertions.insertions[insertionIndex];
            wasmOutputWrite(file, buffer->data + offset, insertion.offset - offset);
            for (resourceUse = 0; resourceUse < instanceUses->cachedMemories.length; resourceUse++) {
                const U32 memoryIndex = instanceUses->cachedMemories.indices[resourceUse];
                wasmCWriteMemoryCache(file, memoryIndex, insertion.indent, pretty, false);
            }
            offset = insertion.offset;
        }
        wasmOutputWrite(file, buffer->data + offset, buffer->length - offset);
    }
    wasmOutputString(file, "}\n");

    return !file->failed;
}



static
bool
WARN_UNUSED_RESULT
wasmCWriteFunctionSignature(
    WasmOutput* file,
    const WasmModule* module,
    const char* moduleName,
    const WasmFunction function,
    const U32 functionIndex,
    const bool writeParameterNames,
    const bool pretty,
    const bool prefix
) {
    const WasmFunctionType functionType =
        module->functionTypes.functionTypes[function.functionTypeIndex];

    MUST (wasmCWriteReturnType(file, functionType))
    wasmOutputChar(file, ' ');
    wasmCWriteFunctionUse(file, module, moduleName, functionIndex, false, prefix);
    wasmCWriteParameters(
        file,
        NULL,
        functionType,
        writeParameterNames,
        pretty
    );
    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteFunctionDeclarations(
    WasmOutput* file,
    const WasmModule* module,
    const char* moduleName,
    const bool pretty,
    const bool debug,
    const bool multipleModules
) {
    const size_t functionImportCount = module->functionImports.length;
    const U32 functionCount = module->functions.count;

    U32 declaredFunctionIndex = 0;
    for (; declaredFunctionIndex < functionCount; declaredFunctionIndex++) {
        const WasmFunction function = module->functions.functions[declaredFunctionIndex];
        const U32 moduleFunctionIndex = assertSizeU32(functionImportCount) + declaredFunctionIndex;
        MUST (wasmCWriteFunctionSignature(
            file,
            module,
            moduleName,
            function,
            moduleFunctionIndex,
            false,
            pretty,
            multipleModules
        ))

        if (debug && function.exportName.data == NULL && moduleFunctionIndex < module->functionNames.length) {
            const WasmName functionName = module->functionNames.names[moduleFunctionIndex];
            /* Assembly labels cannot contain NUL bytes. */
            if (functionName.data != NULL) {
                wasmOutputString(file, " __asm__(\"");
                wasmCWriteDebugName(file, moduleName, moduleFunctionIndex, functionName);
                wasmOutputString(file, "\")");
            }
        }
        wasmOutputString(file, ";\n\n");
    }
    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteFunctionImplementations(
    WasmOutput* file,
    OutputBuffer* functionBuffer,
    const WasmModule* module,
    const char* moduleName,
    const U32 startIDIndex,
    const U32 endIDIndex,
    const WasmFunctionIDs functionIDs,
    const bool pretty,
    const bool debug,
    const bool multipleModules,
    WasmDiagnosticContext* diagnostics
) {
    const size_t functionImportCount = module->functionImports.length;

    WasmTypeStack typeStack = wasmEmptyTypeStack;
    WasmStackDeclarations stackDeclarations = wasmEmptyStackDeclarations;
    WasmLabelStack labelStack = wasmEmptyLabelStack;
    WasmCControlStack controlStack = {0, 0, NULL};
    WasmCInstanceUses instanceUses = {{0, 0, NULL}, {0, 0, NULL}, {0, 0, NULL}, {0, 0, NULL}, {0, 0, NULL}};
    bool result = false;

    U32 functionIDIndex = startIDIndex;
    for (; functionIDIndex < endIDIndex; functionIDIndex++) {
        const WasmFunctionID functionID = functionIDs.functionIDs[functionIDIndex];
        const U32 functionIndex = functionID.functionIndex;
        const WasmFunction function = module->functions.functions[functionIndex];
        WasmDebugLines debugLines = debug
            ? wasmCDebugLinesAtAddress(module->debugLines, function.start)
            : emptyWasmDebugLines;

        diagnostics->location.hasFunctionIndex = true;
        diagnostics->location.functionIndex = assertSizeU32(functionImportCount) + functionIndex;
        wasmTypeStackClear(&typeStack);
        wasmStackDeclarationsClear(&stackDeclarations);
        wasmLabelStackClear(&labelStack);
        controlStack.length = 0;
        instanceUses.memories.length = 0;
        instanceUses.tables.length = 0;
        instanceUses.globals.length = 0;
        instanceUses.cachedMemories.length = 0;
        instanceUses.insertions.length = 0;

        if (debug) {
            const WasmDebugLine* debugLine = wasmCGetDebugLine(&debugLines, function.start);
            if (debugLine != NULL) {
                MUST_OR_GOTO (cleanup, wasmCWriteDebugLine(file, debugLine))
            }
        }

        MUST_OR_GOTO (cleanup, wasmCWriteFunctionBody(
            file,
            functionBuffer,
            &typeStack,
            &stackDeclarations,
            &labelStack,
            &controlStack,
            &instanceUses,
            module,
            moduleName,
            function,
            assertSizeU32(functionImportCount) + functionIndex,
            &debugLines,
            pretty,
            debug,
            multipleModules,
            diagnostics
        ))
        wasmOutputString(file, "\n");
        if (file->failed) {
            goto cleanup;
        }
    }

    result = true;

cleanup:
    if (!result && !diagnostics->hasError) {
        wasmDiagnosticReportTranslationFailed(diagnostics);
    }
    wasmTypeStackFree(&typeStack);
    wasmStackDeclarationsFree(&stackDeclarations);
    wasmLabelsFree(&labelStack.labels);
    wasmCControlStackFree(&controlStack);
    wasmCIndicesFree(&instanceUses.memories);
    wasmCIndicesFree(&instanceUses.tables);
    wasmCIndicesFree(&instanceUses.globals);
    wasmCIndicesFree(&instanceUses.cachedMemories);
    wasmCInsertionsFree(&instanceUses.insertions);
    return result;
}

static
W2C2_INLINE
void
wasmCWriteGlobalImportType(
    WasmOutput* file,
    const WasmGlobalImport import
) {
    wasmOutputString(file, valueTypeNames[import.globalType.valueType]);
    wasmOutputChar(file, '*');
}

static
void
wasmCWriteGlobalImports(
    WasmOutput* file,
    const WasmModule* module,
    const bool pretty
) {
    const size_t globalImportCount = module->globalImports.length;
    U32 globalIndex = 0;
    for (; globalIndex < globalImportCount; globalIndex++) {
        const WasmGlobalImport import = module->globalImports.imports[globalIndex];
        if (pretty) {
            wasmOutputString(file, indentation);
        }
        wasmCWriteGlobalImportType(file, import);
        if (pretty) {
            wasmOutputChar(file, ' ');
        }
        wasmCWriteGlobalName(file, globalIndex);
        wasmOutputString(file, ";\n");
    }
}

static
void
wasmCWriteGlobals(
    WasmOutput* file,
    const WasmModule* module,
    const bool pretty
) {
    const size_t globalImportCount = module->globalImports.length;
    const U32 globalCount = module->globals.count;

    U32 globalIndex = 0;
    for (; globalIndex < globalCount; globalIndex++) {
        const WasmGlobal global = module->globals.globals[globalIndex];
        if (pretty) {
            wasmOutputString(file, indentation);
        }
        wasmOutputString(file, valueTypeNames[global.type.valueType]);
        wasmOutputChar(file, ' ');
        wasmCWriteGlobalName(file, assertSizeU32(globalImportCount) + globalIndex);
        wasmOutputString(file, ";\n");
    }
}

/* Open a C89 scope containing the expression's typed temporaries and computation.
 * The caller consumes stack slot zero and closes the scope after its statement. */
static
bool
WARN_UNUSED_RESULT
wasmCWriteConstantExprBegin(
    WasmOutput* file,
    const WasmModule* module,
    const char* moduleName,
    Buffer code,
    const bool pretty,
    const bool multipleModules,
    WasmDiagnosticContext* diagnostics
) {
    OutputBuffer buffer = emptyOutputBuffer;
    WasmTypeStack types = wasmEmptyTypeStack;
    WasmStackDeclarations declarations = wasmEmptyStackDeclarations;
    WasmCFunctionWriter writer;
    WasmOutput output;
    bool usesSIMD = false;
    bool result = false;
    if (file->failed) return false;
    if (!outputBufferInitialize(&buffer)) {
        wasmDiagnosticReportAllocationFailed(diagnostics);
        return false;
    }
    output = wasmOutputForBuffer(&buffer, diagnostics);
    memset(&writer, 0, sizeof(writer));
    writer.output = &output;
    writer.diagnostics = diagnostics;
    writer.typeStack = &types;
    writer.stackDeclarations = &declarations;
    writer.module = module;
    writer.moduleName = moduleName;
    writer.code = &code;
    writer.pretty = pretty;
    writer.multipleModules = multipleModules;
    writer.usesSIMD = &usesSIMD;
    MUST_OR_GOTO (cleanup, wasmCWriteCode(&writer))
    wasmOutputString(file, "{\n");
    wasmCWriteStackDeclarations(file, &declarations, pretty);
    wasmOutputWrite(file, buffer.data, buffer.length);
    result = !file->failed;
cleanup:
    if (!result && !diagnostics->hasError) {
        wasmDiagnosticReportTranslationFailed(diagnostics);
    }
    outputBufferFree(&buffer);
    wasmTypeStackFree(&types);
    wasmStackDeclarationsFree(&declarations);
    return result;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteInitGlobals(
    WasmOutput* file,
    const WasmModule* module,
    const char* moduleName,
    const bool pretty,
    const bool multipleModules,
    WasmDiagnosticContext* diagnostics
) {
    const size_t globalImportCount = module->globalImports.length;
    const U32 globalCount = module->globals.count;

    if (globalCount > 0) {
        wasmOutputString(file, "static void ");
        wasmCWriteModuleName(file, moduleName);
        wasmOutputString(file, "InitGlobals(");
        wasmCWriteModuleName(file, moduleName);
        wasmOutputString(file, "Instance* i) {\n");

        {
            U32 globalIndex = 0;
            for (; globalIndex < globalCount; globalIndex++) {
                const WasmGlobal global = module->globals.globals[globalIndex];

                MUST (wasmCWriteConstantExprBegin(file, module, moduleName, global.init,
                    pretty, multipleModules, diagnostics))
                if (pretty) {
                    wasmOutputString(file, indentation);
                }
                wasmCWriteGlobalUse(file, module, assertSizeU32(globalImportCount) + globalIndex, false);
                if (pretty) {
                    wasmOutputString(file, " = ");
                } else {
                    wasmOutputChar(file, '=');
                }
                MUST (wasmCWriteStackName(file, 0, global.type.valueType))
                wasmOutputString(file, ";\n}\n");
            }
        }

        wasmOutputString(file, "}\n\n");
    }

    return !file->failed;
}

static
W2C2_INLINE
void
wasmCWriteInitImportAssignment(
    WasmOutput* file,
    const char prefix,
    const U32 index,
    const bool pretty
) {
    if (pretty) {
        wasmOutputString(file, indentation);
    }
    wasmOutputString(file, "i->");
    wasmOutputChar(file, prefix);
    wasmOutputU32(file, index);
    if (pretty) {
        wasmOutputString(file, " =\n");
        if (pretty) {
            wasmOutputString(file, indentation);
            wasmOutputString(file, indentation);
        }
    } else {
        wasmOutputChar(file, '=');
    }
}

static
W2C2_INLINE
void
wasmCWriteInitImportValue(
    WasmOutput* file,
    const WasmName module,
    const WasmName name
) {
    wasmOutputString(file, "resolve(wasmNameFromBytes(\"");
    wasmCWriteStringContents(file, module.data, module.length);
    wasmOutputString(file, "\", ");
    wasmOutputU64(file, module.length);
    wasmOutputString(file, "), wasmNameFromBytes(\"");
    wasmCWriteStringContents(file, name.data, name.length);
    wasmOutputString(file, "\", ");
    wasmOutputU64(file, name.length);
    wasmOutputString(file, "));\n");
}

static
W2C2_INLINE
bool
WARN_UNUSED_RESULT
wasmCWriteFunctionImport(
    WasmOutput* file,
    const WasmModule* module,
    const char* moduleName,
    const WasmFunctionImport import,
    const bool pretty,
    const bool prefix
) {
    const WasmFunctionType functionType = module->functionTypes.functionTypes[import.functionTypeIndex];
    MUST (wasmCWriteReturnType(file, functionType))
    wasmOutputChar(file, ' ');
    wasmCWriteFunctionImportName(file, prefix ? moduleName : NULL, import.module, import.name);
    wasmCWriteParameters(file, NULL, functionType, false, pretty);
    return true;
}

static
void
wasmCWriteInitGlobalImports(
    WasmOutput* file,
    const WasmModule* module,
    const bool pretty
) {
    const size_t globalImportCount = module->globalImports.length;
    U32 globalIndex = 0;
    for (; globalIndex < globalImportCount; globalIndex++) {
        const WasmGlobalImport import = module->globalImports.imports[globalIndex];
        wasmCWriteInitImportAssignment(file, globalNamePrefix, globalIndex, pretty);
        wasmOutputChar(file, '(');
        wasmCWriteGlobalImportType(file, import);
        wasmOutputChar(file, ')');
        wasmCWriteInitImportValue(file, import.module, import.name);
    }
}

static
W2C2_INLINE
void
wasmCWriteMemoryType(
    WasmOutput* file
) {
    wasmOutputString(file, "wasmMemory*");
}

static
void
wasmCWriteInitMemoryImports(
    WasmOutput* file,
    const WasmModule* module,
    const bool pretty
) {
    const size_t memoryImportCount = module->memoryImports.length;

    U32 memoryIndex = 0;
    for (; memoryIndex < memoryImportCount; memoryIndex++) {
        const WasmMemoryImport import = module->memoryImports.imports[memoryIndex];
        wasmCWriteInitImportAssignment(file, memoryNamePrefix, memoryIndex, pretty);
        wasmOutputChar(file, '(');
        wasmCWriteMemoryType(file);
        wasmOutputChar(file, ')');
        wasmCWriteInitImportValue(file, import.module, import.name);
    }
}

static
void
wasmCWriteInitTableImports(
    WasmOutput* file,
    const WasmModule* module,
    const bool pretty
) {
    const size_t tableImportCount = module->tableImports.length;

    U32 tableIndex = 0;
    for (; tableIndex < tableImportCount; tableIndex++) {
        const WasmTableImport import = module->tableImports.imports[tableIndex];
        wasmCWriteInitImportAssignment(file, tableNamePrefix, tableIndex, pretty);
        wasmOutputChar(file, '(');
        wasmCWriteTableType(file, import.elementType);
        wasmOutputChar(file, '*');
        wasmOutputChar(file, ')');
        wasmCWriteInitImportValue(file, import.module, import.name);
    }
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteInitImports(
    WasmOutput* file,
    const WasmModule* module,
    const char* moduleName,
    const bool pretty
) {
    wasmOutputString(file, "static void ");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "InitImports(");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "Instance* i, wasmImportResolver resolve) {\n");
    if (pretty) {
        wasmOutputString(file, indentation);
    }
    wasmOutputString(file, "if (resolve == NULL) { return; }\n");

    wasmCWriteInitMemoryImports(file, module, pretty);
    wasmCWriteInitTableImports(file, module, pretty);
    wasmCWriteInitGlobalImports(file, module, pretty);

    wasmOutputString(file, "}\n\n");

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteFunctionExport(
    WasmOutput* file,
    const WasmModule* module,
    const char* moduleName,
    const WasmExport export,
    const WasmFunctionType functionType,
    const bool writeBody,
    const bool pretty,
    const bool multipleModules
) {
    const U32 parameterCount = functionType.parameterCount;

    MUST (wasmCWriteReturnType(file, functionType))
    wasmOutputChar(file, ' ');
    wasmCWriteExportName(file, moduleName, export.name);
    wasmCWriteParameters(
        file,
        moduleName,
        functionType,
        true,
        pretty
    );
    if (writeBody) {
        if (pretty) {
            wasmOutputChar(file, ' ');
        }
        wasmOutputString(file, "{\n");
        if (pretty) {
            wasmOutputString(file, indentation);
        }
        if (functionType.resultCount > 0) {
            wasmOutputString(file, "return ");
        }
        wasmCWriteFunctionUse(file, module, moduleName, export.index, false, multipleModules);
        wasmOutputString(file, "(&i->common");
        {
            U32 parameterIndex = 0;
            for (; parameterIndex < parameterCount; parameterIndex++) {
                if (pretty) {
                    wasmOutputString(file, ", ");
                } else {
                    wasmOutputChar(file, ',');
                }
                wasmCWriteLocalName(file, parameterIndex);
            }
        }
        wasmOutputString(file, ");\n}\n\n");
    } else {
        wasmOutputString(file, ";\n\n");
    }
    return true;
}

static
void
wasmCWriteMemoryExport(
    WasmOutput* file,
    const char* moduleName,
    const WasmExport export,
    const bool writeBody,
    const bool pretty
) {
    wasmCWriteMemoryType(file);
    if (pretty) {
        wasmOutputChar(file, ' ');
    }
    wasmCWriteExportName(file, moduleName, export.name);
    wasmOutputString(file, "(");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "Instance* i)");
    if (writeBody) {
        if (pretty) {
            wasmOutputChar(file, ' ');
        }
        wasmOutputString(file, "{\n");
        if (pretty) {
            wasmOutputString(file, indentation);
        }
        wasmOutputString(file, "return ");
        wasmCWriteMemoryUse(file, export.index, NULL, true);
        wasmOutputString(file, ";\n}\n\n");
    } else {
        wasmOutputString(file, ";\n\n");
    }
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteTableExport(
    WasmOutput* file,
    const WasmModule* module,
    const char* moduleName,
    const WasmExport export,
    const bool writeBody,
    const bool pretty
) {
    const WasmValueType elementType = wasmModuleGetTableType(module, export.index);
    wasmCWriteTableType(file, elementType);
    wasmOutputChar(file, '*');
    if (pretty) {
        wasmOutputChar(file, ' ');
    }
    wasmCWriteExportName(file, moduleName, export.name);
    wasmOutputChar(file, '(');
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "Instance* i)");
    if (writeBody) {
        if (pretty) {
            wasmOutputChar(file, ' ');
        }
        wasmOutputString(file, "{\n");
        if (pretty) {
            wasmOutputString(file, indentation);
        }
        wasmOutputString(file, "return ");
        MUST (wasmCWriteTableUse(file, module, export.index, true))
        wasmOutputString(file, ";\n}\n\n");
    } else {
        wasmOutputString(file, ";\n\n");
    }
    return !file->failed;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteExports(
    WasmOutput* file,
    const WasmModule* module,
    const char* moduleName,
    const bool writeBody,
    const bool pretty,
    const bool multipleModules,
    WasmDiagnosticContext* diagnostics
) {
    const size_t functionImportCount = module->functionImports.length;
    const U32 exportCount = module->exports.count;

    U32 exportIndex = 0;
    for (; exportIndex < exportCount; exportIndex++) {
        const WasmExport export = module->exports.exports[exportIndex];
        switch (export.kind) {
            case wasmExportKindFunction: {
                WasmFunctionType functionType = wasmEmptyFunctionType;
                U32 functionTypeIndex = 0;
                if (export.index < functionImportCount) {
                    const WasmFunctionImport import = module->functionImports.imports[export.index];
                    functionTypeIndex = import.functionTypeIndex;
                } else {
                    const WasmFunction function = module->functions.functions[export.index - functionImportCount];
                    functionTypeIndex = function.functionTypeIndex;
                }
                functionType = module->functionTypes.functionTypes[functionTypeIndex];
                MUST (wasmCWriteFunctionExport(file, module, moduleName, export, functionType, writeBody, pretty, multipleModules))
                break;
            }
            case wasmExportKindTable: {
                MUST (wasmCWriteTableExport(file, module, moduleName, export, writeBody, pretty))
                break;
            }
            case wasmExportKindMemory: {
                wasmCWriteMemoryExport(file, moduleName, export, writeBody, pretty);
                break;
            }
            case wasmExportKindGlobal: {
                WasmGlobalType type;
                MUST ((size_t)export.index < module->globalImports.length + module->globals.count)
                type = export.index < module->globalImports.length
                    ? module->globalImports.imports[export.index].globalType
                    : module->globals.globals[export.index - module->globalImports.length].type;
                if (!type.mutable) wasmOutputString(file, "const ");
                wasmOutputString(file, valueTypeNames[type.valueType]);
                wasmOutputString(file, "* ");
                wasmCWriteExportName(file, moduleName, export.name);
                wasmOutputChar(file, '(');
                wasmCWriteModuleName(file, moduleName);
                wasmOutputString(file, "Instance* i)");
                if (writeBody) {
                    wasmOutputString(file, " { return ");
                    MUST (wasmCWriteGlobalUse(file, module, export.index, true))
                    wasmOutputString(file, "; }\n\n");
                } else {
                    wasmOutputString(file, ";\n\n");
                }
                break;
            }
            default: {
                /* TODO: other export kinds */
                wasmDiagnosticReportUnsupportedExport(diagnostics, export.name, export.kind);
            }
        }
    }
    return true;
}

#define DATA_SEGMENT_CHUNK_LENGTH 18

/* Format data bytes and separators in a fixed stack buffer.
 * One output write per chunk replaces writes for individual tokens.
 * Temporary storage stays constant as the data segment grows. */
static
bool
wasmCWriteDataBytes(
    WasmOutput* file,
    const Buffer bytes,
    const bool pretty
) {
    static const char hex[] = "0123456789abcdef";
    char buffer[4096];
    size_t used = 0;
    size_t index;
    const size_t indentLength = strlen(indentation);
    if (bytes.length == 0) {
        /* C89 requires an element even for an empty data segment.
         * The segment's logical length remains zero. */
        wasmOutputChar(file, '0');
        return !file->failed;
    }
    for (index = 0; index < bytes.length; index++) {
        const U8 value = bytes.data[index];
        /* Reserve room for the next byte literal and its separators,
         * including indentation at a line boundary. */
        if (used > sizeof(buffer) - (8 + indentLength)) {
            wasmOutputWrite(file, (const U8*)buffer, used);
            if (file->failed) return false;
            used = 0;
        }
        if (index > 0) {
            buffer[used++] = ',';
            if (pretty) buffer[used++] = ' ';
            if (index % DATA_SEGMENT_CHUNK_LENGTH == 0) {
                buffer[used++] = '\n';
                if (pretty) {
                    memcpy(buffer + used, indentation, indentLength);
                    used += indentLength;
                }
            }
        }
        /* Preserve the existing spelling: decimal below 10, lowercase hex otherwise. */
        if (value < 10) {
            buffer[used++] = (char)('0' + value);
        } else {
            buffer[used++] = '0';
            buffer[used++] = 'x';
            if (value >= 16) buffer[used++] = hex[value >> 4];
            buffer[used++] = hex[value & 15];
        }
    }
    wasmOutputWrite(file, (const U8*)buffer, used);
    return !file->failed;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteDataSegments(
    WasmOutput* file,
    const WasmModule* module,
    const char* moduleName,
    const WasmDataSegmentMode mode,
    const bool pretty,
    WasmDiagnosticContext* diagnostics
) {
    const U32 dataSegmentCount = module->dataSegments.count;

    switch (mode) {
        case wasmDataSegmentModeArrays: {
            U32 dataSegmentIndex = 0;
            for (; dataSegmentIndex < dataSegmentCount; dataSegmentIndex++) {
                const WasmDataSegment dataSegment = module->dataSegments.dataSegments[dataSegmentIndex];
                const size_t byteCount = dataSegment.bytes.length;

                wasmOutputString(file, "const U8 ");
                wasmCWriteDataSegmentName(file, moduleName, dataSegmentIndex);
                if (pretty) {
                    wasmOutputString(file, "[] = {");
                } else {
                    wasmOutputString(file, "[]={");
                }
                if (byteCount > DATA_SEGMENT_CHUNK_LENGTH) {
                    wasmOutputChar(file, '\n');
                    if (pretty) {
                        wasmOutputString(file, indentation);
                    }
                }
                MUST (wasmCWriteDataBytes(file, dataSegment.bytes, pretty))
                if (byteCount > DATA_SEGMENT_CHUNK_LENGTH) {
                    wasmOutputChar(file, '\n');
                }
                wasmOutputString(file, "};\n\n");
            }
            break;
        }
        case wasmDataSegmentModeGNULD:
        case wasmDataSegmentModeSectcreate1:
        case wasmDataSegmentModeSectcreate2: {
            U32 dataSegmentIndex = 0;
            for (; dataSegmentIndex < dataSegmentCount; dataSegmentIndex++) {
                wasmOutputString(file, "const U8* ");
                wasmCWriteDataSegmentName(file, moduleName, dataSegmentIndex);
                wasmOutputString(file, ";\n");
            }
            break;
        }
        default: {
            wasmDiagnosticReportInvalidDataSegmentMode(diagnostics, mode);
            return false;
        }
    }
    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteDataSegmentsFromSection(
    WasmOutput* file,
    const WasmModule* module,
    const char* moduleName,
    const char* filename,
    const WasmDataSegmentMode mode,
    WasmDiagnosticContext* diagnostics
) {
    const U32 dataSegmentCount = module->dataSegments.count;

    U32 dataSegmentIndex = 0;
    WasmOutput segmentsOutput;
    WasmOutput* segmentsFile = &segmentsOutput;
    bool result = false;

    switch (mode) {
        case wasmDataSegmentModeGNULD: {
            wasmOutputString(file, "extern const U8 ");
            wasmCWriteDataName(file, moduleName);
            wasmOutputString(file, "[];\n\n");
            break;
        }
        case wasmDataSegmentModeSectcreate1: {
            wasmOutputString(file, "extern const U8 ");
            wasmCWriteDataName(file, moduleName);
            wasmOutputString(file, "[] __asm(\"section$start$__DATA$");
            wasmCWriteModuleName(file, moduleName);
            wasmOutputString(file, "\");\n\n");
            break;
        }
        case wasmDataSegmentModeSectcreate2: {
            /*
             * On Rhapsody, mach-o/getsect.h was added.
             * On OPENSTEP, libc.h is needed.
             */
            wasmOutputString(file, "#include <mach/mach.h>\n"
                "#ifdef __MACH30__\n"
                "#include <mach-o/getsect.h>\n"
                "#define SECT_DATA_SIZE_TYPE unsigned long\n"
                "#else\n"
                "#include <libc.h>\n"
                "#define SECT_DATA_SIZE_TYPE int\n"
                "#endif\n"
                "#if defined(__DYNAMIC__) && defined(__ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__)\n"
                "#if __ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__ >= 1050\n"
                "#include <mach-o/dyld.h>\n"
                "#endif\n"
                "#endif\n");
            break;
        }
        default: {
            wasmDiagnosticReportInvalidDataSegmentMode(diagnostics, mode);
            return false;
        }
    }

    if (file->failed) {
        return false;
    }

    diagnostics->location.outputName = filename;
    diagnostics->location.hasFunctionIndex = false;
    if (!wasmOutputOpen(segmentsFile, file->provider, filename, wasmOutputData, diagnostics)) {
        return false;
    }

    for (; dataSegmentIndex < dataSegmentCount; dataSegmentIndex++) {
        const WasmDataSegment dataSegment = module->dataSegments.dataSegments[dataSegmentIndex];
        const size_t length = dataSegment.bytes.length;
        wasmOutputWrite(segmentsFile, dataSegment.bytes.data, length);
        if (segmentsFile->failed) {
            goto cleanup;
        }
    }

    result = true;

cleanup:
    diagnostics->location.hasFunctionIndex = false;
    diagnostics->location.outputName = filename;
    if (!result) {
        wasmOutputAbort(segmentsFile);
        return false;
    }
    return wasmOutputClose(segmentsFile);

}

static
void
wasmCWriteMemoryImports(
    WasmOutput* file,
    const WasmModule* module,
    const bool pretty
) {
    const size_t memoryImportCount = module->memoryImports.length;

    U32 memoryIndex = 0;
    for (; memoryIndex < memoryImportCount; memoryIndex++) {
        if (pretty) {
            wasmOutputString(file, indentation);
        }
        wasmCWriteMemoryType(file);
        if (pretty) {
            wasmOutputChar(file, ' ');
        }
        wasmCWriteMemoryName(file, memoryIndex);
        wasmOutputString(file, ";\n");
    }
}

static
void
wasmCWriteMemories(
    WasmOutput* file,
    const WasmModule* module,
    const bool pretty
) {
    const size_t memoryImportCount = module->memoryImports.length;
    const U32 memoryCount = module->memories.count;

    U32 memoryIndex = 0;
    for (; memoryIndex < memoryCount; memoryIndex++) {
        U32 moduleMemoryIndex = assertSizeU32(memoryImportCount) + memoryIndex;
        if (pretty) {
            wasmOutputString(file, indentation);
        }
        wasmOutputString(file, "wasmMemory* ");
        wasmCWriteMemoryName(file, moduleMemoryIndex);
        wasmOutputString(file, ";\n");
    }
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteInitMemories(
    WasmOutput* file,
    const WasmModule* module,
    const char* moduleName,
    const bool pretty
) {
    const size_t memoryImportCount = module->memoryImports.length;
    const U32 memoryCount = module->memories.count;
    if (memoryCount > 0) {
        wasmOutputString(file, "static void ");
        wasmCWriteModuleName(file, moduleName);
        wasmOutputString(file, "InitMemories(");
        wasmCWriteModuleName(file, moduleName);
        wasmOutputString(file, "Instance* i, ");
        wasmCWriteModuleName(file, moduleName);
        wasmOutputString(file, "Instance* parent) {\n");

        {
            U32 memoryIndex = 0;
            for (; memoryIndex < memoryCount; memoryIndex++) {
                const WasmMemory memory = module->memories.memories[memoryIndex];
                U32 moduleMemoryIndex = assertSizeU32(memoryImportCount) + memoryIndex;

                if (memory.shared) {
                    if (pretty) {
                        wasmOutputString(file, indentation);
                    }
                    wasmOutputString(file, "if (parent == NULL) {\n");
                    {
                        if (pretty) {
                            wasmOutputString(file, indentation);
                            wasmOutputString(file, indentation);
                        }
                        wasmCWriteMemoryUse(file, moduleMemoryIndex, NULL, true);
                        wasmOutputString(file, "= WASM_MEMORY_ALLOCATE_SHARED(");
                        wasmOutputU32(file, memory.min);
                        wasmOutputString(file, ", ");
                        wasmOutputU32(file, memory.max);
                        wasmOutputString(file, ");\n");
                    }
                    if (pretty) {
                        wasmOutputString(file, indentation);
                    }
                    wasmOutputString(file, "} else {\n");
                    {
                        if (pretty) {
                            wasmOutputString(file, indentation);
                            wasmOutputString(file, indentation);
                        }
                        wasmCWriteMemoryUse(file, moduleMemoryIndex, NULL, true);
                        wasmOutputString(file, " = ");
                        wasmCWriteMemoryUse(file, moduleMemoryIndex, "parent", true);
                        wasmOutputString(file, ";\n");
                    }
                    if (pretty) {
                        wasmOutputString(file, indentation);
                    }
                    wasmOutputString(file, "}\n");
                } else {
                    if (pretty) {
                        wasmOutputString(file, indentation);
                    }
                    wasmCWriteMemoryUse(file, moduleMemoryIndex, NULL, true);
                    wasmOutputString(file, " = wasmMemoryAllocate(");
                    wasmOutputU32(file, memory.min);
                    wasmOutputString(file, ", ");
                    wasmOutputU32(file, memory.max);
                    wasmOutputString(file, ", false);\n");
                }
            }
        }

        wasmOutputString(file, "}\n\n");
    }
    return !file->failed;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteInitDataSegments(
    WasmOutput* file,
    const WasmModule* module,
    const char* moduleName,
    const WasmDataSegmentMode dataSegmentMode,
    const bool pretty,
    const bool multipleModules,
    WasmDiagnosticContext* diagnostics
) {
    const U32 dataSegmentCount = module->dataSegments.count;
    if (dataSegmentCount > 0) {
        wasmOutputString(file, "static void ");
        wasmCWriteModuleName(file, moduleName);
        wasmOutputString(file, "InitDataSegments(");
        wasmCWriteModuleName(file, moduleName);
        wasmOutputString(file, "Instance* i) {\n");

        if (dataSegmentMode == wasmDataSegmentModeSectcreate2) {
            if (pretty) {
                wasmOutputString(file, indentation);
            }
            wasmOutputString(file, "SECT_DATA_SIZE_TYPE len = 0;\n");
            if (pretty) {
                wasmOutputString(file, indentation);
            }
            wasmOutputString(file, "const U8* ");
            wasmCWriteDataName(file, moduleName);
            wasmOutputString(file, " = (const U8*)getsectdata(\"__DATA\", \"");
            wasmCWriteModuleName(file, moduleName);
            wasmOutputString(file, "\", &len);\n");
            /* getsectdata returns the executable's unslid address.
             * Only modern dynamic macOS targets need the dyld correction;
             * legacy targets retain their existing lookup.
             */
            wasmOutputString(file,
                "#if defined(__DYNAMIC__) && defined(__ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__)\n"
                "#if __ENVIRONMENT_MAC_OS_X_VERSION_MIN_REQUIRED__ >= 1050\n");
            if (pretty) {
                wasmOutputString(file, indentation);
            }
            wasmCWriteDataName(file, moduleName);
            wasmOutputString(file, " = (const U8*)((unsigned long)");
            wasmCWriteDataName(file, moduleName);
            wasmOutputString(file, " + (unsigned long)_dyld_get_image_vmaddr_slide(0));\n"
                "#endif\n"
                "#endif\n");
        }

        {
            U32 dataSegmentIndex = 0;
            U64 byteOffset = 0;
            for (; dataSegmentIndex < dataSegmentCount; dataSegmentIndex++) {
                const WasmDataSegment dataSegment = module->dataSegments.dataSegments[dataSegmentIndex];
                const size_t dataSegmentLength = dataSegment.bytes.length;
                const Buffer code = dataSegment.offset;

                wasmOutputString(file, "#if W2C2_RUNTIME_CHECKS\n");
                wasmOutputString(file, "i->dataSegmentSizes[");
                wasmOutputU32(file, dataSegmentIndex);
                wasmOutputString(file, "]=");
                wasmOutputU64(file, dataSegment.passive ? dataSegmentLength : 0);
                wasmOutputString(file, ";\n#endif\n");

                switch (dataSegmentMode) {
                    case wasmDataSegmentModeGNULD:
                    case wasmDataSegmentModeSectcreate1:
                    case wasmDataSegmentModeSectcreate2: {
                        /* Initialize the data segment variable */
                        if (pretty) {
                            wasmOutputString(file, indentation);
                        }
                        wasmCWriteDataSegmentName(file, moduleName, dataSegmentIndex);
                        wasmOutputString(file, pretty ? " = " : "=");
                        wasmCWriteDataName(file, moduleName);
                        wasmOutputString(file, pretty ? " + " : "+");
                        wasmOutputU64(file, byteOffset);
                        wasmOutputString(file, ";\n");
                        break;
                    }
                    case wasmDataSegmentModeArrays:
                        /* The data segment variable is already initialized */
                        break;
                }
                if (!dataSegment.passive) {
                    /* Load active segments */
                    if (code.data != NULL) {
                        MUST (wasmCWriteConstantExprBegin(file, module, moduleName, code,
                            pretty, multipleModules, diagnostics))
                        if (pretty) {
                            wasmOutputString(file, indentation);
                        }
                        wasmOutputString(file, "LOAD_DATA(");
                        wasmCWriteMemoryUse(
                            file,
                            dataSegment.memoryIndex,
                            NULL,
                            false
                        );
                        wasmOutputString(file, ", ");
                        MUST (wasmCWriteStackName(file, 0, wasmValueTypeI32))
                        wasmOutputString(file, ", ");
                        wasmCWriteDataSegmentName(file, moduleName, dataSegmentIndex);
                        wasmOutputString(file, ", ");
                        wasmOutputU64(file, (unsigned long) dataSegmentLength);
                        wasmOutputString(file, ");\n}\n");
                    }
                }

                byteOffset += dataSegment.bytes.length;
            }
        }

        wasmOutputString(file, "}\n\n");
    }
    return !file->failed;
}

static
void
wasmCWriteFreeMemories(
    WasmOutput* file,
    const WasmModule* module,
    const bool pretty,
    const bool freeShared
) {
    const size_t memoryImportCount = module->memoryImports.length;
    const U32 memoryCount = module->memories.count;
    U32 memoryIndex = 0;
    for (; memoryIndex < memoryCount; memoryIndex++) {
        const WasmMemory memory = module->memories.memories[memoryIndex];
        U32 moduleMemoryIndex = assertSizeU32(memoryImportCount) + memoryIndex;
        if (!freeShared && memory.shared) {
            continue;
        }
        if (pretty) {
            wasmOutputString(file, indentation);
        }
        wasmOutputString(file, "wasmMemoryFree(");
        wasmCWriteMemoryUse(file, moduleMemoryIndex, NULL, true);
        wasmOutputString(file, ");\n");
        if (pretty) {
            wasmOutputString(file, indentation);
        }
        wasmCWriteMemoryUse(file, moduleMemoryIndex, NULL, true);
        if (pretty) {
            wasmOutputString(file, " = NULL;\n");
        } else {
            wasmOutputString(file, "=NULL;\n");
        }
    }
}

static
void
wasmCWriteTableImports(
    WasmOutput* file,
    const WasmModule* module,
    const bool pretty
) {
    const size_t tableImportCount = module->tableImports.length;

    U32 tableIndex = 0;
    for (; tableIndex < tableImportCount; tableIndex++) {
        const WasmValueType elementType = module->tableImports.imports[tableIndex].elementType;
        if (pretty) {
            wasmOutputString(file, indentation);
        }
        wasmCWriteTableType(file, elementType);
        wasmOutputChar(file, '*');
        if (pretty) {
            wasmOutputChar(file, ' ');
        }
        wasmCWriteTableName(file, tableIndex);
        wasmOutputString(file, ";\n");
    }
}

static
void
wasmCWriteTables(
    WasmOutput* file,
    const WasmModule* module,
    const bool pretty
) {
    const size_t tableImportCount = module->tableImports.length;
    const U32 tableCount = module->tables.count;

    U32 tableIndex = 0;
    for (; tableIndex < tableCount; tableIndex++) {
        const WasmValueType elementType = module->tables.tables[tableIndex].elementType;
        if (pretty) {
            wasmOutputString(file, indentation);
        }
        wasmCWriteTableType(file, elementType);
        wasmOutputChar(file, ' ');
        wasmCWriteTableName(file, assertSizeU32(tableImportCount) + tableIndex);
        wasmOutputString(file, ";\n");
    }
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteInitTables(
    WasmOutput* file,
    const WasmModule* module,
    const char* moduleName,
    const bool pretty,
    const bool multipleModules,
    WasmDiagnosticContext* diagnostics
) {
    const U32 elementSegmentCount = module->elementSegments.count;
    U32 index;
    if (module->tables.count == 0 && elementSegmentCount == 0) {
        return true;
    }
    wasmOutputString(file, "static void ");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "InitTables(");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "Instance* i) {\n");
    for (index = 0; index < module->tables.count; index++) {
        const WasmTable table = module->tables.tables[index];
        if (pretty) {
            wasmOutputString(file, indentation);
        }
        wasmCWriteTableType(file, table.elementType);
        wasmOutputString(file, "Allocate(");
        MUST (wasmCWriteTableUse(file, module, assertSizeU32(module->tableImports.length) + index, true))
        wasmOutputString(file, ", ");
        wasmOutputU32(file, table.min);
        wasmOutputChar(file, 'U');
        wasmOutputString(file, ", ");
        wasmOutputU32(file, table.max);
        wasmOutputChar(file, 'U');
        wasmOutputString(file, ");\n");
    }
    for (index = 0; index < elementSegmentCount; index++) {
        const WasmElementSegment segment = module->elementSegments.elementSegments[index];
        U32 elementIndex;
        wasmOutputString(file, "#if W2C2_RUNTIME_CHECKS\n");
        if (pretty) {
            wasmOutputString(file, indentation);
        }
        wasmOutputString(file, "i->elementSegmentSizes[");
        wasmOutputU32(file, index);
        wasmOutputString(file, pretty ? "] = " : "]=");
        wasmOutputU32(file, segment.mode == wasmElementSegmentPassive ? segment.elementCount : 0);
        wasmOutputString(file, ";\n#endif\n");
        if (segment.mode == wasmElementSegmentDeclarative) {
            continue;
        }
        if (segment.mode == wasmElementSegmentActive) {
            if (segment.elementCount == 0) wasmOutputString(file, "#if W2C2_RUNTIME_CHECKS\n");
            MUST (wasmCWriteConstantExprBegin(file, module, moduleName, segment.offset,
                pretty, multipleModules, diagnostics))
            if (pretty) {
                wasmOutputString(file, indentation);
            }
            wasmCWriteTableType(file, segment.elementType);
            wasmOutputString(file, "CheckRange(");
            MUST (wasmCWriteTableUse(file, module, segment.tableIndex, true))
            wasmOutputChar(file, ',');
            MUST (wasmCWriteStackName(file, 0, wasmValueTypeI32))
            wasmOutputChar(file, ',');
            wasmOutputU32(file, segment.elementCount);
            wasmOutputString(file, ");\n");
        }
        for (elementIndex = 0; elementIndex < segment.elementCount; elementIndex++) {
            const WasmElementInitializer element = segment.elements[elementIndex];
            if (pretty) {
                wasmOutputString(file, indentation);
            }
            if (segment.mode == wasmElementSegmentActive) {
                wasmCWriteTableType(file, segment.elementType);
                wasmOutputString(file, "SetRef(");
                MUST (wasmCWriteTableUse(file, module, segment.tableIndex, true))
                wasmOutputString(file, pretty ? ", " : ",");
                MUST (wasmCWriteStackName(file, 0, wasmValueTypeI32))
                wasmOutputString(file, pretty ? " + " : "+");
                wasmOutputU32(file, elementIndex);
                wasmOutputChar(file, ',');
            } else {
                wasmOutputString(file, "i->");
                wasmCWriteElementSegmentName(file, index);
                wasmOutputChar(file, '[');
                wasmOutputU32(file, elementIndex);
                wasmOutputString(file, pretty ? "] = " : "]=");
            }
            MUST (wasmCWriteReference(file, module, moduleName, element.opcode, element.immediate, multipleModules))
            wasmOutputString(file, segment.mode == wasmElementSegmentActive ? ");\n" : ";\n");
        }
        if (segment.mode == wasmElementSegmentActive) {
            wasmOutputString(file, "}\n");
            if (segment.elementCount == 0) wasmOutputString(file, "#endif\n");
        }
    }
    wasmOutputString(file, "}\n\n");
    return !file->failed;
}

static
void
wasmCWriteFreeTables(
    WasmOutput* file,
    const WasmModule* module,
    const bool pretty
) {
    const size_t tableImportCount = module->tableImports.length;
    const U32 tableCount = module->tables.count;
    U32 tableIndex = 0;
    for (; tableIndex < tableCount; tableIndex++) {
        const WasmValueType elementType = module->tables.tables[tableIndex].elementType;
        if (pretty) {
            wasmOutputString(file, indentation);
        }
        wasmCWriteTableType(file, elementType);
        wasmOutputString(file, "Free(");
        wasmCWriteTableUse(file, module, assertSizeU32(tableImportCount) + tableIndex, true);
        wasmOutputString(file, ");\n");
    }
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteFunctionImports(
    WasmOutput* file,
    const WasmModule* module,
    const char* moduleName,
    const bool pretty,
    const bool multipleModules
) {
    const size_t functionImportCount = module->functionImports.length;
    U32 functionIndex = 0;
    for (; functionIndex < functionImportCount; functionIndex++) {
        const WasmFunctionImport import = module->functionImports.imports[functionIndex];
        if (pretty) {
            wasmOutputString(file, indentation);
        }
        MUST (wasmCWriteFunctionImport(file, module, moduleName, import, pretty, multipleModules))
        wasmOutputString(file, ";\n\n");
    }
    return true;
}

static bool
wasmCModuleUsesSIMDTypes(const WasmModule* module) {
    size_t index;
    for (index = 0; index < module->functionTypes.count; index++) {
        const WasmFunctionType type = module->functionTypes.functionTypes[index];
        U32 item;
        for (item = 0; item < type.parameterCount; item++)
            if (type.parameterTypes[item] == wasmValueTypeV128) return true;
        for (item = 0; item < type.resultCount; item++)
            if (type.resultTypes[item] == wasmValueTypeV128) return true;
    }
    for (index = 0; index < module->globals.count; index++)
        if (module->globals.globals[index].type.valueType == wasmValueTypeV128) return true;
    for (index = 0; index < module->globalImports.length; index++)
        if (module->globalImports.imports[index].globalType.valueType == wasmValueTypeV128) return true;
    return false;
}

static
W2C2_INLINE
void
wasmCWriteBaseInclude(
    WasmOutput* file
) {
    wasmOutputString(file, "#include \"w2c2_base.h\"\n\n");
}

static
W2C2_INLINE
void
wasmCWriteIncludes(
    WasmOutput* file,
    const char* headerName
) {
    wasmCWriteBaseInclude(file);
    wasmOutputString(file, "#include \"");
    wasmOutputString(file, headerName);
    wasmOutputString(file, "\"\n\n");
}

static
W2C2_INLINE
void
wasmCWriteFPContractPragma(
    WasmOutput* file
) {
    wasmOutputString(
        file,
        "#if defined(__clang__)\n"
        "#pragma STDC FP_CONTRACT OFF\n"
        "#elif defined(__GNUC__) && !defined(__INTEL_COMPILER) && !defined(__TINYC__) && (__GNUC__ * 100 + __GNUC_MINOR__ >= 406)\n"
        "#pragma GCC optimize(\"fp-contract=off\")\n"
        "#elif defined(_MSC_VER) && _MSC_VER >= 1900\n"
        "#pragma fp_contract(off)\n"
        "#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 199901L\n"
        "#pragma STDC FP_CONTRACT OFF\n"
        "#endif\n\n"
    );
}

static
void
wasmCWriteModuleInstanceDeclaration(
    WasmOutput* file,
    const WasmModule* module,
    const char* moduleName,
    const bool pretty
) {
    wasmOutputString(file, "typedef struct ");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "Instance {\n");

    if (pretty) {
        wasmOutputString(file, indentation);
    }
    wasmOutputString(file, "wasmModuleInstance common;\n");

    wasmCWriteMemoryImports(file, module, pretty);
    wasmCWriteTableImports(file, module, pretty);
    wasmCWriteGlobalImports(file, module, pretty);

    wasmCWriteMemories(file, module, pretty);
    wasmCWriteTables(file, module, pretty);
    wasmCWriteGlobals(file, module, pretty);
    if (module->elementSegments.count != 0) {
        U32 index;
        wasmOutputString(file, "#if W2C2_RUNTIME_CHECKS\nU32 elementSegmentSizes[");
        wasmOutputU32(file, module->elementSegments.count);
        wasmOutputString(file, "];\n#endif\n");
        for (index = 0; index < module->elementSegments.count; index++) {
            const WasmElementSegment segment = module->elementSegments.elementSegments[index];
            if (segment.mode == wasmElementSegmentPassive && segment.elementCount != 0) {
                if (pretty) {
                    wasmOutputString(file, indentation);
                }
                wasmOutputString(file, valueTypeNames[segment.elementType]);
                wasmOutputChar(file, ' ');
                wasmCWriteElementSegmentName(file, index);
                wasmOutputChar(file, '[');
                wasmOutputU32(file, segment.elementCount);
                wasmOutputString(file, "];\n");
            }
        }
    }

    if (module->dataSegments.count != 0) {
        wasmOutputString(file, "#if W2C2_RUNTIME_CHECKS\nU32 dataSegmentSizes[");
        wasmOutputU32(file, module->dataSegments.count);
        wasmOutputString(file, "];\n#endif\n");
    }

    wasmOutputString(file, "} ");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "Instance;\n\n");
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteModuleDeclarations(
    WasmOutput* file,
    const WasmModule* module,
    const char* moduleName,
    const bool pretty,
    const bool debug,
    const bool multipleModules,
    WasmDiagnosticContext* diagnostics
) {
    wasmCWriteModuleInstanceDeclaration(file, module, moduleName, pretty);
    MUST (wasmCWriteFunctionImports(file, module, moduleName, pretty, multipleModules))
    MUST (wasmCWriteFunctionDeclarations(file, module, moduleName, pretty, debug, multipleModules))
    MUST (wasmCWriteExports(file, module, moduleName, false, pretty, multipleModules, diagnostics))
    return true;
}

static
void
wasmCWriteFreeChildFunction(
    WasmOutput* file,
    const WasmModule* module,
    const char* moduleName,
    const bool pretty
) {
    wasmOutputString(file, "static void ");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "FreeChild(wasmModuleInstance* child) {\n");

    if (pretty) {
        wasmOutputString(file, indentation);
    }
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "Instance* i = (");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "Instance*)child;\n");

    wasmCWriteFreeMemories(file, module, pretty, false);
    wasmCWriteFreeTables(file, module, pretty);

    if (pretty) {
        wasmOutputString(file, indentation);
    }
    wasmOutputString(file, "free(i);\n");
    wasmOutputString(file, "}\n\n");
}

/* TODO: verify */
static
void
wasmCWriteNewChildFunction(
    WasmOutput* file,
    const WasmModule* module,
    const char* moduleName,
    const bool pretty,
    const bool multipleModules
) {
    wasmOutputString(file, "static wasmModuleInstance* ");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "NewChild(wasmModuleInstance* instance) {\n");

    /* TODO: clean up */
    if (pretty) {
        wasmOutputString(file, indentation);
    }
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "Instance* self = (");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "Instance*)instance;\n");

    if (pretty) {
        wasmOutputString(file, indentation);
    }
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "Instance* child = (");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "Instance*)calloc(1, sizeof(");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "Instance));\n");

    if (pretty) {
        wasmOutputString(file, indentation);
    }
    wasmOutputString(file, "child->common.funcExports = self->common.funcExports;\n");

    if (pretty) {
        wasmOutputString(file, indentation);
    }
    wasmOutputString(file, "child->common.resolveImports = self->common.resolveImports;\n");

    if (pretty) {
        wasmOutputString(file, indentation);
    }
    wasmOutputString(file, "child->common.newChild = self->common.newChild;\n");

    if (pretty) {
        wasmOutputString(file, indentation);
    }
    wasmOutputString(file, "child->common.freeChild = self->common.freeChild;\n");

    if (pretty) {
        wasmOutputString(file, indentation);
    }
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "InitImports(child, self->common.resolveImports);\n");

    if (module->globals.count > 0) {
        if (pretty) {
            wasmOutputString(file, indentation);
        }
        wasmCWriteModuleName(file, moduleName);
        wasmOutputString(file, "InitGlobals(child);\n");
    }

    if (module->memories.count > 0) {
        if (pretty) {
            wasmOutputString(file, indentation);
        }
        wasmCWriteModuleName(file, moduleName);
        wasmOutputString(file, "InitMemories(child, self);\n");
    }

    if (module->dataSegments.count > 0) {
        if (pretty) {
            wasmOutputString(file, indentation);
        }
        wasmCWriteModuleName(file, moduleName);
        wasmOutputString(file, "InitDataSegments(child);\n");
    }

    if (module->tables.count > 0
        || module->elementSegments.count > 0
            ) {
        if (pretty) {
            wasmOutputString(file, indentation);
        }
        wasmCWriteModuleName(file, moduleName);
        wasmOutputString(file, "InitTables(child);\n");
    }

    if (module->hasStartFunction) {
        if (pretty) {
            wasmOutputString(file, indentation);
        }
        wasmCWriteFunctionUse(file, module, moduleName, module->startFunctionIndex, false, multipleModules);
        wasmOutputString(file, "(&child->common);\n");
    }

    if (pretty) {
        wasmOutputString(file, indentation);
    }
    wasmOutputString(file, "return &child->common;\n");

    wasmOutputString(file, "}\n\n");
}


static
void
wasmCWriteInstantiateFunction(
    WasmOutput* file,
    const WasmModule* module,
    const char* moduleName,
    const bool pretty,
    const bool multipleModules
) {
    wasmOutputString(file, "void ");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "Instantiate(");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "Instance* i, wasmImportResolver resolveImports) {\n");

    if (pretty) {
        wasmOutputString(file, indentation);
    }
    wasmOutputString(file, "i->common.funcExports = ");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "FuncExports;\n");

    if (pretty) {
        wasmOutputString(file, indentation);
    }
    wasmOutputString(file, "i->common.resolveImports = resolveImports;\n");

    if (pretty) {
        wasmOutputString(file, indentation);
    }
    wasmOutputString(file, "i->common.newChild = ");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "NewChild;\n");

    if (pretty) {
        wasmOutputString(file, indentation);
    }
    wasmOutputString(file, "i->common.freeChild = ");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "FreeChild;\n");

    if (pretty) {
        wasmOutputString(file, indentation);
    }
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "InitImports(i, resolveImports);\n");

    if (module->globals.count > 0) {
        if (pretty) {
            wasmOutputString(file, indentation);
        }
        wasmCWriteModuleName(file, moduleName);
        wasmOutputString(file, "InitGlobals(i);\n");
    }

    if (module->memories.count > 0) {
        if (pretty) {
            wasmOutputString(file, indentation);
        }
        wasmCWriteModuleName(file, moduleName);
        wasmOutputString(file, "InitMemories(i, NULL);\n");
    }

    if (module->dataSegments.count > 0) {
        if (pretty) {
            wasmOutputString(file, indentation);
        }
        wasmCWriteModuleName(file, moduleName);
        wasmOutputString(file, "InitDataSegments(i);\n");
    }

    if (module->tables.count > 0
        || module->elementSegments.count > 0
    ) {
        if (pretty) {
            wasmOutputString(file, indentation);
        }
        wasmCWriteModuleName(file, moduleName);
        wasmOutputString(file, "InitTables(i);\n");
    }

    if (module->hasStartFunction) {
        if (pretty) {
            wasmOutputString(file, indentation);
        }
        wasmCWriteFunctionUse(file, module, moduleName, module->startFunctionIndex, false, multipleModules);
        wasmOutputString(file, "(&i->common);\n");
    }

    wasmOutputString(file, "}\n\n");
}

static
void
wasmCWriteFreeFunction(
    WasmOutput* file,
    const WasmModule* module,
    const char* moduleName,
    const bool pretty
) {
    wasmOutputString(file, "void ");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "FreeInstance(");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "Instance* i) {\n");

    wasmCWriteFreeMemories(file, module, pretty, true);
    wasmCWriteFreeTables(file, module, pretty);

    wasmOutputString(file, "}\n\n");
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteModuleHeader(
    const WasmModule* module,
    const char* moduleName,
    const char* filename,
    const WasmDataSegmentMode dataSegmentMode,
    const bool pretty,
    const bool debug,
    const bool multipleModules,
    WasmOutputProvider provider,
    WasmDiagnosticContext* diagnostics
) {
    /* Create file */
    WasmOutput output;
    WasmOutput* file = &output;
    bool result = false;

    diagnostics->location.outputName = filename;
    diagnostics->location.hasFunctionIndex = false;
    if (!wasmOutputOpen(file, provider, filename, wasmOutputHeader, diagnostics)) {
        return false;
    }

    wasmOutputString(file, "#ifndef ");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "Header\n");
    wasmOutputString(file, "#define ");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "Header\n\n");

    /* SIMDe includes C++ standard-library templates; include it before the
     * generated declarations' C language linkage block. */
    if (wasmCModuleUsesSIMDTypes(module)) wasmOutputString(file, "#include \"w2c2_simd.h\"\n\n");
    wasmOutputString(file, "#ifdef __cplusplus\nextern \"C\" {\n#endif\n\n");

    wasmCWriteBaseInclude(file);
    wasmCWriteResultTypes(file, module, pretty);
    wasmCWriteFunctionTypes(file, module, moduleName, true, pretty);
    {
        U32 dataSegmentIndex = 0;
        for (; dataSegmentIndex < module->dataSegments.count; dataSegmentIndex++) {
            wasmOutputString(file, "extern const U8");
            wasmOutputString(file, dataSegmentMode == wasmDataSegmentModeArrays ? " " : "* ");
            wasmCWriteDataSegmentName(file, moduleName, dataSegmentIndex);
            wasmOutputString(file, dataSegmentMode == wasmDataSegmentModeArrays ? "[];\n" : ";\n");
        }
        if (module->dataSegments.count > 0) {
            wasmOutputChar(file, '\n');
        }
    }
    MUST_OR_GOTO (cleanup, wasmCWriteModuleDeclarations(file, module, moduleName, pretty, debug, multipleModules, diagnostics))
    wasmOutputString(file, "void ");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "Instantiate(");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "Instance* instance, wasmImportResolver resolve);\n\n");
    wasmOutputString(file, "void ");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "FreeInstance(");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "Instance* instance);\n\n");

    wasmOutputString(file, "#ifdef __cplusplus\n}\n#endif\n\n");

    wasmOutputString(file, "#endif /* ");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "Header */\n\n");

    result = true;

cleanup:
    diagnostics->location.hasFunctionIndex = false;
    diagnostics->location.outputName = filename;
    if (!result) {
        wasmOutputAbort(file);
        return false;
    }
    return wasmOutputClose(file);
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteModuleFunctionExportsArray(
    WasmOutput* file,
    const WasmModule* module,
    const char* moduleName,
    const bool multipleModules
) {
    U32 functionExportCount = 0;

    {
        U32 exportIndex = 0;
        for (; exportIndex < module->exports.count; exportIndex++) {
            const WasmExport export = module->exports.exports[exportIndex];
            if (export.kind == wasmExportKindFunction) {
                functionExportCount += 1;
            }
        }
    }

    wasmOutputString(file, "wasmFuncExport ");
    wasmCWriteModuleName(file, moduleName);
    wasmOutputString(file, "FuncExports[");
    wasmOutputU32(file, functionExportCount + 1);
    wasmOutputString(file, "] = {\n");

    {
        U32 exportIndex = 0;
        for (; exportIndex < module->exports.count; exportIndex++) {
            const WasmExport export = module->exports.exports[exportIndex];
            if (export.kind != wasmExportKindFunction) {
                continue;
            }

            wasmOutputString(file, "{(wasmFunc)");
            wasmCWriteFunctionUse(
                file,
                module,
                moduleName,
                export.index,
                false,
                multipleModules
            );
            wasmOutputString(file, ",{\"");
            wasmCWriteStringContents(file, export.name.data, export.name.length);
            wasmOutputString(file, "\",");
            wasmOutputU64(file, export.name.length);
            wasmOutputString(file, "}},\n");
        }
    }

    wasmOutputString(file, "{NULL,{NULL,0}}\n};\n\n");

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteInits(
    const WasmModule* module,
    const char* moduleName,
    WasmOutput* file,
    const WasmDataSegmentMode dataSegmentMode,
    const bool pretty,
    const bool multipleModules,
    WasmDiagnosticContext* diagnostics
) {
    wasmCWriteFunctionTypes(file, module, moduleName, false, pretty);
    MUST (wasmCWriteModuleFunctionExportsArray(file, module, moduleName, multipleModules))

    MUST (wasmCWriteInitMemories(file, module, moduleName, pretty))
    MUST (wasmCWriteInitDataSegments(file, module, moduleName, dataSegmentMode, pretty, multipleModules, diagnostics))
    MUST (wasmCWriteInitTables(file, module, moduleName, pretty, multipleModules, diagnostics))
    MUST (wasmCWriteInitGlobals(file, module, moduleName, pretty, multipleModules, diagnostics))
    MUST (wasmCWriteInitImports(file, module, moduleName, pretty))

    MUST (wasmCWriteExports(file, module, moduleName, true, pretty, multipleModules, diagnostics))

    wasmCWriteFreeChildFunction(file, module, moduleName, pretty);
    wasmCWriteNewChildFunction(file, module, moduleName, pretty, multipleModules);
    wasmCWriteInstantiateFunction(file, module, moduleName, pretty, multipleModules);
    wasmCWriteFreeFunction(file, module, moduleName, pretty);

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteImplementationFile(
    OutputBuffer* functionBuffer,
    const WasmModule* module,
    const char* moduleName,
    const WasmCOutputNames* names,
    const char filePrefix,
    const U32 fileIndex,
    const U32 functionsPerFile,
    const U32 startFunctionIDIndex,
    const WasmFunctionIDs functionIDs,
    const bool pretty,
    const bool debug,
    const bool multipleModules,
    WasmOutputProvider provider,
    WasmDiagnosticContext* diagnostics
) {
    WasmOutput output;
    WasmOutput* file = &output;
    char* filename;
    const U32 functionCount = (U32)functionIDs.length;
    bool result = false;

    U32 endFunctionIDIndex = startFunctionIDIndex + (U32)functionsPerFile;
    if (endFunctionIDIndex > functionCount) {
        endFunctionIDIndex = functionCount;
    }

    /* Do not create empty files */
    if (startFunctionIDIndex > endFunctionIDIndex) {
        return true;
    }

    filename = wasmCImplementationFileName(names->prefix, filePrefix, fileIndex);
    if (filename == NULL) {
        wasmDiagnosticReportAllocationFailed(diagnostics);
        return false;
    }
    diagnostics->location.outputName = filename;
    diagnostics->location.hasFunctionIndex = false;
    if (!wasmOutputOpen(file, provider, filename, wasmOutputC, diagnostics)) {
        goto finish;
    }

    wasmCWriteIncludes(file, names->header);
    wasmCWriteFPContractPragma(file);

    MUST_OR_GOTO (cleanup, wasmCWriteFunctionImplementations(
        file,
        functionBuffer,
        module,
        moduleName,
        startFunctionIDIndex,
        endFunctionIDIndex,
        functionIDs,
        pretty,
        debug,
        multipleModules,
        diagnostics
    ))

    result = true;

cleanup:
    diagnostics->location.hasFunctionIndex = false;
    diagnostics->location.outputName = filename;
    if (!result) {
        wasmOutputAbort(file);
    } else {
        result = wasmOutputClose(file);
    }
finish:
    diagnostics->location.outputName = NULL;
    free(filename);
    return result;
}

#if HAS_PTHREAD

static
void
wasmCThreadCheck(const int error, const char* call) {
    if (error != 0) {
        fprintf(stderr, "w2c2: %s failed: %s\n", call, strerror(error));
        /*
         * Failed synchronization leaves worker ownership unknown.
         * Returning could free storage still in use by another thread.
         */
        abort();
    }
}

#define WASM_C_THREAD_CHECK(call) wasmCThreadCheck((call), #call)

typedef struct WasmCImplementationWriterTask {
    char filePrefix;
    U32 fileIndex;
    U32 functionsPerFile;
    const WasmModule* module;
    const char* moduleName;
    const WasmCOutputNames* names;
    U32 startFunctionIDIndex;
    WasmFunctionIDs functionIDs;
    bool pretty;
    bool debug;
    bool multipleModules;
} WasmCImplementationWriterTask;

typedef struct WasmCImplementationConcurrentWriter {
    WasmDiagnostics diagnostics;
    WasmOutputProvider output;
    pthread_mutex_t mutex;
    pthread_cond_t consume;
    pthread_cond_t produce;
    WasmCImplementationWriterTask* task;
    bool done;
    bool failed;
} WasmCImplementationConcurrentWriter;

static
bool
WARN_UNUSED_RESULT
wasmCImplementationConcurrentWriterInitialize(
    WasmCImplementationConcurrentWriter* writer,
    WasmDiagnosticContext* diagnostics
) {
    int err = pthread_mutex_init(&writer->mutex, NULL);
    writer->diagnostics = diagnostics->diagnostics;
    if (err != 0) {
        wasmDiagnosticReportThreadFailed(
            diagnostics,
            wasmDiagnosticThreadMutexInitialize,
            err
        );
        return false;
    }

    err = pthread_cond_init(&writer->consume, NULL);
    if (err != 0) {
        wasmDiagnosticReportThreadFailed(
            diagnostics,
            wasmDiagnosticThreadConditionInitialize,
            err
        );
        WASM_C_THREAD_CHECK(pthread_mutex_destroy(&writer->mutex));
        return false;
    }

    err = pthread_cond_init(&writer->produce, NULL);
    if (err != 0) {
        wasmDiagnosticReportThreadFailed(
            diagnostics,
            wasmDiagnosticThreadConditionInitialize,
            err
        );
        WASM_C_THREAD_CHECK(pthread_cond_destroy(&writer->consume));
        WASM_C_THREAD_CHECK(pthread_mutex_destroy(&writer->mutex));
        return false;
    }

    writer->task = NULL;
    writer->done = false;
    writer->failed = false;
    return true;
}

static
void
wasmCImplementationConcurrentWriterDestroy(
    WasmCImplementationConcurrentWriter* writer
) {
    WASM_C_THREAD_CHECK(pthread_mutex_destroy(&writer->mutex));
    WASM_C_THREAD_CHECK(pthread_cond_destroy(&writer->consume));
    WASM_C_THREAD_CHECK(pthread_cond_destroy(&writer->produce));
}

static
void*
wasmCImplementationWriterThread(
    void* arg
) {
    WasmCImplementationConcurrentWriter* writer = (WasmCImplementationConcurrentWriter*)arg;
    WasmDiagnosticContext threadDiagnostics = emptyWasmDiagnosticContext;
    WasmDiagnosticContext* diagnostics = &threadDiagnostics;
    OutputBuffer functionBuffer = emptyOutputBuffer;
    diagnostics->diagnostics = writer->diagnostics;

    while (true) {
        WASM_C_THREAD_CHECK(pthread_mutex_lock(&writer->mutex));

        while (!writer->done && writer->task == NULL) {
            WASM_C_THREAD_CHECK(pthread_cond_wait(
                &writer->consume,
                &writer->mutex
            ));
        }

        if (writer->done) {
            WASM_C_THREAD_CHECK(pthread_mutex_unlock(&writer->mutex));
            break;
        }

        {
            const WasmCImplementationWriterTask* task = writer->task;

            const WasmModule* module = task->module;
            const char* moduleName = task->moduleName;
            const WasmCOutputNames* names = task->names;
            const char filePrefix = task->filePrefix;
            const U32 fileIndex = task->fileIndex;
            const U32 functionsPerFile = task->functionsPerFile;
            const U32 startFunctionIDIndex = task->startFunctionIDIndex;
            const WasmFunctionIDs functionIDs = task->functionIDs;
            const bool pretty = task->pretty;
            const bool debug = task->debug;
            const bool multipleModules = task->multipleModules;

            writer->task = NULL;
            WASM_C_THREAD_CHECK(pthread_cond_signal(&writer->produce));

            WASM_C_THREAD_CHECK(pthread_mutex_unlock(&writer->mutex));

            {
                const bool result = wasmCWriteImplementationFile(
                    &functionBuffer,
                    module,
                    moduleName,
                    names,
                    filePrefix,
                    fileIndex,
                    functionsPerFile,
                    startFunctionIDIndex,
                    functionIDs,
                    pretty,
                    debug,
                    multipleModules,
                    writer->output,
                    diagnostics
                );
                if (!result) {
                    if (!diagnostics->hasError) {
                        wasmDiagnosticReportTranslationFailed(diagnostics);
                    }

                    WASM_C_THREAD_CHECK(pthread_mutex_lock(&writer->mutex));
                    writer->failed = true;
                    writer->done = true;
                    WASM_C_THREAD_CHECK(pthread_cond_broadcast(&writer->consume));
                    WASM_C_THREAD_CHECK(pthread_cond_broadcast(&writer->produce));
                    WASM_C_THREAD_CHECK(pthread_mutex_unlock(&writer->mutex));
                    break;
                }
            }
        }
    }

    outputBufferFree(&functionBuffer);
    return NULL;
}

#endif /* HAS_PTHREAD */

static
bool
WARN_UNUSED_RESULT
wasmCWriteModuleImplementationFiles(
    OutputBuffer* functionBuffer,
    const WasmModule* module,
    const char* moduleName,
    const WasmCOutputNames* names,
    WasmFunctionIDs functionIDs,
    char filePrefix,
    WasmCWriteModuleOptions options,
    WasmDiagnosticContext* diagnostics
) {
    U32 fileIndex = 0;
    const size_t fileCount = filePrefix == 's' ? names->staticCount : names->dynamicCount;
    const U32 functionsPerFile = options.functionsPerFile == 0 ? UINT32_MAX : options.functionsPerFile;
    if (fileCount == 0) {
        return true;
    }

#if HAS_PTHREAD
    if (options.threadCount > 1 && fileCount > 1) {
        U32 threadCount = options.threadCount;
        pthread_t* threads = NULL;
        U32 createdThreadCount = 0;
        U32 jobIndex = 0;
        bool result = true;
        WasmCImplementationConcurrentWriter writer;
        WasmCImplementationWriterTask task;

        if (threadCount > fileCount) {
            threadCount = (U32)fileCount;
        }
        if (!wasmCImplementationConcurrentWriterInitialize(&writer, diagnostics)) {
            return false;
        }

        writer.output = options.output;

        threads = calloc(threadCount, sizeof(pthread_t));
        if (threads == NULL) {
            wasmDiagnosticReportAllocationFailed(diagnostics);
            wasmCImplementationConcurrentWriterDestroy(&writer);
            return false;
        }

        task.functionsPerFile = functionsPerFile;
        task.module = module;
        task.moduleName = moduleName;
        task.names = names;
        task.pretty = options.pretty;
        task.debug = options.debug;
        task.multipleModules = options.multipleModules;

        for (; createdThreadCount < threadCount; createdThreadCount++) {
            int err = pthread_create(
                &threads[createdThreadCount],
                NULL,
                wasmCImplementationWriterThread,
                &writer
            );
            if (err) {
                wasmDiagnosticReportThreadFailed(
                    diagnostics,
                    wasmDiagnosticThreadCreate,
                    err
                );
                result = false;
                goto finish;
            }
        }

        for (; fileIndex < fileCount; fileIndex++) {
            const U32 startFunctionIDIndex = fileIndex * functionsPerFile;
            WASM_C_THREAD_CHECK(pthread_mutex_lock(&writer.mutex));

            while (!writer.failed && writer.task != NULL) {
                WASM_C_THREAD_CHECK(pthread_cond_wait(
                    &writer.produce,
                    &writer.mutex
                ));
            }

            if (writer.failed) {
                WASM_C_THREAD_CHECK(pthread_mutex_unlock(&writer.mutex));
                result = false;
                break;
            }

            task.filePrefix = filePrefix;
            task.fileIndex = fileIndex;
            task.startFunctionIDIndex = startFunctionIDIndex;
            task.functionIDs = functionIDs;

            writer.task = &task;

            WASM_C_THREAD_CHECK(pthread_cond_signal(&writer.consume));
            WASM_C_THREAD_CHECK(pthread_mutex_unlock(&writer.mutex));
        }

finish:
        WASM_C_THREAD_CHECK(pthread_mutex_lock(&writer.mutex));

        while (!writer.failed && writer.task != NULL) {
            WASM_C_THREAD_CHECK(pthread_cond_wait(
                &writer.produce,
                &writer.mutex
            ));
        }

        if (writer.failed) {
            result = false;
        }
        writer.done = true;
        WASM_C_THREAD_CHECK(pthread_cond_broadcast(&writer.consume));
        WASM_C_THREAD_CHECK(pthread_mutex_unlock(&writer.mutex));

        for (jobIndex = 0; jobIndex < createdThreadCount; jobIndex++) {
            WASM_C_THREAD_CHECK(pthread_join(threads[jobIndex], NULL));
        }

        if (writer.failed) {
            diagnostics->hasError = true;
            result = false;
        }

        free(threads);
        wasmCImplementationConcurrentWriterDestroy(&writer);
        return result;
    }
#endif /* HAS_PTHREAD */

    for (; fileIndex < fileCount; fileIndex++) {
        const U32 startFunctionIDIndex = fileIndex * functionsPerFile;
        if (!wasmCWriteImplementationFile(
            functionBuffer,
            module,
            moduleName,
            names,
            filePrefix,
            fileIndex,
            functionsPerFile,
            startFunctionIDIndex,
            functionIDs,
            options.pretty,
            options.debug,
            options.multipleModules,
            options.output,
            diagnostics
        )) {
            return false;
        }
    }

    return true;
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteModuleImplementation(
    const WasmModule* module,
    const char* moduleName,
    const WasmCOutputNames* names,
    const WasmFunctionIDs staticFunctionIDs,
    const WasmFunctionIDs dynamicFunctionIDs,
    const WasmCWriteModuleOptions options,
    WasmDiagnosticContext* diagnostics
) {
    /* Create file */
    WasmOutput output;
    WasmOutput* file = &output;
    const char* filename = names->implementation;
    bool result = false;
    OutputBuffer functionBuffer = emptyOutputBuffer;

    diagnostics->location.outputName = filename;
    diagnostics->location.hasFunctionIndex = false;
    if (!wasmOutputOpen(file, options.output, filename, wasmOutputC, diagnostics)) {
        return false;
    }

    wasmCWriteIncludes(file, names->header);
    wasmCWriteFPContractPragma(file);

    switch (options.dataSegmentMode) {
        case wasmDataSegmentModeGNULD:
        case wasmDataSegmentModeSectcreate1:
        case wasmDataSegmentModeSectcreate2: {
            MUST_OR_GOTO (cleanup, wasmCWriteDataSegmentsFromSection(
                file,
                module,
                moduleName,
                names->data,
                options.dataSegmentMode,
                diagnostics
            ))
            break;
        }
        case wasmDataSegmentModeArrays: {
            /* NO-OP */
            break;
        }
        default: {
            wasmDiagnosticReportInvalidDataSegmentMode(diagnostics, options.dataSegmentMode);
            goto cleanup;
        }
    }

    diagnostics->location.outputName = filename;

    MUST_OR_GOTO (cleanup, wasmCWriteDataSegments(
        file, module, moduleName,
        options.dataSegmentMode,
        options.pretty,
        diagnostics
    ))

    /* Write implementations */

    if (file->failed) {
        goto cleanup;
    }

    if (!names->split) {
        MUST_OR_GOTO (cleanup, wasmCWriteFunctionImplementations(
            file,
            &functionBuffer,
            module,
            moduleName,
            0,
            (U32)staticFunctionIDs.length,
            staticFunctionIDs,
            options.pretty,
            options.debug,
            options.multipleModules,
            diagnostics
        ))
    } else {

        MUST_OR_GOTO (cleanup, wasmCWriteModuleImplementationFiles(
            &functionBuffer,
            module,
            moduleName,
            names,
            staticFunctionIDs,
            's',
            options,
            diagnostics
        ))

        MUST_OR_GOTO (cleanup, wasmCWriteModuleImplementationFiles(
            &functionBuffer,
            module,
            moduleName,
            names,
            dynamicFunctionIDs,
            'd',
            options,
            diagnostics
        ))
    }

    diagnostics->location.outputName = filename;
    diagnostics->location.hasFunctionIndex = false;

    if (file->failed) {
        goto cleanup;
    }

    /* Write initializations code */

    MUST_OR_GOTO (cleanup, wasmCWriteInits(
        module,
        moduleName,
        file,
        options.dataSegmentMode,
        options.pretty,
        options.multipleModules,
        diagnostics
    ))

    result = true;

cleanup:
    outputBufferFree(&functionBuffer);
    diagnostics->location.hasFunctionIndex = false;
    diagnostics->location.outputName = filename;
    if (!result) {
        wasmOutputAbort(file);
        return false;
    }
    return wasmOutputClose(file);
}

static
bool
WARN_UNUSED_RESULT
wasmCWriteModuleInternal(
    const WasmModule* module,
    const char* moduleName,
    const WasmCWriteModuleOptions options,
    const WasmFunctionIDs staticFunctionIDs,
    const WasmFunctionIDs dynamicFunctionIDs,
    WasmDiagnosticContext* diagnostics
) {
    const char* outputName = options.outputName;
    WasmCOutputNames names = emptyWasmCOutputNames;
    bool result = false;

    if (module == NULL || moduleName == NULL || outputName == NULL
        || options.output.open == NULL) {
        wasmDiagnosticReportInvalidWriterArgument(diagnostics);
        return false;
    }

    switch (options.dataSegmentMode) {
        case wasmDataSegmentModeArrays:
        case wasmDataSegmentModeGNULD:
        case wasmDataSegmentModeSectcreate1:
        case wasmDataSegmentModeSectcreate2:
            break;
        default:
            wasmDiagnosticReportInvalidDataSegmentMode(diagnostics, options.dataSegmentMode);
            return false;
    }

    MUST_OR_GOTO (cleanup, wasmCOutputNamesInitialize(
        &names, module, moduleName, options,
        staticFunctionIDs, dynamicFunctionIDs, diagnostics
    ))

    MUST_OR_GOTO (cleanup, wasmCWriteModuleHeader(
        module,
        moduleName,
        names.header,
        options.dataSegmentMode,
        options.pretty,
        options.debug,
        options.multipleModules,
        options.output,
        diagnostics
    ))

    MUST_OR_GOTO (cleanup, wasmCWriteModuleImplementation(
        module,
        moduleName,
        &names,
        staticFunctionIDs,
        dynamicFunctionIDs,
        options,
        diagnostics
    ))

    result = true;

cleanup:
    wasmCOutputNamesFree(&names);
    diagnostics->location.outputName = NULL;
    return result;
}

WasmBool
WARN_UNUSED_RESULT
wasmCWriteModule(
    const WasmModule* module,
    const char* moduleName,
    const WasmCWriteModuleOptions options,
    const WasmFunctionIDs staticFunctionIDs,
    const WasmFunctionIDs dynamicFunctionIDs
) {
    WasmDiagnosticContext diagnostics = emptyWasmDiagnosticContext;
    bool result;
    diagnostics.diagnostics = options.diagnostics;
    result = wasmCWriteModuleInternal(
        module, moduleName, options,
        staticFunctionIDs, dynamicFunctionIDs, &diagnostics
    );
    if (!result && !diagnostics.hasError) {
        memset(&diagnostics.location, 0, sizeof(diagnostics.location));
        wasmDiagnosticReportTranslationFailed(&diagnostics);
    }
    return result != false;
}
