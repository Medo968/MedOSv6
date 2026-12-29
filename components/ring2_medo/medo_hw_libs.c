#include "medo_hw_libs.h"
#include "kernel.h"
#include <string.h>

static medo_value_t eval_field_value(medo_node_t *field_node, medo_env_t **env, medo_arena_t *arena) {
    if (field_node->kind != MEDO_NODE_VAR_DECL) return medo_val_null();
    return medo_eval(field_node->a, env, arena);
}

medo_value_t medo_hw_use(const char *libname, medo_node_list_t *fields,
                         medo_env_t **env, medo_arena_t *arena) {
    medo_value_t objval = medo_val_object(arena, libname);
    medo_object_t *obj = objval.as.obj;

    if (strcmp(libname, "arduino_nano") == 0) {
        medo_object_set(arena, obj, "rx", medo_val_int(16));
        medo_object_set(arena, obj, "tx", medo_val_int(17));
        medo_object_set(arena, obj, "d4", medo_val_int(4));
        medo_object_set(arena, obj, "d5", medo_val_int(5));
        medo_object_set(arena, obj, "d6", medo_val_int(6));
        medo_object_set(arena, obj, "d3", medo_val_int(3));
        medo_node_list_t *cur = fields;
        while (cur) {
            medo_node_t *field = cur->node;
            if (field->kind == MEDO_NODE_VAR_DECL) {
                medo_value_t val = eval_field_value(field, env, arena);
                medo_object_set(arena, obj, field->name, val);
            }
            cur = cur->next;
        }
    }
    else if (strcmp(libname, "l298n") == 0) {
        medo_object_set(arena, obj, "in1", medo_val_int(27));
        medo_object_set(arena, obj, "in2", medo_val_int(26));
        medo_object_set(arena, obj, "in3", medo_val_int(25));
        medo_object_set(arena, obj, "in4", medo_val_int(33));
        medo_object_set(arena, obj, "ena", medo_val_int(14));
        medo_object_set(arena, obj, "enb", medo_val_int(12));
        medo_node_list_t *cur = fields;
        while (cur) {
            medo_node_t *field = cur->node;
            if (field->kind == MEDO_NODE_VAR_DECL) {
                medo_value_t val = eval_field_value(field, env, arena);
                medo_object_set(arena, obj, field->name, val);
            }
            cur = cur->next;
        }
    }
    else if (strcmp(libname, "servo") == 0) {
        medo_object_set(arena, obj, "vertical", medo_val_int(18));
        medo_object_set(arena, obj, "horizontal", medo_val_int(19));
        medo_node_list_t *cur = fields;
        while (cur) {
            medo_node_t *field = cur->node;
            if (field->kind == MEDO_NODE_VAR_DECL) {
                medo_value_t val = eval_field_value(field, env, arena);
                medo_object_set(arena, obj, field->name, val);
            }
            cur = cur->next;
        }
    }
    else if (strcmp(libname, "specs") == 0) {
        medos_sys_info_t info;
        memset(&info, 0, sizeof(info));
        syscall_args_t sc = { .id = SYSCALL_SYS_INFO, .data_out = &info, .data_len = sizeof(info) };
        if (medos_syscall(&sc) == 0) {
            medo_object_set(arena, obj, "cpu_mhz",           medo_val_int((int32_t)info.cpu_mhz));
            medo_object_set(arena, obj, "cores",             medo_val_int((int32_t)info.cores));
            medo_object_set(arena, obj, "uptime_ms",         medo_val_int((int32_t)info.uptime_ms));
            medo_object_set(arena, obj, "ram_used",          medo_val_int((int32_t)info.ram_used));
            medo_object_set(arena, obj, "ram_free",          medo_val_int((int32_t)info.ram_free));
            medo_object_set(arena, obj, "ram_total",         medo_val_int((int32_t)info.ram_total));
            medo_object_set(arena, obj, "ram_min_free",      medo_val_int((int32_t)info.ram_min_free));
            medo_object_set(arena, obj, "ram_largest_block", medo_val_int((int32_t)info.ram_largest_block));
            medo_object_set(arena, obj, "dram_used",         medo_val_int((int32_t)info.dram_used));
            medo_object_set(arena, obj, "dram_free",         medo_val_int((int32_t)info.dram_free));
            medo_object_set(arena, obj, "dram_total",        medo_val_int((int32_t)info.dram_total));
            medo_object_set(arena, obj, "sram_used",         medo_val_int((int32_t)info.sram_used));
            medo_object_set(arena, obj, "sram_free",         medo_val_int((int32_t)info.sram_free));
            medo_object_set(arena, obj, "sram_total",        medo_val_int((int32_t)info.sram_total));
            medo_object_set(arena, obj, "psram_free",        medo_val_int((int32_t)info.psram_free));
            medo_object_set(arena, obj, "psram_total",       medo_val_int((int32_t)info.psram_total));
            medo_object_set(arena, obj, "storage_used",      medo_val_int((int32_t)info.storage_used));
            medo_object_set(arena, obj, "storage_free",      medo_val_int((int32_t)info.storage_free));
            medo_object_set(arena, obj, "storage_total",     medo_val_int((int32_t)info.storage_total));
            medo_object_set(arena, obj, "flash_size",        medo_val_int((int32_t)info.flash_size));
        }
    }

    env_set(env, libname, objval, arena);
    return objval;
}