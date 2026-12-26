#include "medo_builtins.h"
#include "kernel.h"
#include "driver/gpio.h"
#include <string.h>
#include <stdio.h>

static medo_value_t builtin_tal3(medo_value_t *args, int argc, medo_arena_t *arena) {
    (void)arena;
    if (argc >= 1) {
        char buf[160];
        medo_val_to_string(args[0], buf, sizeof(buf));
        syscall_args_t sc = { .id = SYSCALL_LOG, .data_in = buf };
        medos_syscall(&sc);
    }
    return medo_val_null();
}

static medo_value_t builtin_pin_mode(medo_value_t *args, int argc, medo_arena_t *arena) {
    (void)arena;
    if (argc < 2) return medo_val_null();
    int pin = medo_val_as_int(args[0]);
    char mode_str[8];
    medo_val_to_string(args[1], mode_str, sizeof(mode_str));
    gpio_mode_t mode = (strcmp(mode_str, "out") == 0) ? GPIO_MODE_OUTPUT : GPIO_MODE_INPUT;
    syscall_args_t sc = { .id = SYSCALL_PIN_MODE, .arg0 = (uint32_t)pin, .arg1 = (uint32_t)mode };
    return medo_val_int(medos_syscall(&sc));
}

static medo_value_t builtin_pin_write(medo_value_t *args, int argc, medo_arena_t *arena) {
    (void)arena;
    if (argc < 2) return medo_val_null();
    syscall_args_t sc = { .id = SYSCALL_PIN_WRITE, .arg0 = (uint32_t)medo_val_as_int(args[0]), .arg1 = (uint32_t)medo_val_as_int(args[1]) };
    return medo_val_int(medos_syscall(&sc));
}

static medo_value_t builtin_pin_read(medo_value_t *args, int argc, medo_arena_t *arena) {
    (void)arena;
    if (argc < 1) return medo_val_null();
    syscall_args_t sc = { .id = SYSCALL_PIN_READ, .arg0 = (uint32_t)medo_val_as_int(args[0]) };
    return medo_val_int(medos_syscall(&sc));
}

static medo_value_t builtin_pwm(medo_value_t *args, int argc, medo_arena_t *arena) {
    (void)arena;
    if (argc < 2) return medo_val_null();
    syscall_args_t sc = {
        .id = SYSCALL_PWM_SET,
        .arg0 = (uint32_t)medo_val_as_int(args[0]),
        .arg1 = (uint32_t)medo_val_as_int(args[1]),
        .arg2 = (argc > 2) ? (uint32_t)medo_val_as_int(args[2]) : 0u,
    };
    return medo_val_int(medos_syscall(&sc));
}

static medo_value_t builtin_wait(medo_value_t *args, int argc, medo_arena_t *arena) {
    (void)arena;
    if (argc < 1) return medo_val_null();
    syscall_args_t sc = { .id = SYSCALL_DELAY_MS, .arg0 = (uint32_t)medo_val_as_int(args[0]) };
    medos_syscall(&sc);
    return medo_val_null();
}

static medo_value_t builtin_millis(medo_value_t *args, int argc, medo_arena_t *arena) {
    (void)args; (void)argc; (void)arena;
    syscall_args_t sc = { .id = SYSCALL_MILLIS };
    return medo_val_int(medos_syscall(&sc));
}

static medo_value_t builtin_mem(medo_value_t *args, int argc, medo_arena_t *arena) {
    (void)args; (void)argc;
    uint32_t info[2] = {0, 0};
    syscall_args_t sc = { .id = SYSCALL_MEM_INFO, .data_out = info, .data_len = sizeof(info) };
    medos_syscall(&sc);
    medo_value_t objval = medo_val_object(arena, "specs");
    if (objval.type != MEDO_OBJECT) return medo_val_null();
    medo_object_set(arena, objval.as.obj, "used", medo_val_int((int32_t)info[0]));
    medo_object_set(arena, objval.as.obj, "free", medo_val_int((int32_t)info[1]));
    return objval;
}

