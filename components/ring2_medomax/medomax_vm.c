/**
 * Medo Max — Fast Threaded Bytecode Compiler & Superinstruction VM
 * =================================================================
 * - Compiles AST -> compact 4-byte bytecode instructions
 * - Computed-goto threaded dispatch on GCC/Clang (switch fallback otherwise)
 * - Unboxed int32_t fast path for arithmetic & comparisons
 * - Immediate superinstructions: ADD/SUB/LT/LE/GT var, imm16 (zero const pool!)
 * - User-defined `def` functions compiled into flat bytecode (OP_CALL/OP_RET)
 * - Real `break` / `continue` patching inside loops
 * - Ring 0 native super-builtins: iir_filter, pwm_ramp, pid_step, gpio_burst
 * - Cooperative stop check inside VM dispatch loop
 */

#include "medomax_vm.h"
#include "medomax_jit.h"
#include "medo_stdlib.h"
#include "medo_mesh.h"
#include "ext_ram.h"
#include "mcp_registry.h"
#include "kernel.h"
#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include <string.h>
#include <stdio.h>

#define MMX_MAX_CODE    320
#define MMX_MAX_CONSTS   64
#define MMX_MAX_VARS     32
#define MMX_MAX_FUNCS    16
#define MMX_MAX_FRAMES    8
#define MMX_MAX_BREAKS   16
#define MMX_STACK_SIZE   32

typedef enum {
    OP_CONST = 0,     /* push consts[arg] */
    OP_NULL,          /* push None */
    OP_BOOL,          /* push bool(arg) */
    OP_LOAD_VAR,      /* push vars[arg] */
    OP_STORE_VAR,     /* vars[arg] = peek */
    OP_POP,           /* discard top */
    OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD, OP_POW,
    OP_BITAND, OP_BITOR, OP_LSHIFT, OP_RSHIFT,
    OP_EQ, OP_NE, OP_LT, OP_GT, OP_LE, OP_GE,
    OP_NEG, OP_NOT,
    /* Superinstructions: aux = var_slot, arg = imm16 */
    OP_ADD_VAR_IMM,
    OP_SUB_VAR_IMM,
    OP_LT_VAR_IMM,
    OP_LE_VAR_IMM,
    OP_GT_VAR_IMM,
    OP_JMP,           /* ip = arg */
    OP_JMP_IF_FALSE,  /* pop; if !truthy ip = arg */
    OP_CALL,          /* arg = func_id, aux = argc */
    OP_RET,           /* return from call frame */
    OP_PRINT,         /* pop & print via SYSCALL_LOG */
    OP_CALL_BUILTIN,  /* arg = builtin_id, aux = argc */
    OP_HALT,
    OP_COUNT
} mmx_op_t;

typedef enum {
    BI_NONE = 0,
    BI_PIN_MODE,
    BI_PIN_WRITE,
    BI_PIN_READ,
    BI_PWM,
    BI_WAIT,
    BI_MILLIS,
    BI_MEM_FREE,
    BI_ABS,
    BI_MIN,
    BI_MAX,
    BI_CLAMP,
    BI_MAP_RANGE,
    BI_LEN,
    BI_FS_READ,
    BI_FS_WRITE,
    /* Ring 0 Super-Builtins */
    BI_IIR_FILTER,
    BI_PWM_RAMP,
    BI_PID_STEP,
    BI_GPIO_BURST,
    /* Stdlib: Lists, Dicts, Classes/Objects, JSON, URL, Errors */
    BI_LIST_NEW, BI_LIST_PUSH, BI_LIST_GET, BI_LIST_SET, BI_LIST_POP, BI_LIST_LEN, BI_LIST_JOIN, BI_LIST_CLEAR,
    BI_DICT_NEW, BI_DICT_SET, BI_DICT_GET, BI_DICT_HAS, BI_DICT_DEL, BI_DICT_KEYS, BI_DICT_LEN,
    BI_CLASS_NEW, BI_OBJ_NEW, BI_OBJ_SET, BI_OBJ_GET, BI_OBJ_HAS, BI_OBJ_CLASS,
    BI_JSON_ENCODE, BI_JSON_DECODE, BI_JSON_GET, BI_URL_ENCODE,
    BI_LAST_ERROR, BI_CLEAR_ERROR, BI_THROW_ERR, BI_IS_ERROR,
    BI_MESH_INIT, BI_MESH_MODE, BI_MESH_SET, BI_MESH_GET,
    BI_MESH_CALL, BI_MESH_TRIGGER, BI_MESH_PEERS, BI_MESH_NODE_ID,
    BI_MESH_RAM_ALLOC, BI_MESH_RAM_WRITE, BI_MESH_RAM_READ, BI_MESH_RAM_FREE,
    BI_MESH_JOB, BI_MESH_BEST_WORKER, BI_MESH_SET_PSK,
    BI_EXT_RAM_INIT, BI_EXT_RAM_INFO, BI_EXT_RAM_WRITE, BI_EXT_RAM_READ,
    BI_MCP_TOOL, BI_MCP_TOGGLE, BI_MCP_ENABLED,
} mmx_builtin_t;

typedef struct {
    uint8_t op;
    uint8_t aux;
    int16_t arg;
} mmx_inst_t;

typedef struct {
    const char *name;
    int16_t     entry_ip;
    uint8_t     param_count;
    int16_t     param_slots[6];
} mmx_func_info_t;

typedef struct {
    int16_t ret_ip;
} mmx_frame_t;

typedef struct {
    int16_t continue_ip;
    int16_t breaks[MMX_MAX_BREAKS];
    uint8_t break_count;
} mmx_loop_ctx_t;

typedef struct {
    mmx_inst_t       code[MMX_MAX_CODE];
    uint16_t         code_len;
    medomax_value_t  consts[MMX_MAX_CONSTS];
    uint16_t         const_len;
    const char      *var_names[MMX_MAX_VARS];
    uint16_t         var_len;
    mmx_func_info_t  funcs[MMX_MAX_FUNCS];
    uint8_t          func_len;
    mmx_loop_ctx_t   loops[4];
    int8_t           loop_depth;
    bool             ok;
} mmx_compiler_t;

static int16_t add_const(mmx_compiler_t *c, medomax_value_t v) {
    for (uint16_t i = 0; i < c->const_len; i++) {
        if (medomax_val_equal(c->consts[i], v)) return (int16_t)i;
    }
    if (c->const_len >= MMX_MAX_CONSTS) { c->ok = false; return -1; }
    c->consts[c->const_len] = v;
    return (int16_t)(c->const_len++);
}

static int16_t get_var_slot(mmx_compiler_t *c, const char *name) {
    if (!name) { c->ok = false; return -1; }
    for (uint16_t i = 0; i < c->var_len; i++) {
        if (strcmp(c->var_names[i], name) == 0) return (int16_t)i;
    }
    if (c->var_len >= MMX_MAX_VARS) { c->ok = false; return -1; }
    c->var_names[c->var_len] = name;
    return (int16_t)(c->var_len++);
}

static int16_t find_func(mmx_compiler_t *c, const char *name) {
    if (!name) return -1;
    for (uint8_t i = 0; i < c->func_len; i++) {
        if (strcmp(c->funcs[i].name, name) == 0) return (int16_t)i;
    }
    return -1;
}

static int16_t emit(mmx_compiler_t *c, uint8_t op, uint8_t aux, int16_t arg) {
    if (!c->ok || c->code_len >= MMX_MAX_CODE) { c->ok = false; return -1; }
    c->code[c->code_len].op  = op;
    c->code[c->code_len].aux = aux;
    c->code[c->code_len].arg = arg;
    return (int16_t)(c->code_len++);
}

