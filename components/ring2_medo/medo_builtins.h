#pragma once
#include "medo_types.h"
#include "medo_eval.h"

typedef medo_value_t (*medo_builtin_fn_t)(medo_value_t*, int, medo_arena_t*);

/* Zero-allocation flash-table lookup for builtins (O(1)/fast scan, no arena cost) */
medo_builtin_fn_t medo_builtins_lookup(const char *name);

/* Kept for API compatibility — now zero-allocation when using flash lookup */
void medo_builtins_init(medo_env_t **env, medo_arena_t *arena);