static medo_value_t builtin_uart_read(medo_value_t *args, int argc, medo_arena_t *arena) {
    if (argc < 1) return medo_val_null();
    int port = medo_val_as_int(args[0]);
    int timeout_ms = (argc > 1) ? medo_val_as_int(args[1]) : 100;
    char buf[128];
    syscall_args_t sc = {
        .id = SYSCALL_UART_READ,
        .arg0 = (uint32_t)port,
        .arg1 = (uint32_t)timeout_ms,
        .data_out = buf,
        .data_len = sizeof(buf) - 1,
    };
    int n = medos_syscall(&sc);
    if (n <= 0) return medo_val_null();
    buf[n] = '\0';
    return medo_val_string(arena, buf, (size_t)n);
}

static medo_value_t builtin_uart_write(medo_value_t *args, int argc, medo_arena_t *arena) {
    (void)arena;
    if (argc < 2) return medo_val_int(-1);
    char str[160];
    medo_val_to_string(args[1], str, sizeof(str));
    syscall_args_t sc = {
        .id = SYSCALL_UART_WRITE,
        .arg0 = (uint32_t)medo_val_as_int(args[0]),
        .data_in = str,
        .data_len = strlen(str),
    };
    return medo_val_int(medos_syscall(&sc));
}

/* ── Systems & Math builtins for complex Medo programs ── */
static medo_value_t builtin_abs(medo_value_t *args, int argc, medo_arena_t *arena) {
    (void)arena;
    if (argc < 1) return medo_val_int(0);
    int32_t v = medo_val_as_int(args[0]);
    return medo_val_int(v < 0 ? -v : v);
}

static medo_value_t builtin_min(medo_value_t *args, int argc, medo_arena_t *arena) {
    (void)arena;
    if (argc < 2) return medo_val_int(0);
    int32_t a = medo_val_as_int(args[0]), b = medo_val_as_int(args[1]);
    return medo_val_int(a < b ? a : b);
}

static medo_value_t builtin_max(medo_value_t *args, int argc, medo_arena_t *arena) {
    (void)arena;
    if (argc < 2) return medo_val_int(0);
    int32_t a = medo_val_as_int(args[0]), b = medo_val_as_int(args[1]);
    return medo_val_int(a > b ? a : b);
}

static medo_value_t builtin_clamp(medo_value_t *args, int argc, medo_arena_t *arena) {
    (void)arena;
    if (argc < 3) return medo_val_int(0);
    int32_t v = medo_val_as_int(args[0]), lo = medo_val_as_int(args[1]), hi = medo_val_as_int(args[2]);
    if (v < lo) v = lo;
    if (v > hi) v = hi;
    return medo_val_int(v);
}

static medo_value_t builtin_map_range(medo_value_t *args, int argc, medo_arena_t *arena) {
    (void)arena;
    if (argc < 5) return medo_val_int(0);
    int32_t x = medo_val_as_int(args[0]);
    int32_t in_min = medo_val_as_int(args[1]), in_max = medo_val_as_int(args[2]);
    int32_t out_min = medo_val_as_int(args[3]), out_max = medo_val_as_int(args[4]);
    int32_t denom = in_max - in_min;
    if (denom == 0) return medo_val_int(out_min);
    return medo_val_int((x - in_min) * (out_max - out_min) / denom + out_min);
}

static medo_value_t builtin_list_new(medo_value_t *args, int argc, medo_arena_t *arena) {
    uint16_t cap = (argc > 0) ? (uint16_t)medo_val_as_int(args[0]) : 8;
    return medo_val_list(arena, cap);
}

static medo_value_t builtin_list_push(medo_value_t *args, int argc, medo_arena_t *arena) {
    if (argc < 2 || args[0].type != MEDO_LIST) return medo_val_bool(false);
    return medo_val_bool(medo_list_push(arena, args[0].as.list, args[1]));
}

static medo_value_t builtin_list_get(medo_value_t *args, int argc, medo_arena_t *arena) {
    (void)arena;
    if (argc < 2 || args[0].type != MEDO_LIST) return medo_val_null();
    return medo_list_get(args[0].as.list, medo_val_as_int(args[1]));
}

static medo_value_t builtin_list_set(medo_value_t *args, int argc, medo_arena_t *arena) {
    (void)arena;
    if (argc < 3 || args[0].type != MEDO_LIST) return medo_val_bool(false);
    return medo_val_bool(medo_list_set(args[0].as.list, medo_val_as_int(args[1]), args[2]));
}