static mmx_builtin_t lookup_builtin(const char *name) {
    if (!name) return BI_NONE;
    if (strcmp(name, "pin_mode") == 0)   return BI_PIN_MODE;
    if (strcmp(name, "pin_write") == 0)  return BI_PIN_WRITE;
    if (strcmp(name, "pin_read") == 0)   return BI_PIN_READ;
    if (strcmp(name, "pwm") == 0)        return BI_PWM;
    if (strcmp(name, "wait") == 0 || strcmp(name, "sleep") == 0) return BI_WAIT;
    if (strcmp(name, "millis") == 0)     return BI_MILLIS;
    if (strcmp(name, "mem_free") == 0)   return BI_MEM_FREE;
    if (strcmp(name, "abs") == 0)        return BI_ABS;
    if (strcmp(name, "min") == 0)        return BI_MIN;
    if (strcmp(name, "max") == 0)        return BI_MAX;
    if (strcmp(name, "clamp") == 0)      return BI_CLAMP;
    if (strcmp(name, "map_range") == 0)  return BI_MAP_RANGE;
    if (strcmp(name, "len") == 0)        return BI_LEN;
    if (strcmp(name, "fs_read") == 0)    return BI_FS_READ;
    if (strcmp(name, "fs_write") == 0)   return BI_FS_WRITE;
    if (strcmp(name, "iir_filter") == 0) return BI_IIR_FILTER;
    if (strcmp(name, "pwm_ramp") == 0)   return BI_PWM_RAMP;
    if (strcmp(name, "pid_step") == 0)   return BI_PID_STEP;
    if (strcmp(name, "gpio_burst") == 0) return BI_GPIO_BURST;
    if (strcmp(name, "list_new") == 0 || strcmp(name, "slist_new") == 0) return BI_LIST_NEW;
    if (strcmp(name, "list_push") == 0 || strcmp(name, "slist_push") == 0) return BI_LIST_PUSH;
    if (strcmp(name, "list_get") == 0 || strcmp(name, "slist_get") == 0) return BI_LIST_GET;
    if (strcmp(name, "list_set") == 0 || strcmp(name, "slist_set") == 0) return BI_LIST_SET;
    if (strcmp(name, "list_pop") == 0 || strcmp(name, "slist_pop") == 0) return BI_LIST_POP;
    if (strcmp(name, "list_len") == 0 || strcmp(name, "slist_len") == 0) return BI_LIST_LEN;
    if (strcmp(name, "list_join") == 0 || strcmp(name, "slist_join") == 0) return BI_LIST_JOIN;
    if (strcmp(name, "list_clear") == 0 || strcmp(name, "slist_clear") == 0) return BI_LIST_CLEAR;
    if (strcmp(name, "dict_new") == 0)    return BI_DICT_NEW;
    if (strcmp(name, "dict_set") == 0)    return BI_DICT_SET;
    if (strcmp(name, "dict_get") == 0)    return BI_DICT_GET;
    if (strcmp(name, "dict_has") == 0)    return BI_DICT_HAS;
    if (strcmp(name, "dict_del") == 0)    return BI_DICT_DEL;
    if (strcmp(name, "dict_keys") == 0)   return BI_DICT_KEYS;
    if (strcmp(name, "dict_len") == 0)    return BI_DICT_LEN;
    if (strcmp(name, "class_new") == 0)   return BI_CLASS_NEW;
    if (strcmp(name, "obj_new") == 0)     return BI_OBJ_NEW;
    if (strcmp(name, "obj_set") == 0)     return BI_OBJ_SET;
    if (strcmp(name, "obj_get") == 0)     return BI_OBJ_GET;
    if (strcmp(name, "obj_has") == 0)     return BI_OBJ_HAS;
    if (strcmp(name, "obj_class") == 0)   return BI_OBJ_CLASS;
    if (strcmp(name, "json_encode") == 0) return BI_JSON_ENCODE;
    if (strcmp(name, "json_decode") == 0) return BI_JSON_DECODE;
    if (strcmp(name, "json_get") == 0)    return BI_JSON_GET;
    if (strcmp(name, "url_encode") == 0)  return BI_URL_ENCODE;
    if (strcmp(name, "last_error") == 0)  return BI_LAST_ERROR;
    if (strcmp(name, "clear_error") == 0) return BI_CLEAR_ERROR;
    if (strcmp(name, "throw_err") == 0)   return BI_THROW_ERR;
    if (strcmp(name, "is_error") == 0)    return BI_IS_ERROR;
    if (strcmp(name, "mesh_init") == 0)   return BI_MESH_INIT;
    if (strcmp(name, "mesh_mode") == 0)   return BI_MESH_MODE;
    if (strcmp(name, "mesh_set") == 0)    return BI_MESH_SET;
    if (strcmp(name, "mesh_get") == 0)    return BI_MESH_GET;
    if (strcmp(name, "mesh_call") == 0)   return BI_MESH_CALL;
    if (strcmp(name, "mesh_trigger") == 0) return BI_MESH_TRIGGER;
    if (strcmp(name, "mesh_peers") == 0)       return BI_MESH_PEERS;
    if (strcmp(name, "mesh_node_id") == 0)     return BI_MESH_NODE_ID;
    if (strcmp(name, "mesh_ram_alloc") == 0)   return BI_MESH_RAM_ALLOC;
    if (strcmp(name, "mesh_ram_write") == 0)   return BI_MESH_RAM_WRITE;
    if (strcmp(name, "mesh_ram_read") == 0)    return BI_MESH_RAM_READ;
    if (strcmp(name, "mesh_ram_free") == 0)    return BI_MESH_RAM_FREE;
    if (strcmp(name, "mesh_job") == 0)         return BI_MESH_JOB;
    if (strcmp(name, "mesh_best_worker") == 0) return BI_MESH_BEST_WORKER;
    if (strcmp(name, "mesh_set_psk") == 0)     return BI_MESH_SET_PSK;
    if (strcmp(name, "ext_ram_init") == 0)     return BI_EXT_RAM_INIT;
    if (strcmp(name, "ext_ram_info") == 0)     return BI_EXT_RAM_INFO;
    if (strcmp(name, "ext_ram_write") == 0)    return BI_EXT_RAM_WRITE;
    if (strcmp(name, "ext_ram_read") == 0)     return BI_EXT_RAM_READ;
    if (strcmp(name, "mcp_tool") == 0)         return BI_MCP_TOOL;
    if (strcmp(name, "mcp_toggle") == 0)       return BI_MCP_TOGGLE;
    if (strcmp(name, "mcp_enabled") == 0)      return BI_MCP_ENABLED;
    return BI_NONE;
}

static bool try_fold_binary(medomax_op_t op, medomax_node_t *a, medomax_node_t *b, medomax_value_t *out) {
    if (!a || !b || a->kind != MEDOMAX_NODE_LITERAL_INT || b->kind != MEDOMAX_NODE_LITERAL_INT)
        return false;
    int32_t x = a->int_val, y = b->int_val;
    switch (op) {
        case MEDOMAX_OP_ADD: *out = medomax_val_int(x + y); return true;
        case MEDOMAX_OP_SUB: *out = medomax_val_int(x - y); return true;
        case MEDOMAX_OP_MUL: *out = medomax_val_int(x * y); return true;
        case MEDOMAX_OP_DIV: *out = medomax_val_int(y == 0 ? 0 : x / y); return true;
        case MEDOMAX_OP_MOD: *out = medomax_val_int(y == 0 ? 0 : x % y); return true;
        case MEDOMAX_OP_EQ:  *out = medomax_val_bool(x == y); return true;
        case MEDOMAX_OP_NE:  *out = medomax_val_bool(x != y); return true;
        case MEDOMAX_OP_LT:  *out = medomax_val_bool(x < y); return true;
        case MEDOMAX_OP_GT:  *out = medomax_val_bool(x > y); return true;
        case MEDOMAX_OP_LE:  *out = medomax_val_bool(x <= y); return true;
        case MEDOMAX_OP_GE:  *out = medomax_val_bool(x >= y); return true;
        default: return false;
    }
}

static void compile_node(mmx_compiler_t *c, medomax_node_t *n, medomax_arena_t *arena, bool keep_val) {
    if (!c->ok || !n) {
        if (keep_val) emit(c, OP_NULL, 0, 0);
        return;
    }

    switch (n->kind) {
        case MEDOMAX_NODE_PROGRAM:
        case MEDOMAX_NODE_BLOCK: {
            medomax_node_list_t *it = n->list;
            if (!it) { if (keep_val) emit(c, OP_NULL, 0, 0); return; }
            while (it && c->ok) {
                bool is_last = (it->next == NULL);
                compile_node(c, it->node, arena, keep_val && is_last);
                it = it->next;
            }
            return;
        }
        case MEDOMAX_NODE_PASS:
        case MEDOMAX_NODE_IMPORT:
            if (keep_val) emit(c, OP_NULL, 0, 0);
            return;

        case MEDOMAX_NODE_EXPR_STMT:
            compile_node(c, n->a, arena, keep_val);
            return;

        case MEDOMAX_NODE_LITERAL_INT:
            if (keep_val) emit(c, OP_CONST, 0, add_const(c, medomax_val_int(n->int_val)));
            return;
        case MEDOMAX_NODE_LITERAL_FLOAT:
            if (keep_val) emit(c, OP_CONST, 0, add_const(c, medomax_val_float(n->float_val)));
            return;
        case MEDOMAX_NODE_LITERAL_BOOL:
            if (keep_val) emit(c, OP_BOOL, 0, n->bool_val ? 1 : 0);
            return;
        case MEDOMAX_NODE_LITERAL_NULL:
            if (keep_val) emit(c, OP_NULL, 0, 0);
            return;
        case MEDOMAX_NODE_LITERAL_STRING:
            if (keep_val) emit(c, OP_CONST, 0, add_const(c, medomax_val_string(arena, n->str_val, n->str_val ? strlen(n->str_val) : 0)));
            return;

        case MEDOMAX_NODE_IDENT:
            if (keep_val) emit(c, OP_LOAD_VAR, 0, get_var_slot(c, n->name));
            return;

        case MEDOMAX_NODE_PRINT:
            compile_node(c, n->a, arena, true);
            emit(c, OP_PRINT, 0, 0);
            if (keep_val) emit(c, OP_NULL, 0, 0);
            return;

        case MEDOMAX_NODE_FUNC_DEF: {
            if (!n->name || c->func_len >= MMX_MAX_FUNCS) { c->ok = false; return; }
            int16_t jskip = emit(c, OP_JMP, 0, 0);
            mmx_func_info_t *fi = &c->funcs[c->func_len++];
            fi->name = n->name;
            fi->entry_ip = (int16_t)c->code_len;
            fi->param_count = 0;
            for (medomax_node_list_t *p = n->list; p && fi->param_count < 6; p = p->next) {
                if (p->node && p->node->name) {
                    fi->param_slots[fi->param_count++] = get_var_slot(c, p->node->name);
                }
            }
            compile_node(c, n->a, arena, true);
            emit(c, OP_RET, 0, 0);
            c->code[jskip].arg = (int16_t)c->code_len;
            if (keep_val) emit(c, OP_NULL, 0, 0);
            return;
        }

        case MEDOMAX_NODE_RETURN:
            if (n->a) compile_node(c, n->a, arena, true);
            else emit(c, OP_NULL, 0, 0);
            emit(c, OP_RET, 0, 0);
            return;

        case MEDOMAX_NODE_BREAK: {
            if (c->loop_depth < 0) { c->ok = false; return; }
            mmx_loop_ctx_t *lp = &c->loops[c->loop_depth];
            if (lp->break_count >= MMX_MAX_BREAKS) { c->ok = false; return; }
            lp->breaks[lp->break_count++] = emit(c, OP_JMP, 0, 0);
            return;
        }

        case MEDOMAX_NODE_CONTINUE: {
            if (c->loop_depth < 0) { c->ok = false; return; }
            emit(c, OP_JMP, 0, c->loops[c->loop_depth].continue_ip);
            return;
        }

        case MEDOMAX_NODE_BINARY: {
            if (!keep_val) {
                compile_node(c, n->a, arena, false);
                compile_node(c, n->b, arena, false);
                return;
            }
            medomax_value_t folded;
            if (try_fold_binary(n->op, n->a, n->b, &folded)) {
                emit(c, OP_CONST, 0, add_const(c, folded));
                return;
            }
            /* Superinstruction fusion: var <op> imm16 (3 instructions -> 1!) */
            if (n->a && n->b &&
                n->a->kind == MEDOMAX_NODE_IDENT &&
                n->b->kind == MEDOMAX_NODE_LITERAL_INT &&
                n->b->int_val >= -32768 && n->b->int_val <= 32767) {
                int16_t slot = get_var_slot(c, n->a->name);
                if (slot >= 0 && slot < 256) {
                    int16_t imm = (int16_t)n->b->int_val;
                    switch (n->op) {
                        case MEDOMAX_OP_ADD: emit(c, OP_ADD_VAR_IMM, (uint8_t)slot, imm); return;
                        case MEDOMAX_OP_SUB: emit(c, OP_SUB_VAR_IMM, (uint8_t)slot, imm); return;
                        case MEDOMAX_OP_LT:  emit(c, OP_LT_VAR_IMM,  (uint8_t)slot, imm); return;
                        case MEDOMAX_OP_LE:  emit(c, OP_LE_VAR_IMM,  (uint8_t)slot, imm); return;
                        case MEDOMAX_OP_GT:  emit(c, OP_GT_VAR_IMM,  (uint8_t)slot, imm); return;
                        default: break;
                    }
                }
            }

            compile_node(c, n->a, arena, true);
            compile_node(c, n->b, arena, true);
            switch (n->op) {
                case MEDOMAX_OP_ADD:    emit(c, OP_ADD, 0, 0); break;
                case MEDOMAX_OP_SUB:    emit(c, OP_SUB, 0, 0); break;
                case MEDOMAX_OP_MUL:    emit(c, OP_MUL, 0, 0); break;
                case MEDOMAX_OP_DIV:    emit(c, OP_DIV, 0, 0); break;
                case MEDOMAX_OP_MOD:    emit(c, OP_MOD, 0, 0); break;
                case MEDOMAX_OP_POW:    emit(c, OP_POW, 0, 0); break;
                case MEDOMAX_OP_BITAND: emit(c, OP_BITAND, 0, 0); break;
                case MEDOMAX_OP_BITOR:  emit(c, OP_BITOR, 0, 0); break;
                case MEDOMAX_OP_LSHIFT: emit(c, OP_LSHIFT, 0, 0); break;
                case MEDOMAX_OP_RSHIFT: emit(c, OP_RSHIFT, 0, 0); break;
                case MEDOMAX_OP_EQ:
                case MEDOMAX_OP_IS:     emit(c, OP_EQ, 0, 0); break;
                case MEDOMAX_OP_NE:     emit(c, OP_NE, 0, 0); break;
                case MEDOMAX_OP_LT:     emit(c, OP_LT, 0, 0); break;
                case MEDOMAX_OP_GT:     emit(c, OP_GT, 0, 0); break;
                case MEDOMAX_OP_LE:     emit(c, OP_LE, 0, 0); break;
                case MEDOMAX_OP_GE:     emit(c, OP_GE, 0, 0); break;
                default: c->ok = false; break;
            }
            return;
        }

        case MEDOMAX_NODE_UNARY:
            if (!keep_val) { compile_node(c, n->a, arena, false); return; }
            compile_node(c, n->a, arena, true);
            if (n->op == MEDOMAX_OP_NEG) emit(c, OP_NEG, 0, 0);
            else if (n->op == MEDOMAX_OP_NOT) emit(c, OP_NOT, 0, 0);
            else c->ok = false;
            return;

        case MEDOMAX_NODE_IF: {
            compile_node(c, n->a, arena, true);
            int16_t jfalse = emit(c, OP_JMP_IF_FALSE, 0, 0);
            compile_node(c, n->b, arena, keep_val);
            if (n->c) {
                int16_t jend = emit(c, OP_JMP, 0, 0);
                c->code[jfalse].arg = (int16_t)c->code_len;
                compile_node(c, n->c, arena, keep_val);
                c->code[jend].arg = (int16_t)c->code_len;
            } else if (keep_val) {
                int16_t jend = emit(c, OP_JMP, 0, 0);
                c->code[jfalse].arg = (int16_t)c->code_len;
                emit(c, OP_NULL, 0, 0);
                c->code[jend].arg = (int16_t)c->code_len;
            } else {
                c->code[jfalse].arg = (int16_t)c->code_len;
            }
            return;
        }

        case MEDOMAX_NODE_WHILE: {
            if (c->loop_depth >= 3) { c->ok = false; return; }
            int16_t loop_start = (int16_t)c->code_len;
            c->loop_depth++;
            c->loops[c->loop_depth].continue_ip = loop_start;
            c->loops[c->loop_depth].break_count = 0;

            compile_node(c, n->a, arena, true);
            int16_t jend = emit(c, OP_JMP_IF_FALSE, 0, 0);
            compile_node(c, n->b, arena, false);
            emit(c, OP_JMP, 0, loop_start);

            int16_t exit_ip = (int16_t)c->code_len;
            c->code[jend].arg = exit_ip;
            for (uint8_t i = 0; i < c->loops[c->loop_depth].break_count; i++) {
                c->code[c->loops[c->loop_depth].breaks[i]].arg = exit_ip;
            }
            c->loop_depth--;
            if (keep_val) emit(c, OP_NULL, 0, 0);
            return;
        }

        case MEDOMAX_NODE_CALL: {
            if (!n->a || n->a->kind != MEDOMAX_NODE_IDENT) { c->ok = false; return; }
            mmx_builtin_t bi = lookup_builtin(n->a->name);
            if (bi != BI_NONE) {
                uint8_t argc = 0;
                for (medomax_node_list_t *it = n->list; it && argc < 6; it = it->next) {
                    compile_node(c, it->node, arena, true);
                    argc++;
                }
                emit(c, OP_CALL_BUILTIN, argc, (int16_t)bi);
                if (!keep_val) emit(c, OP_POP, 0, 0);
                return;
            }
            int16_t fid = find_func(c, n->a->name);
            if (fid >= 0) {
                uint8_t argc = 0;
                for (medomax_node_list_t *it = n->list; it && argc < 6; it = it->next) {
                    compile_node(c, it->node, arena, true);
                    argc++;
                }
                emit(c, OP_CALL, argc, fid);
                if (!keep_val) emit(c, OP_POP, 0, 0);
                return;
            }
            c->ok = false;
            return;
        }

        default:
            c->ok = false;
            return;
    }
}