static medo_value_t builtin_list_len(medo_value_t *args, int argc, medo_arena_t *arena) {
    (void)arena;
    if (argc < 1) return medo_val_int(0);
    if (args[0].type == MEDO_LIST && args[0].as.list) return medo_val_int((int32_t)args[0].as.list->len);
    if (args[0].type == MEDO_STRING && args[0].as.s) return medo_val_int((int32_t)strlen(args[0].as.s));
    return medo_val_int(0);
}

static medo_value_t builtin_fs_read(medo_value_t *args, int argc, medo_arena_t *arena) {
    if (argc < 1) return medo_val_null();
    char path[MEDOS_MAX_PATH];
    medo_val_to_string(args[0], path, sizeof(path));
    char buf[256];
    syscall_args_t sc = { .id = SYSCALL_FS_READ, .data_in = path, .data_out = buf, .data_len = sizeof(buf) };
    int32_t n = medos_syscall(&sc);
    if (n < 0) return medo_val_null();
    return medo_val_string(arena, buf, (size_t)n);
}

static medo_value_t builtin_fs_write(medo_value_t *args, int argc, medo_arena_t *arena) {
    (void)arena;
    if (argc < 2) return medo_val_int(-1);
    char path[MEDOS_MAX_PATH];
    char data[256];
    medo_val_to_string(args[0], path, sizeof(path));
    medo_val_to_string(args[1], data, sizeof(data));
    syscall_args_t sc = { .id = SYSCALL_FS_WRITE, .data_in = path, .data_out = data, .data_len = strlen(data) };
    return medo_val_int(medos_syscall(&sc));
}

/* ── Ring 0 Super-Builtins (native C hot loops for DSP, math & control) ── */
static medo_value_t builtin_list_sum(medo_value_t *args, int argc, medo_arena_t *arena) {
    (void)arena;
    if (argc < 1 || args[0].type != MEDO_LIST || !args[0].as.list) return medo_val_int(0);
    int32_t sum = 0;
    for (uint16_t i = 0; i < args[0].as.list->len; i++) {
        sum += medo_val_as_int(args[0].as.list->items[i]);
    }
    return medo_val_int(sum);
}

static medo_value_t builtin_list_avg(medo_value_t *args, int argc, medo_arena_t *arena) {
    (void)arena;
    if (argc < 1 || args[0].type != MEDO_LIST || !args[0].as.list || args[0].as.list->len == 0) {
        return medo_val_int(0);
    }
    int32_t sum = 0;
    for (uint16_t i = 0; i < args[0].as.list->len; i++) {
        sum += medo_val_as_int(args[0].as.list->items[i]);
    }
    return medo_val_int(sum / (int32_t)args[0].as.list->len);
}

static medo_value_t builtin_list_dot(medo_value_t *args, int argc, medo_arena_t *arena) {
    (void)arena;
    if (argc < 2 || args[0].type != MEDO_LIST || args[1].type != MEDO_LIST ||
        !args[0].as.list || !args[1].as.list) return medo_val_int(0);
    uint16_t n = args[0].as.list->len < args[1].as.list->len ? args[0].as.list->len : args[1].as.list->len;
    int32_t dot = 0;
    for (uint16_t i = 0; i < n; i++) {
        dot += medo_val_as_int(args[0].as.list->items[i]) * medo_val_as_int(args[1].as.list->items[i]);
    }
    return medo_val_int(dot);
}

static medo_value_t builtin_iir_filter(medo_value_t *args, int argc, medo_arena_t *arena) {
    (void)arena;
    if (argc < 3) return medo_val_int(0);
    int32_t prev = medo_val_as_int(args[0]);
    int32_t sample = medo_val_as_int(args[1]);
    int32_t alpha_pct = medo_val_as_int(args[2]); /* 0..100 */
    if (alpha_pct < 0) alpha_pct = 0;
    if (alpha_pct > 100) alpha_pct = 100;
    return medo_val_int(prev + (alpha_pct * (sample - prev)) / 100);
}