static medomax_value_t exec_builtin(mmx_builtin_t bi, medomax_value_t *args, int argc, medomax_arena_t *arena) {
    switch (bi) {
        case BI_PIN_MODE: {
            if (argc < 2) return medomax_val_null();
            char ms[8];
            medomax_val_to_string(args[1], ms, sizeof(ms));
            gpio_mode_t m = (strcmp(ms, "out") == 0) ? GPIO_MODE_OUTPUT : GPIO_MODE_INPUT;
            syscall_args_t sc = { .id = SYSCALL_PIN_MODE, .arg0 = (uint32_t)medomax_val_as_int(args[0]), .arg1 = (uint32_t)m };
            return medomax_val_int(medos_syscall(&sc));
        }
        case BI_PIN_WRITE: {
            if (argc < 2) return medomax_val_null();
            syscall_args_t sc = { .id = SYSCALL_PIN_WRITE, .arg0 = (uint32_t)medomax_val_as_int(args[0]), .arg1 = (uint32_t)medomax_val_as_int(args[1]) };
            return medomax_val_int(medos_syscall(&sc));
        }
        case BI_PIN_READ: {
            if (argc < 1) return medomax_val_null();
            syscall_args_t sc = { .id = SYSCALL_PIN_READ, .arg0 = (uint32_t)medomax_val_as_int(args[0]) };
            return medomax_val_int(medos_syscall(&sc));
        }
        case BI_PWM: {
            if (argc < 2) return medomax_val_null();
            syscall_args_t sc = {
                .id = SYSCALL_PWM_SET,
                .arg0 = (uint32_t)medomax_val_as_int(args[0]),
                .arg1 = (uint32_t)medomax_val_as_int(args[1]),
                .arg2 = (argc > 2) ? (uint32_t)medomax_val_as_int(args[2]) : 0u,
            };
            return medomax_val_int(medos_syscall(&sc));
        }
        case BI_WAIT: {
            if (argc < 1) return medomax_val_null();
            syscall_args_t sc = { .id = SYSCALL_DELAY_MS, .arg0 = (uint32_t)medomax_val_as_int(args[0]) };
            medos_syscall(&sc);
            return medomax_val_null();
        }
        case BI_MILLIS: {
            syscall_args_t sc = { .id = SYSCALL_MILLIS };
            return medomax_val_int(medos_syscall(&sc));
        }
        case BI_MEM_FREE:
            return medomax_val_int((int32_t)medos_mem_free());
        case BI_ABS: {
            if (argc < 1) return medomax_val_int(0);
            int32_t v = medomax_val_as_int(args[0]);
            return medomax_val_int(v < 0 ? -v : v);
        }
        case BI_MIN: {
            if (argc < 2) return medomax_val_int(0);
            int32_t a = medomax_val_as_int(args[0]), b = medomax_val_as_int(args[1]);
            return medomax_val_int(a < b ? a : b);
        }
        case BI_MAX: {
            if (argc < 2) return medomax_val_int(0);
            int32_t a = medomax_val_as_int(args[0]), b = medomax_val_as_int(args[1]);
            return medomax_val_int(a > b ? a : b);
        }
        case BI_CLAMP: {
            if (argc < 3) return medomax_val_int(0);
            int32_t v = medomax_val_as_int(args[0]), lo = medomax_val_as_int(args[1]), hi = medomax_val_as_int(args[2]);
            if (v < lo) v = lo;
            if (v > hi) v = hi;
            return medomax_val_int(v);
        }
        case BI_MAP_RANGE: {
            if (argc < 5) return medomax_val_int(0);
            int32_t x = medomax_val_as_int(args[0]);
            int32_t imin = medomax_val_as_int(args[1]), imax = medomax_val_as_int(args[2]);
            int32_t omin = medomax_val_as_int(args[3]), omax = medomax_val_as_int(args[4]);
            int32_t d = imax - imin;
            return medomax_val_int(d == 0 ? omin : (x - imin) * (omax - omin) / d + omin);
        }
        case BI_LEN:
            if (argc < 1) return medomax_val_int(0);
            if (args[0].type == MEDOMAX_STRING && args[0].as.s) return medomax_val_int((int32_t)strlen(args[0].as.s));
            return medomax_val_int(0);
        case BI_FS_READ: {
            if (argc < 1) return medomax_val_null();
            char path[MEDOS_MAX_PATH], buf[256];
            medomax_val_to_string(args[0], path, sizeof(path));
            syscall_args_t sc = { .id = SYSCALL_FS_READ, .data_in = path, .data_out = buf, .data_len = sizeof(buf) };
            int32_t n = medos_syscall(&sc);
            if (n < 0) return medomax_val_null();
            return medomax_val_string(arena, buf, (size_t)n);
        }
        case BI_FS_WRITE: {
            if (argc < 2) return medomax_val_int(-1);
            char path[MEDOS_MAX_PATH], data[256];
            medomax_val_to_string(args[0], path, sizeof(path));
            medomax_val_to_string(args[1], data, sizeof(data));
            syscall_args_t sc = { .id = SYSCALL_FS_WRITE, .data_in = path, .data_out = data, .data_len = strlen(data) };
            return medomax_val_int(medos_syscall(&sc));
        }
        /* ── Ring 0 Super-Builtins (native C hot loops) ── */
        case BI_IIR_FILTER: {
            if (argc < 3) return medomax_val_int(0);
            int32_t prev = medomax_val_as_int(args[0]);
            int32_t sample = medomax_val_as_int(args[1]);
            int32_t alpha = medomax_val_as_int(args[2]);
            if (alpha < 0) alpha = 0;
            if (alpha > 100) alpha = 100;
            return medomax_val_int(prev + (alpha * (sample - prev)) / 100);
        }
        case BI_PWM_RAMP: {
            if (argc < 4) return medomax_val_int(-1);
            int32_t ch = medomax_val_as_int(args[0]);
            int32_t start_d = medomax_val_as_int(args[1]);
            int32_t end_d = medomax_val_as_int(args[2]);
            int32_t dur_ms = medomax_val_as_int(args[3]);
            int32_t pin = (argc > 4) ? medomax_val_as_int(args[4]) : 0;
            int32_t steps = dur_ms / 10;
            if (steps < 1) steps = 1;
            for (int32_t i = 0; i <= steps && !medos_ring2_should_stop(); i++) {
                int32_t duty = start_d + (end_d - start_d) * i / steps;
                syscall_args_t sc = { .id = SYSCALL_PWM_SET, .arg0 = (uint32_t)ch, .arg1 = (uint32_t)duty, .arg2 = (uint32_t)pin };
                medos_syscall(&sc);
                if (i < steps) {
                    syscall_args_t dsc = { .id = SYSCALL_DELAY_MS, .arg0 = 10 };
                    medos_syscall(&dsc);
                }
            }
            return medomax_val_int(end_d);
        }
        case BI_PID_STEP: {
            /* pid_step(setpoint, measured, kp, ki, kd, prev_err?, integral?) — gains scaled x100 */
            if (argc < 5) return medomax_val_int(0);
            int32_t err = medomax_val_as_int(args[0]) - medomax_val_as_int(args[1]);
            int32_t kp = medomax_val_as_int(args[2]);
            int32_t ki = medomax_val_as_int(args[3]);
            int32_t kd = medomax_val_as_int(args[4]);
            int32_t prev_err = (argc > 5) ? medomax_val_as_int(args[5]) : 0;
            int32_t integral = (argc > 6) ? medomax_val_as_int(args[6]) : 0;
            return medomax_val_int((kp * err + ki * (integral + err) + kd * (err - prev_err)) / 100);
        }
        case BI_GPIO_BURST: {
            /* gpio_burst(pin, count, half_period_us) — native C toggle burst */
            if (argc < 3) return medomax_val_int(-1);
            gpio_num_t pin = (gpio_num_t)medomax_val_as_int(args[0]);
            int32_t count = medomax_val_as_int(args[1]);
            int32_t half_us = medomax_val_as_int(args[2]);
            if (count > 10000) count = 10000;
            if (half_us < 1) half_us = 1;
            for (int32_t i = 0; i < count; i++) {
                if ((i & 0xFF) == 0 && medos_ring2_should_stop()) break;
                gpio_set_level(pin, 1);
                esp_rom_delay_us((uint32_t)half_us);
                gpio_set_level(pin, 0);
                esp_rom_delay_us((uint32_t)half_us);
            }
            return medomax_val_int(count);
        }
        case BI_LIST_NEW: { char h[16]; if (medo_slist_new(h, sizeof(h)) != 0) return medomax_val_null(); return medomax_val_string(arena, h, strlen(h)); }
        case BI_LIST_PUSH: { if (argc < 2) return medomax_val_int(-1); char h[16], v[64]; medomax_val_to_string(args[0], h, sizeof(h)); medomax_val_to_string(args[1], v, sizeof(v)); return medomax_val_int(medo_slist_push(h, v)); }
        case BI_LIST_GET: { if (argc < 2) return medomax_val_string(arena, "", 0); char h[16], v[64] = ""; medomax_val_to_string(args[0], h, sizeof(h)); medo_slist_get(h, medomax_val_as_int(args[1]), v, sizeof(v)); return medomax_val_string(arena, v, strlen(v)); }
        case BI_LIST_SET: { if (argc < 3) return medomax_val_int(0); char h[16], v[64]; medomax_val_to_string(args[0], h, sizeof(h)); medomax_val_to_string(args[2], v, sizeof(v)); return medomax_val_int(medo_slist_set(h, medomax_val_as_int(args[1]), v) == 0 ? 1 : 0); }
        case BI_LIST_POP: { if (argc < 1) return medomax_val_string(arena, "", 0); char h[16], v[64] = ""; medomax_val_to_string(args[0], h, sizeof(h)); medo_slist_pop(h, v, sizeof(v)); return medomax_val_string(arena, v, strlen(v)); }
        case BI_LIST_LEN: { if (argc < 1) return medomax_val_int(0); char h[16]; medomax_val_to_string(args[0], h, sizeof(h)); return medomax_val_int(medo_slist_len(h)); }
        case BI_LIST_JOIN: { if (argc < 1) return medomax_val_string(arena, "", 0); char h[16], sep[16] = ",", out[160] = ""; medomax_val_to_string(args[0], h, sizeof(h)); if (argc >= 2) medomax_val_to_string(args[1], sep, sizeof(sep)); medo_slist_join(h, sep, out, sizeof(out)); return medomax_val_string(arena, out, strlen(out)); }
        case BI_LIST_CLEAR: { if (argc < 1) return medomax_val_int(0); char h[16]; medomax_val_to_string(args[0], h, sizeof(h)); return medomax_val_int(medo_slist_clear(h) == 0 ? 1 : 0); }
        case BI_DICT_NEW: { char h[16]; if (medo_dict_new(h, sizeof(h)) != 0) return medomax_val_null(); return medomax_val_string(arena, h, strlen(h)); }
        case BI_DICT_SET:
        case BI_OBJ_SET: { if (argc < 3) return medomax_val_int(0); char h[16], k[32], v[64]; medomax_val_to_string(args[0], h, sizeof(h)); medomax_val_to_string(args[1], k, sizeof(k)); medomax_val_to_string(args[2], v, sizeof(v)); return medomax_val_int(medo_dict_set(h, k, v) == 0 ? 1 : 0); }
        case BI_DICT_GET:
        case BI_OBJ_GET: { if (argc < 2) return medomax_val_string(arena, "", 0); char h[16], k[32], v[64] = ""; medomax_val_to_string(args[0], h, sizeof(h)); medomax_val_to_string(args[1], k, sizeof(k)); medo_dict_get(h, k, v, sizeof(v)); return medomax_val_string(arena, v, strlen(v)); }
        case BI_DICT_HAS:
        case BI_OBJ_HAS: { if (argc < 2) return medomax_val_bool(false); char h[16], k[32]; medomax_val_to_string(args[0], h, sizeof(h)); medomax_val_to_string(args[1], k, sizeof(k)); return medomax_val_bool(medo_dict_has(h, k) != 0); }
        case BI_DICT_DEL: { if (argc < 2) return medomax_val_int(0); char h[16], k[32]; medomax_val_to_string(args[0], h, sizeof(h)); medomax_val_to_string(args[1], k, sizeof(k)); return medomax_val_int(medo_dict_del(h, k)); }
        case BI_DICT_KEYS: { if (argc < 1) return medomax_val_null(); char h[16], lh[16]; medomax_val_to_string(args[0], h, sizeof(h)); if (medo_dict_keys(h, lh, sizeof(lh)) != 0) return medomax_val_null(); return medomax_val_string(arena, lh, strlen(lh)); }
        case BI_DICT_LEN: { if (argc < 1) return medomax_val_int(0); char h[16]; medomax_val_to_string(args[0], h, sizeof(h)); return medomax_val_int(medo_dict_len(h)); }
        case BI_CLASS_NEW: { char nm[24] = "Object", h[16]; if (argc >= 1) medomax_val_to_string(args[0], nm, sizeof(nm)); if (medo_class_new(nm, h, sizeof(h)) != 0) return medomax_val_null(); return medomax_val_string(arena, h, strlen(h)); }
        case BI_OBJ_NEW: { if (argc < 1) return medomax_val_null(); char ch[16], oh[16]; medomax_val_to_string(args[0], ch, sizeof(ch)); if (medo_obj_new(ch, oh, sizeof(oh)) != 0) return medomax_val_null(); return medomax_val_string(arena, oh, strlen(oh)); }
        case BI_OBJ_CLASS: { if (argc < 1) return medomax_val_string(arena, "", 0); char h[16], nm[24] = ""; medomax_val_to_string(args[0], h, sizeof(h)); medo_obj_class(h, nm, sizeof(nm)); return medomax_val_string(arena, nm, strlen(nm)); }
        case BI_JSON_ENCODE: { if (argc < 1) return medomax_val_string(arena, "null", 4); char in[64], out[256] = ""; medomax_val_to_string(args[0], in, sizeof(in)); medo_json_encode(in, out, sizeof(out)); return medomax_val_string(arena, out, strlen(out)); }
        case BI_JSON_DECODE: { if (argc < 1) return medomax_val_null(); char in[256], out[64] = ""; medomax_val_to_string(args[0], in, sizeof(in)); if (medo_json_decode(in, out, sizeof(out)) != 0) return medomax_val_null(); return medomax_val_string(arena, out, strlen(out)); }
        case BI_JSON_GET: { if (argc < 2) return medomax_val_string(arena, "", 0); char js[256], p[64], out[64] = ""; medomax_val_to_string(args[0], js, sizeof(js)); medomax_val_to_string(args[1], p, sizeof(p)); medo_json_get(js, p, out, sizeof(out)); return medomax_val_string(arena, out, strlen(out)); }
        case BI_URL_ENCODE: { if (argc < 1) return medomax_val_string(arena, "", 0); char in[64], out[192] = ""; medomax_val_to_string(args[0], in, sizeof(in)); medo_url_encode(in, out, sizeof(out)); return medomax_val_string(arena, out, strlen(out)); }
        case BI_LAST_ERROR: { const char *e = medo_err_get(); return medomax_val_string(arena, e, strlen(e)); }
        case BI_CLEAR_ERROR: medo_err_clear(); return medomax_val_null();
        case BI_THROW_ERR: { char msg[64] = "error"; if (argc >= 1) medomax_val_to_string(args[0], msg, sizeof(msg)); medo_err_set(msg); return medomax_val_null(); }
        case BI_IS_ERROR: return medomax_val_bool(medo_err_has() != 0);
        case BI_MESH_INIT: {
            if (argc < 2) return medomax_val_int(-1);
            char rs[20]; medomax_val_to_string(args[0], rs, sizeof(rs));
            medo_mesh_role_t role = (strcmp(rs, "sys_ruler") == 0) ? MESH_ROLE_SYSTEM_RULER :
                                    (strcmp(rs, "ruler") == 0) ? MESH_ROLE_RULER :
                                    (strcmp(rs, "worker") == 0) ? MESH_ROLE_WORKER : MESH_ROLE_PEER;
            return medomax_val_int(medo_mesh_init(role, (uint8_t)medomax_val_as_int(args[1])));
        }
        case BI_MESH_MODE: {
            if (argc < 1) return medomax_val_int(-1);
            char ms[16]; medomax_val_to_string(args[0], ms, sizeof(ms));
            medo_mesh_transport_t t = (strcmp(ms, "espnow") == 0) ? MESH_TRANSPORT_ESPNOW :
                                      (strcmp(ms, "uart") == 0) ? MESH_TRANSPORT_UART : MESH_TRANSPORT_BOTH;
            return medomax_val_int(medo_mesh_set_transport(t));
        }
        case BI_MESH_SET: {
            if (argc < 2) return medomax_val_int(-1);
            char k[MEDO_MESH_KEY_LEN], v[MEDO_MESH_VAL_LEN];
            medomax_val_to_string(args[0], k, sizeof(k)); medomax_val_to_string(args[1], v, sizeof(v));
            uint8_t dst = (argc >= 3) ? (uint8_t)medomax_val_as_int(args[2]) : MEDO_MESH_BROADCAST;
            return medomax_val_int(medo_mesh_set_var(k, v, dst));
        }
        case BI_MESH_GET: {
            if (argc < 1) return medomax_val_string(arena, "", 0);
            char k[MEDO_MESH_KEY_LEN], v[MEDO_MESH_VAL_LEN] = "";
            medomax_val_to_string(args[0], k, sizeof(k)); medo_mesh_get_var(k, v, sizeof(v));
            return medomax_val_string(arena, v, strlen(v));
        }
        case BI_MESH_CALL: {
            if (argc < 2) return medomax_val_int(-1);
            char fn[MEDO_MESH_KEY_LEN], arg[MEDO_MESH_VAL_LEN] = "";
            medomax_val_to_string(args[1], fn, sizeof(fn)); if (argc >= 3) medomax_val_to_string(args[2], arg, sizeof(arg));
            return medomax_val_int(medo_mesh_call_func((uint8_t)medomax_val_as_int(args[0]), fn, arg));
        }
        case BI_MESH_TRIGGER: {
            if (argc < 2) return medomax_val_int(-1);
            char ev[MEDO_MESH_KEY_LEN], pl[MEDO_MESH_VAL_LEN] = "";
            medomax_val_to_string(args[1], ev, sizeof(ev)); if (argc >= 3) medomax_val_to_string(args[2], pl, sizeof(pl));
            return medomax_val_int(medo_mesh_trigger((uint8_t)medomax_val_as_int(args[0]), ev, pl));
        }
        case BI_MESH_PEERS: return medomax_val_int(medo_mesh_peer_count());
        case BI_MESH_NODE_ID: return medomax_val_int(medo_mesh_get_node_id());
        case BI_MESH_RAM_ALLOC: {
            if (argc < 3) return medomax_val_int(-1);
            char slot[MEDO_MESH_KEY_LEN]; medomax_val_to_string(args[1], slot, sizeof(slot));
            return medomax_val_int(medo_mesh_ram_alloc((uint8_t)medomax_val_as_int(args[0]), slot, (uint32_t)medomax_val_as_int(args[2])));
        }
        case BI_MESH_RAM_WRITE: {
            if (argc < 3) return medomax_val_int(-1);
            char slot[MEDO_MESH_KEY_LEN], data[MEDO_MESH_VAL_LEN];
            medomax_val_to_string(args[1], slot, sizeof(slot)); medomax_val_to_string(args[2], data, sizeof(data));
            return medomax_val_int(medo_mesh_ram_write((uint8_t)medomax_val_as_int(args[0]), slot, data));
        }
        case BI_MESH_RAM_READ: {
            if (argc < 2) return medomax_val_int(-1);
            char slot[MEDO_MESH_KEY_LEN]; medomax_val_to_string(args[1], slot, sizeof(slot));
            return medomax_val_int(medo_mesh_ram_read((uint8_t)medomax_val_as_int(args[0]), slot));
        }
        case BI_MESH_RAM_FREE: {
            if (argc < 2) return medomax_val_int(-1);
            char slot[MEDO_MESH_KEY_LEN]; medomax_val_to_string(args[1], slot, sizeof(slot));
            return medomax_val_int(medo_mesh_ram_free((uint8_t)medomax_val_as_int(args[0]), slot));
        }
        case BI_MESH_JOB: {
            if (argc < 2) return medomax_val_int(-1);
            char op[MEDO_MESH_KEY_LEN], pl[MEDO_MESH_VAL_LEN] = "";
            medomax_val_to_string(args[1], op, sizeof(op)); if (argc >= 3) medomax_val_to_string(args[2], pl, sizeof(pl));
            return medomax_val_int(medo_mesh_job_submit((uint8_t)medomax_val_as_int(args[0]), op, pl));
        }
        case BI_MESH_BEST_WORKER: return medomax_val_int(medo_mesh_pick_best_worker());
        case BI_MESH_SET_PSK: {
            if (argc < 1) return medomax_val_int(medo_mesh_set_psk(""));
            char psk[33]; medomax_val_to_string(args[0], psk, sizeof(psk));
            return medomax_val_int(medo_mesh_set_psk(psk));
        }
        case BI_EXT_RAM_INIT: {
            if (argc < 1) return medomax_val_int(-1);
            char ms[16]; medomax_val_to_string(args[0], ms, sizeof(ms));
            ext_ram_mode_t m = (strcmp(ms, "psram") == 0) ? EXT_RAM_PSRAM :
                               (strcmp(ms, "fpga_spi") == 0) ? EXT_RAM_FPGA_SPI :
                               (strcmp(ms, "fpga_uart") == 0) ? EXT_RAM_FPGA_UART : EXT_RAM_NONE;
            int port = (argc >= 2) ? (int)medomax_val_as_int(args[1]) : 1;
            return medomax_val_int(ext_ram_init(m, port));
        }
        case BI_EXT_RAM_INFO: {
            char buf[48];
            snprintf(buf, sizeof(buf), "%s:%lu", ext_ram_mode_name(), (unsigned long)ext_ram_total_bytes());
            return medomax_val_string(arena, buf, strlen(buf));
        }
        case BI_EXT_RAM_WRITE: {
            if (argc < 2) return medomax_val_int(-1);
            char data[EXT_RAM_MAX_XFER + 1]; medomax_val_to_string(args[1], data, sizeof(data));
            return medomax_val_int(ext_ram_write((uint32_t)medomax_val_as_int(args[0]), (const uint8_t *)data, (uint16_t)strlen(data)));
        }
        case BI_EXT_RAM_READ: {
            if (argc < 2) return medomax_val_string(arena, "", 0);
            int len = (int)medomax_val_as_int(args[1]);
            if (len <= 0) return medomax_val_string(arena, "", 0);
            if (len > (int)EXT_RAM_MAX_XFER) len = (int)EXT_RAM_MAX_XFER;
            char buf[EXT_RAM_MAX_XFER + 1];
            int got = ext_ram_read((uint32_t)medomax_val_as_int(args[0]), (uint8_t *)buf, (uint16_t)len);
            if (got < 0) return medomax_val_string(arena, "", 0);
            buf[got] = '\0';
            return medomax_val_string(arena, buf, (size_t)got);
        }
        case BI_MCP_TOOL: {
            if (argc < 3) return medomax_val_int(-1);
            char name[MCP_TOOL_NAME_LEN], desc[MCP_TOOL_DESC_LEN], code[MCP_TOOL_CODE_LEN];
            medomax_val_to_string(args[0], name, sizeof(name));
            medomax_val_to_string(args[1], desc, sizeof(desc));
            medomax_val_to_string(args[2], code, sizeof(code));
            return medomax_val_int(mcp_reg_add(name, desc, code));
        }
        case BI_MCP_TOGGLE: {
            if (argc < 2) return medomax_val_int(-1);
            char name[MCP_TOOL_NAME_LEN]; medomax_val_to_string(args[0], name, sizeof(name));
            bool on = (medomax_val_truthy(args[1]) != 0);
            return medomax_val_int(mcp_reg_set_enabled(name, on));
        }
        case BI_MCP_ENABLED: {
            if (argc < 1) return medomax_val_bool(false);
            char name[MCP_TOOL_NAME_LEN]; medomax_val_to_string(args[0], name, sizeof(name));
            return medomax_val_bool(mcp_reg_is_enabled(name));
        }
        default:
            return medomax_val_null();
    }
}

static inline medomax_value_t exec_binary_fast(uint8_t op, medomax_value_t a, medomax_value_t b) {
    /* Unboxed int32_t fast path — skips medomax_val_as_int() type switching */
    int32_t ia, ib;
    if (a.type == MEDOMAX_INT && b.type == MEDOMAX_INT) {
        ia = a.as.i;
        ib = b.as.i;
    } else {
        ia = medomax_val_as_int(a);
        ib = medomax_val_as_int(b);
    }
    switch (op) {
        case OP_ADD:    return medomax_val_int(ia + ib);
        case OP_SUB:    return medomax_val_int(ia - ib);
        case OP_MUL:    return medomax_val_int(ia * ib);
        case OP_DIV:    return medomax_val_int(ib == 0 ? 0 : ia / ib);
        case OP_MOD:    return medomax_val_int(ib == 0 ? 0 : ia % ib);
        case OP_POW:    { int32_t p = 1; while (ib-- > 0) p *= ia; return medomax_val_int(p); }
        case OP_BITAND: return medomax_val_int(ia & ib);
        case OP_BITOR:  return medomax_val_int(ia | ib);
        case OP_LSHIFT: return medomax_val_int(ia << ib);
        case OP_RSHIFT: return medomax_val_int(ia >> ib);
        case OP_EQ:     return medomax_val_bool(medomax_val_equal(a, b));
        case OP_NE:     return medomax_val_bool(!medomax_val_equal(a, b));
        case OP_LT:     return medomax_val_bool(ia < ib);
        case OP_GT:     return medomax_val_bool(ia > ib);
        case OP_LE:     return medomax_val_bool(ia <= ib);
        case OP_GE:     return medomax_val_bool(ia >= ib);
        default:        return medomax_val_null();
    }
}