static medo_value_t builtin_pwm_ramp(medo_value_t *args, int argc, medo_arena_t *arena) {
    (void)arena;
    if (argc < 4) return medo_val_int(-1);
    int32_t ch = medo_val_as_int(args[0]);
    int32_t start_d = medo_val_as_int(args[1]);
    int32_t end_d = medo_val_as_int(args[2]);
    int32_t dur_ms = medo_val_as_int(args[3]);
    int32_t pin = (argc > 4) ? medo_val_as_int(args[4]) : 0;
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
    return medo_val_int(end_d);
}

/* pid_step(setpoint, measured, kp, ki, kd, state_list[integral, prev_err]) */
static medo_value_t builtin_pid_step(medo_value_t *args, int argc, medo_arena_t *arena) {
    (void)arena;
    if (argc < 5) return medo_val_int(0);
    int32_t err = medo_val_as_int(args[0]) - medo_val_as_int(args[1]);
    int32_t kp = medo_val_as_int(args[2]);
    int32_t ki = medo_val_as_int(args[3]);
    int32_t kd = medo_val_as_int(args[4]);
    int32_t integral = 0, prev_err = 0;
    medo_list_t *st = (argc > 5 && args[5].type == MEDO_LIST) ? args[5].as.list : NULL;
    if (st && st->len >= 2) {
        integral = medo_val_as_int(st->items[0]);
        prev_err = medo_val_as_int(st->items[1]);
    }
    integral += err;
    int32_t deriv = err - prev_err;
    if (st && st->len >= 2) {
        medo_list_set(st, 0, medo_val_int(integral));
        medo_list_set(st, 1, medo_val_int(err));
    }
    /* Scaled by 100 so integer scripts get 0.01 gain precision */
    return medo_val_int((kp * err + ki * integral + kd * deriv) / 100);
}

typedef struct {
    const char *name;
    medo_value_t (*func)(medo_value_t*, int, medo_arena_t*);
} builtin_entry;

static const builtin_entry builtins[] = {
    {"tal3",       builtin_tal3},
    {"pin_mode",   builtin_pin_mode},
    {"pin_write",  builtin_pin_write},
    {"pin_read",   builtin_pin_read},
    {"pwm",        builtin_pwm},
    {"wait",       builtin_wait},
    {"millis",     builtin_millis},
    {"mem",        builtin_mem},
    {"uart_read",  builtin_uart_read},
    {"uart_write", builtin_uart_write},
    {"abs",        builtin_abs},
    {"min",        builtin_min},
    {"max",        builtin_max},
    {"clamp",      builtin_clamp},
    {"map_range",  builtin_map_range},
    {"list_new",   builtin_list_new},
    {"list_push",  builtin_list_push},
    {"list_get",   builtin_list_get},
    {"list_set",   builtin_list_set},
    {"list_len",   builtin_list_len},
    {"list_sum",   builtin_list_sum},
    {"list_avg",   builtin_list_avg},
    {"list_dot",   builtin_list_dot},
    {"iir_filter", builtin_iir_filter},
    {"pwm_ramp",   builtin_pwm_ramp},
    {"pid_step",   builtin_pid_step},
    {"fs_read",    builtin_fs_read},
    {"fs_write",   builtin_fs_write},
    {NULL, NULL}
};

static medo_value_t make_builtin_func(medo_arena_t *a, const char *name, medo_value_t (*func)(medo_value_t*,int,medo_arena_t*)) {
    medo_func_t *fn = (medo_func_t *)medo_arena_alloc(a, sizeof(medo_func_t));
    if (!fn) return medo_val_null();
    fn->name = medo_arena_strdup(a, name, 0);
    fn->params = NULL;
    fn->param_count = 0;
    fn->body = NULL;
    fn->builtin_func = func;
    return medo_val_function(fn);
}

void medo_builtins_init(medo_env_t **env, medo_arena_t *arena) {
    for (int i = 0; builtins[i].name; i++) {
        medo_value_t v = make_builtin_func(arena, builtins[i].name, builtins[i].func);
        medo_env_t *new_e = (medo_env_t *)medo_arena_alloc(arena, sizeof(medo_env_t));
        if (!new_e) return;
        new_e->name = medo_arena_strdup(arena, builtins[i].name, 0);
        new_e->value = v;
        new_e->next = *env;
        new_e->parent = NULL;
        *env = new_e;
    }
}