bool medomax_vm_exec(medomax_node_t *root, medomax_arena_t *arena,
                     medomax_value_t *out_result) {
    (void)medomax_jit_available(); /* Linked hook for optional on-device JIT */

    mmx_compiler_t *c = (mmx_compiler_t *)medomax_arena_alloc(arena, sizeof(mmx_compiler_t));
    if (!c) return false;
    memset(c, 0, sizeof(*c));
    c->loop_depth = -1;
    c->ok = true;

    compile_node(c, root, arena, true);
    emit(c, OP_HALT, 0, 0);
    if (!c->ok) return false;

    medomax_value_t stack[MMX_STACK_SIZE];
    medomax_value_t vars[MMX_MAX_VARS];
    mmx_frame_t frames[MMX_MAX_FRAMES];
    memset(vars, 0, sizeof(vars));
    int sp = 0;
    int fp = 0;
    int ip = 0;
    mmx_inst_t inst;

#if defined(__GNUC__) && !defined(__STRICT_ANSI__)
    /* Computed-goto threaded dispatch for lower branch-miss overhead on Xtensa LX6 */
    static const void *dispatch[OP_COUNT] = {
        [OP_CONST]        = &&L_CONST,
        [OP_NULL]         = &&L_NULL,
        [OP_BOOL]         = &&L_BOOL,
        [OP_LOAD_VAR]     = &&L_LOAD_VAR,
        [OP_STORE_VAR]    = &&L_STORE_VAR,
        [OP_POP]          = &&L_POP,
        [OP_ADD]          = &&L_BIN,
        [OP_SUB]          = &&L_BIN,
        [OP_MUL]          = &&L_BIN,
        [OP_DIV]          = &&L_BIN,
        [OP_MOD]          = &&L_BIN,
        [OP_POW]          = &&L_BIN,
        [OP_BITAND]       = &&L_BIN,
        [OP_BITOR]        = &&L_BIN,
        [OP_LSHIFT]       = &&L_BIN,
        [OP_RSHIFT]       = &&L_BIN,
        [OP_EQ]           = &&L_BIN,
        [OP_NE]           = &&L_BIN,
        [OP_LT]           = &&L_BIN,
        [OP_GT]           = &&L_BIN,
        [OP_LE]           = &&L_BIN,
        [OP_GE]           = &&L_BIN,
        [OP_NEG]          = &&L_NEG,
        [OP_NOT]          = &&L_NOT,
        [OP_ADD_VAR_IMM]  = &&L_ADD_VAR_IMM,
        [OP_SUB_VAR_IMM]  = &&L_SUB_VAR_IMM,
        [OP_LT_VAR_IMM]   = &&L_LT_VAR_IMM,
        [OP_LE_VAR_IMM]   = &&L_LE_VAR_IMM,
        [OP_GT_VAR_IMM]   = &&L_GT_VAR_IMM,
        [OP_JMP]          = &&L_JMP,
        [OP_JMP_IF_FALSE] = &&L_JMP_IF_FALSE,
        [OP_CALL]         = &&L_CALL,
        [OP_RET]          = &&L_RET,
        [OP_PRINT]        = &&L_PRINT,
        [OP_CALL_BUILTIN] = &&L_CALL_BUILTIN,
        [OP_HALT]         = &&L_HALT,
    };

#define DISPATCH() do { \
    if (medos_ring2_should_stop() || ip >= c->code_len) goto L_HALT; \
    inst = c->code[ip++]; \
    goto *dispatch[inst.op]; \
} while (0)

    DISPATCH();

L_CONST:
    if (sp < MMX_STACK_SIZE) stack[sp++] = c->consts[inst.arg];
    DISPATCH();
L_NULL:
    if (sp < MMX_STACK_SIZE) stack[sp++] = medomax_val_null();
    DISPATCH();
L_BOOL:
    if (sp < MMX_STACK_SIZE) stack[sp++] = medomax_val_bool(inst.arg != 0);
    DISPATCH();
L_LOAD_VAR:
    if (sp < MMX_STACK_SIZE) stack[sp++] = vars[inst.arg];
    DISPATCH();
L_STORE_VAR:
    if (sp > 0) vars[inst.arg] = stack[sp - 1];
    DISPATCH();
L_POP:
    if (sp > 0) sp--;
    DISPATCH();
L_BIN:
    if (sp >= 2) {
        medomax_value_t b = stack[--sp];
        medomax_value_t a = stack[--sp];
        stack[sp++] = exec_binary_fast(inst.op, a, b);
    }
    DISPATCH();
L_NEG:
    if (sp > 0) stack[sp - 1] = medomax_val_int(-medomax_val_as_int(stack[sp - 1]));
    DISPATCH();
L_NOT:
    if (sp > 0) stack[sp - 1] = medomax_val_bool(!medomax_val_truthy(stack[sp - 1]));
    DISPATCH();
L_ADD_VAR_IMM:
    if (sp < MMX_STACK_SIZE) stack[sp++] = medomax_val_int(medomax_val_as_int(vars[inst.aux]) + (int32_t)inst.arg);
    DISPATCH();
L_SUB_VAR_IMM:
    if (sp < MMX_STACK_SIZE) stack[sp++] = medomax_val_int(medomax_val_as_int(vars[inst.aux]) - (int32_t)inst.arg);
    DISPATCH();
L_LT_VAR_IMM:
    if (sp < MMX_STACK_SIZE) stack[sp++] = medomax_val_bool(medomax_val_as_int(vars[inst.aux]) < (int32_t)inst.arg);
    DISPATCH();
L_LE_VAR_IMM:
    if (sp < MMX_STACK_SIZE) stack[sp++] = medomax_val_bool(medomax_val_as_int(vars[inst.aux]) <= (int32_t)inst.arg);
    DISPATCH();
L_GT_VAR_IMM:
    if (sp < MMX_STACK_SIZE) stack[sp++] = medomax_val_bool(medomax_val_as_int(vars[inst.aux]) > (int32_t)inst.arg);
    DISPATCH();
L_JMP:
    ip = inst.arg;
    DISPATCH();
L_JMP_IF_FALSE:
    if (sp > 0 && !medomax_val_truthy(stack[--sp])) ip = inst.arg;
    DISPATCH();
L_CALL: {
    if (fp >= MMX_MAX_FRAMES || inst.arg < 0 || inst.arg >= c->func_len) goto L_HALT;
    mmx_func_info_t *fi = &c->funcs[inst.arg];
    int argc = inst.aux;
    for (int i = argc - 1; i >= 0; i--) {
        medomax_value_t arg = (sp > 0) ? stack[--sp] : medomax_val_null();
        if (i < fi->param_count) vars[fi->param_slots[i]] = arg;
    }
    frames[fp++].ret_ip = (int16_t)ip;
    ip = fi->entry_ip;
    DISPATCH();
}
L_RET:
    if (fp > 0) ip = frames[--fp].ret_ip;
    else goto L_HALT;
    DISPATCH();
L_PRINT:
    if (sp > 0) {
        char buf[160];
        medomax_val_to_string(stack[--sp], buf, sizeof(buf));
        syscall_args_t sc = { .id = SYSCALL_LOG, .data_in = buf };
        medos_syscall(&sc);
    }
    DISPATCH();
L_CALL_BUILTIN: {
    int argc = inst.aux;
    medomax_value_t args[8];
    for (int i = argc - 1; i >= 0; i--) {
        medomax_value_t v = (sp > 0) ? stack[--sp] : medomax_val_null();
        if (i < 8) args[i] = v;
    }
    if (argc > 8) argc = 8;
    if (sp < MMX_STACK_SIZE) stack[sp++] = exec_builtin((mmx_builtin_t)inst.arg, args, argc, arena);
    DISPATCH();
}
L_HALT:
#undef DISPATCH
#else
    while (!medos_ring2_should_stop() && ip < c->code_len) {
        inst = c->code[ip++];
        switch (inst.op) {
            case OP_CONST: if (sp < MMX_STACK_SIZE) stack[sp++] = c->consts[inst.arg]; break;
            case OP_NULL:  if (sp < MMX_STACK_SIZE) stack[sp++] = medomax_val_null(); break;
            case OP_BOOL:  if (sp < MMX_STACK_SIZE) stack[sp++] = medomax_val_bool(inst.arg != 0); break;
            case OP_LOAD_VAR: if (sp < MMX_STACK_SIZE) stack[sp++] = vars[inst.arg]; break;
            case OP_STORE_VAR: if (sp > 0) vars[inst.arg] = stack[sp - 1]; break;
            case OP_POP: if (sp > 0) sp--; break;
            case OP_ADD: case OP_SUB: case OP_MUL: case OP_DIV: case OP_MOD: case OP_POW:
            case OP_BITAND: case OP_BITOR: case OP_LSHIFT: case OP_RSHIFT:
            case OP_EQ: case OP_NE: case OP_LT: case OP_GT: case OP_LE: case OP_GE:
                if (sp >= 2) {
                    medomax_value_t b = stack[--sp];
                    medomax_value_t a = stack[--sp];
                    stack[sp++] = exec_binary_fast(inst.op, a, b);
                }
                break;
            case OP_NEG: if (sp > 0) stack[sp - 1] = medomax_val_int(-medomax_val_as_int(stack[sp - 1])); break;
            case OP_NOT: if (sp > 0) stack[sp - 1] = medomax_val_bool(!medomax_val_truthy(stack[sp - 1])); break;
            case OP_ADD_VAR_IMM: if (sp < MMX_STACK_SIZE) stack[sp++] = medomax_val_int(medomax_val_as_int(vars[inst.aux]) + (int32_t)inst.arg); break;
            case OP_SUB_VAR_IMM: if (sp < MMX_STACK_SIZE) stack[sp++] = medomax_val_int(medomax_val_as_int(vars[inst.aux]) - (int32_t)inst.arg); break;
            case OP_LT_VAR_IMM:  if (sp < MMX_STACK_SIZE) stack[sp++] = medomax_val_bool(medomax_val_as_int(vars[inst.aux]) < (int32_t)inst.arg); break;
            case OP_LE_VAR_IMM:  if (sp < MMX_STACK_SIZE) stack[sp++] = medomax_val_bool(medomax_val_as_int(vars[inst.aux]) <= (int32_t)inst.arg); break;
            case OP_GT_VAR_IMM:  if (sp < MMX_STACK_SIZE) stack[sp++] = medomax_val_bool(medomax_val_as_int(vars[inst.aux]) > (int32_t)inst.arg); break;
            case OP_JMP: ip = inst.arg; break;
            case OP_JMP_IF_FALSE: if (sp > 0 && !medomax_val_truthy(stack[--sp])) ip = inst.arg; break;
            case OP_CALL: {
                if (fp >= MMX_MAX_FRAMES || inst.arg < 0 || inst.arg >= c->func_len) { ip = c->code_len; break; }
                mmx_func_info_t *fi = &c->funcs[inst.arg];
                int argc = inst.aux;
                for (int i = argc - 1; i >= 0; i--) {
                    medomax_value_t arg = (sp > 0) ? stack[--sp] : medomax_val_null();
                    if (i < fi->param_count) vars[fi->param_slots[i]] = arg;
                }
                frames[fp++].ret_ip = (int16_t)ip;
                ip = fi->entry_ip;
                break;
            }
            case OP_RET: if (fp > 0) ip = frames[--fp].ret_ip; else ip = c->code_len; break;
            case OP_PRINT:
                if (sp > 0) {
                    char buf[160];
                    medomax_val_to_string(stack[--sp], buf, sizeof(buf));
                    syscall_args_t sc = { .id = SYSCALL_LOG, .data_in = buf };
                    medos_syscall(&sc);
                }
                break;
            case OP_CALL_BUILTIN: {
                int argc = inst.aux;
                medomax_value_t args[8];
                for (int i = argc - 1; i >= 0; i--) {
                    medomax_value_t v = (sp > 0) ? stack[--sp] : medomax_val_null();
                    if (i < 8) args[i] = v;
                }
                if (argc > 8) argc = 8;
                if (sp < MMX_STACK_SIZE) stack[sp++] = exec_builtin((mmx_builtin_t)inst.arg, args, argc, arena);
                break;
            }
            case OP_HALT: default: ip = c->code_len; break;
        }
    }
#endif

    if (out_result) *out_result = (sp > 0) ? stack[sp - 1] : medomax_val_null();
    return true;
}
