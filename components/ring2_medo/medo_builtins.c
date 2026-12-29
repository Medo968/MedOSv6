#include "medo_builtins.h"
#include "medo_stdlib.h"
#include "medo_mesh.h"
#include "ext_ram.h"
#include "mcp_registry.h"
#include "kernel.h"
#include "driver/gpio.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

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

static medo_value_t builtin_str_trim(medo_value_t *a, int n, medo_arena_t *ar) {
    if (n < 1) return medo_val_string(ar, "", 0);
    char s[256]; medo_val_to_string(a[0], s, sizeof(s));
    char *st = s; while (*st == ' ' || *st == '\t' || *st == '\r' || *st == '\n') st++;
    size_t len = strlen(st);
    while (len > 0 && (st[len-1] == ' ' || st[len-1] == '\t' || st[len-1] == '\r' || st[len-1] == '\n')) st[--len] = '\0';
    return medo_val_string(ar, st, len);
}
static medo_value_t builtin_str_upper(medo_value_t *a, int n, medo_arena_t *ar) {
    if (n < 1) return medo_val_string(ar, "", 0);
    char s[256]; medo_val_to_string(a[0], s, sizeof(s));
    for (char *p = s; *p; p++) if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 'a' + 'A');
    return medo_val_string(ar, s, strlen(s));
}
static medo_value_t builtin_str_lower(medo_value_t *a, int n, medo_arena_t *ar) {
    if (n < 1) return medo_val_string(ar, "", 0);
    char s[256]; medo_val_to_string(a[0], s, sizeof(s));
    for (char *p = s; *p; p++) if (*p >= 'A' && *p <= 'Z') *p = (char)(*p - 'A' + 'a');
    return medo_val_string(ar, s, strlen(s));
}
static medo_value_t builtin_str_contains(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)ar; if (n < 2) return medo_val_bool(false);
    char hay[256], nd[64]; medo_val_to_string(a[0], hay, sizeof(hay)); medo_val_to_string(a[1], nd, sizeof(nd));
    return medo_val_bool(strstr(hay, nd) != NULL);
}
static medo_value_t builtin_dict_new(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)a; (void)n; char h[16]; if (medo_dict_new(h, sizeof(h)) != 0) return medo_val_null();
    return medo_val_string(ar, h, strlen(h));
}
static medo_value_t builtin_dict_set(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)ar; if (n < 3) return medo_val_int(0);
    char h[16], k[32], v[64]; medo_val_to_string(a[0], h, sizeof(h)); medo_val_to_string(a[1], k, sizeof(k)); medo_val_to_string(a[2], v, sizeof(v));
    return medo_val_int(medo_dict_set(h, k, v) == 0 ? 1 : 0);
}
static medo_value_t builtin_dict_get(medo_value_t *a, int n, medo_arena_t *ar) {
    if (n < 2) return medo_val_string(ar, "", 0);
    char h[16], k[32], v[64] = ""; medo_val_to_string(a[0], h, sizeof(h)); medo_val_to_string(a[1], k, sizeof(k));
    medo_dict_get(h, k, v, sizeof(v)); return medo_val_string(ar, v, strlen(v));
}
static medo_value_t builtin_dict_has(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)ar; if (n < 2) return medo_val_bool(false);
    char h[16], k[32]; medo_val_to_string(a[0], h, sizeof(h)); medo_val_to_string(a[1], k, sizeof(k));
    return medo_val_bool(medo_dict_has(h, k) != 0);
}
static medo_value_t builtin_dict_del(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)ar; if (n < 2) return medo_val_int(0);
    char h[16], k[32]; medo_val_to_string(a[0], h, sizeof(h)); medo_val_to_string(a[1], k, sizeof(k));
    return medo_val_int(medo_dict_del(h, k));
}
static medo_value_t builtin_dict_keys(medo_value_t *a, int n, medo_arena_t *ar) {
    if (n < 1) return medo_val_null();
    char h[16], lh[16]; medo_val_to_string(a[0], h, sizeof(h));
    if (medo_dict_keys(h, lh, sizeof(lh)) != 0) return medo_val_null();
    return medo_val_string(ar, lh, strlen(lh));
}
static medo_value_t builtin_dict_len(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)ar; if (n < 1) return medo_val_int(0);
    char h[16]; medo_val_to_string(a[0], h, sizeof(h)); return medo_val_int(medo_dict_len(h));
}
static medo_value_t builtin_slist_new(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)a; (void)n; char h[16]; if (medo_slist_new(h, sizeof(h)) != 0) return medo_val_null();
    return medo_val_string(ar, h, strlen(h));
}
static medo_value_t builtin_slist_push(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)ar; if (n < 2) return medo_val_int(-1);
    char h[16], v[64]; medo_val_to_string(a[0], h, sizeof(h)); medo_val_to_string(a[1], v, sizeof(v));
    return medo_val_int(medo_slist_push(h, v));
}
static medo_value_t builtin_slist_get(medo_value_t *a, int n, medo_arena_t *ar) {
    if (n < 2) return medo_val_string(ar, "", 0);
    char h[16], v[64] = ""; medo_val_to_string(a[0], h, sizeof(h));
    medo_slist_get(h, medo_val_as_int(a[1]), v, sizeof(v)); return medo_val_string(ar, v, strlen(v));
}
static medo_value_t builtin_slist_set(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)ar; if (n < 3) return medo_val_int(0);
    char h[16], v[64]; medo_val_to_string(a[0], h, sizeof(h)); medo_val_to_string(a[2], v, sizeof(v));
    return medo_val_int(medo_slist_set(h, medo_val_as_int(a[1]), v) == 0 ? 1 : 0);
}
static medo_value_t builtin_slist_pop(medo_value_t *a, int n, medo_arena_t *ar) {
    if (n < 1) return medo_val_string(ar, "", 0);
    char h[16], v[64] = ""; medo_val_to_string(a[0], h, sizeof(h));
    medo_slist_pop(h, v, sizeof(v)); return medo_val_string(ar, v, strlen(v));
}
static medo_value_t builtin_slist_len(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)ar; if (n < 1) return medo_val_int(0);
    char h[16]; medo_val_to_string(a[0], h, sizeof(h)); return medo_val_int(medo_slist_len(h));
}
static medo_value_t builtin_slist_join(medo_value_t *a, int n, medo_arena_t *ar) {
    if (n < 1) return medo_val_string(ar, "", 0);
    char h[16], sep[16] = ",", out[160] = ""; medo_val_to_string(a[0], h, sizeof(h));
    if (n >= 2) medo_val_to_string(a[1], sep, sizeof(sep));
    medo_slist_join(h, sep, out, sizeof(out)); return medo_val_string(ar, out, strlen(out));
}
static medo_value_t builtin_slist_clear(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)ar; if (n < 1) return medo_val_int(0);
    char h[16]; medo_val_to_string(a[0], h, sizeof(h)); return medo_val_int(medo_slist_clear(h) == 0 ? 1 : 0);
}
static medo_value_t builtin_class_new(medo_value_t *a, int n, medo_arena_t *ar) {
    char nm[24] = "Object", h[16]; if (n >= 1) medo_val_to_string(a[0], nm, sizeof(nm));
    if (medo_class_new(nm, h, sizeof(h)) != 0) return medo_val_null();
    return medo_val_string(ar, h, strlen(h));
}
static medo_value_t builtin_obj_new(medo_value_t *a, int n, medo_arena_t *ar) {
    if (n < 1) return medo_val_null();
    char ch[16], oh[16]; medo_val_to_string(a[0], ch, sizeof(ch));
    if (medo_obj_new(ch, oh, sizeof(oh)) != 0) return medo_val_null();
    return medo_val_string(ar, oh, strlen(oh));
}
static medo_value_t builtin_obj_set(medo_value_t *a, int n, medo_arena_t *ar) { return builtin_dict_set(a, n, ar); }
static medo_value_t builtin_obj_get(medo_value_t *a, int n, medo_arena_t *ar) { return builtin_dict_get(a, n, ar); }
static medo_value_t builtin_obj_has(medo_value_t *a, int n, medo_arena_t *ar) { return builtin_dict_has(a, n, ar); }
static medo_value_t builtin_obj_class(medo_value_t *a, int n, medo_arena_t *ar) {
    if (n < 1) return medo_val_string(ar, "", 0);
    char h[16], nm[24] = ""; medo_val_to_string(a[0], h, sizeof(h));
    medo_obj_class(h, nm, sizeof(nm)); return medo_val_string(ar, nm, strlen(nm));
}
static medo_value_t builtin_json_encode(medo_value_t *a, int n, medo_arena_t *ar) {
    if (n < 1) return medo_val_string(ar, "null", 4);
    char in[64], out[256] = ""; medo_val_to_string(a[0], in, sizeof(in));
    medo_json_encode(in, out, sizeof(out)); return medo_val_string(ar, out, strlen(out));
}
static medo_value_t builtin_json_decode(medo_value_t *a, int n, medo_arena_t *ar) {
    if (n < 1) return medo_val_null();
    char in[256], out[64] = ""; medo_val_to_string(a[0], in, sizeof(in));
    if (medo_json_decode(in, out, sizeof(out)) != 0) return medo_val_null();
    return medo_val_string(ar, out, strlen(out));
}
static medo_value_t builtin_json_get(medo_value_t *a, int n, medo_arena_t *ar) {
    if (n < 2) return medo_val_string(ar, "", 0);
    char js[256], p[64], out[64] = ""; medo_val_to_string(a[0], js, sizeof(js)); medo_val_to_string(a[1], p, sizeof(p));
    medo_json_get(js, p, out, sizeof(out)); return medo_val_string(ar, out, strlen(out));
}
static medo_value_t builtin_url_encode(medo_value_t *a, int n, medo_arena_t *ar) {
    if (n < 1) return medo_val_string(ar, "", 0);
    char in[64], out[192] = ""; medo_val_to_string(a[0], in, sizeof(in));
    medo_url_encode(in, out, sizeof(out)); return medo_val_string(ar, out, strlen(out));
}
static medo_value_t builtin_last_error(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)a; (void)n; const char *e = medo_err_get(); return medo_val_string(ar, e, strlen(e));
}
static medo_value_t builtin_clear_error(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)a; (void)n; (void)ar; medo_err_clear(); return medo_val_null();
}
static medo_value_t builtin_throw_err(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)ar; char msg[64] = "error"; if (n >= 1) medo_val_to_string(a[0], msg, sizeof(msg));
    medo_err_set(msg); return medo_val_null();
}
static medo_value_t builtin_is_error(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)a; (void)n; (void)ar; return medo_val_bool(medo_err_has() != 0);
}
static medo_value_t builtin_mesh_init(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)ar; if (n < 2) return medo_val_int(-1);
    char rs[20]; medo_val_to_string(a[0], rs, sizeof(rs));
    medo_mesh_role_t role = (strcmp(rs, "sys_ruler") == 0) ? MESH_ROLE_SYSTEM_RULER :
                            (strcmp(rs, "ruler") == 0) ? MESH_ROLE_RULER :
                            (strcmp(rs, "worker") == 0) ? MESH_ROLE_WORKER : MESH_ROLE_PEER;
    return medo_val_int(medo_mesh_init(role, (uint8_t)medo_val_as_int(a[1])));
}
static medo_value_t builtin_mesh_mode(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)ar; if (n < 1) return medo_val_int(-1);
    char ms[16]; medo_val_to_string(a[0], ms, sizeof(ms));
    medo_mesh_transport_t t = (strcmp(ms, "espnow") == 0) ? MESH_TRANSPORT_ESPNOW :
                              (strcmp(ms, "uart") == 0) ? MESH_TRANSPORT_UART : MESH_TRANSPORT_BOTH;
    return medo_val_int(medo_mesh_set_transport(t));
}
static medo_value_t builtin_mesh_set(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)ar; if (n < 2) return medo_val_int(-1);
    char k[MEDO_MESH_KEY_LEN], v[MEDO_MESH_VAL_LEN];
    medo_val_to_string(a[0], k, sizeof(k)); medo_val_to_string(a[1], v, sizeof(v));
    uint8_t dst = (n >= 3) ? (uint8_t)medo_val_as_int(a[2]) : MEDO_MESH_BROADCAST;
    return medo_val_int(medo_mesh_set_var(k, v, dst));
}
static medo_value_t builtin_mesh_get(medo_value_t *a, int n, medo_arena_t *ar) {
    if (n < 1) return medo_val_string(ar, "", 0);
    char k[MEDO_MESH_KEY_LEN], v[MEDO_MESH_VAL_LEN] = "";
    medo_val_to_string(a[0], k, sizeof(k)); medo_mesh_get_var(k, v, sizeof(v));
    return medo_val_string(ar, v, strlen(v));
}
static medo_value_t builtin_mesh_call(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)ar; if (n < 2) return medo_val_int(-1);
    char fn[MEDO_MESH_KEY_LEN], arg[MEDO_MESH_VAL_LEN] = "";
    medo_val_to_string(a[1], fn, sizeof(fn)); if (n >= 3) medo_val_to_string(a[2], arg, sizeof(arg));
    return medo_val_int(medo_mesh_call_func((uint8_t)medo_val_as_int(a[0]), fn, arg));
}
static medo_value_t builtin_mesh_trigger(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)ar; if (n < 2) return medo_val_int(-1);
    char ev[MEDO_MESH_KEY_LEN], pl[MEDO_MESH_VAL_LEN] = "";
    medo_val_to_string(a[1], ev, sizeof(ev)); if (n >= 3) medo_val_to_string(a[2], pl, sizeof(pl));
    return medo_val_int(medo_mesh_trigger((uint8_t)medo_val_as_int(a[0]), ev, pl));
}
static medo_value_t builtin_mesh_peers(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)a; (void)n; (void)ar; return medo_val_int(medo_mesh_peer_count());
}
static medo_value_t builtin_mesh_node_id(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)a; (void)n; (void)ar; return medo_val_int(medo_mesh_get_node_id());
}
static medo_value_t builtin_mesh_ram_alloc(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)ar; if (n < 3) return medo_val_int(-1);
    char slot[MEDO_MESH_KEY_LEN]; medo_val_to_string(a[1], slot, sizeof(slot));
    return medo_val_int(medo_mesh_ram_alloc((uint8_t)medo_val_as_int(a[0]), slot, (uint32_t)medo_val_as_int(a[2])));
}
static medo_value_t builtin_mesh_ram_write(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)ar; if (n < 3) return medo_val_int(-1);
    char slot[MEDO_MESH_KEY_LEN], data[MEDO_MESH_VAL_LEN];
    medo_val_to_string(a[1], slot, sizeof(slot)); medo_val_to_string(a[2], data, sizeof(data));
    return medo_val_int(medo_mesh_ram_write((uint8_t)medo_val_as_int(a[0]), slot, data));
}
static medo_value_t builtin_mesh_ram_read(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)ar; if (n < 2) return medo_val_int(-1);
    char slot[MEDO_MESH_KEY_LEN]; medo_val_to_string(a[1], slot, sizeof(slot));
    return medo_val_int(medo_mesh_ram_read((uint8_t)medo_val_as_int(a[0]), slot));
}
static medo_value_t builtin_mesh_ram_free(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)ar; if (n < 2) return medo_val_int(-1);
    char slot[MEDO_MESH_KEY_LEN]; medo_val_to_string(a[1], slot, sizeof(slot));
    return medo_val_int(medo_mesh_ram_free((uint8_t)medo_val_as_int(a[0]), slot));
}
static medo_value_t builtin_mesh_job(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)ar; if (n < 2) return medo_val_int(-1);
    char op[MEDO_MESH_KEY_LEN], pl[MEDO_MESH_VAL_LEN] = "";
    medo_val_to_string(a[1], op, sizeof(op)); if (n >= 3) medo_val_to_string(a[2], pl, sizeof(pl));
    return medo_val_int(medo_mesh_job_submit((uint8_t)medo_val_as_int(a[0]), op, pl));
}
static medo_value_t builtin_mesh_best_worker(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)a; (void)n; (void)ar; return medo_val_int(medo_mesh_pick_best_worker());
}
static medo_value_t builtin_mesh_set_psk(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)ar; if (n < 1) return medo_val_int(medo_mesh_set_psk(""));
    char psk[33]; medo_val_to_string(a[0], psk, sizeof(psk));
    return medo_val_int(medo_mesh_set_psk(psk));
}
static medo_value_t builtin_ext_ram_init(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)ar; if (n < 1) return medo_val_int(-1);
    char ms[16]; medo_val_to_string(a[0], ms, sizeof(ms));
    ext_ram_mode_t m = (strcmp(ms, "psram") == 0) ? EXT_RAM_PSRAM :
                       (strcmp(ms, "fpga_spi") == 0) ? EXT_RAM_FPGA_SPI :
                       (strcmp(ms, "fpga_uart") == 0) ? EXT_RAM_FPGA_UART : EXT_RAM_NONE;
    int port = (n >= 2) ? (int)medo_val_as_int(a[1]) : 1;
    return medo_val_int(ext_ram_init(m, port));
}
static medo_value_t builtin_ext_ram_info(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)a; (void)n; char buf[48];
    snprintf(buf, sizeof(buf), "%s:%lu", ext_ram_mode_name(), (unsigned long)ext_ram_total_bytes());
    return medo_val_string(ar, buf, strlen(buf));
}
static medo_value_t builtin_ext_ram_write(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)ar; if (n < 2) return medo_val_int(-1);
    char data[EXT_RAM_MAX_XFER + 1]; medo_val_to_string(a[1], data, sizeof(data));
    return medo_val_int(ext_ram_write((uint32_t)medo_val_as_int(a[0]), (const uint8_t *)data, (uint16_t)strlen(data)));
}
static medo_value_t builtin_ext_ram_read(medo_value_t *a, int n, medo_arena_t *ar) {
    if (n < 2) return medo_val_string(ar, "", 0);
    int len = (int)medo_val_as_int(a[1]);
    if (len <= 0) return medo_val_string(ar, "", 0);
    if (len > (int)EXT_RAM_MAX_XFER) len = (int)EXT_RAM_MAX_XFER;
    char buf[EXT_RAM_MAX_XFER + 1];
    int got = ext_ram_read((uint32_t)medo_val_as_int(a[0]), (uint8_t *)buf, (uint16_t)len);
    if (got < 0) return medo_val_string(ar, "", 0);
    buf[got] = '\0';
    return medo_val_string(ar, buf, (size_t)got);
}
static medo_value_t builtin_mcp_tool(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)ar; if (n < 3) return medo_val_int(-1);
    char name[MCP_TOOL_NAME_LEN], desc[MCP_TOOL_DESC_LEN], code[MCP_TOOL_CODE_LEN];
    medo_val_to_string(a[0], name, sizeof(name));
    medo_val_to_string(a[1], desc, sizeof(desc));
    medo_val_to_string(a[2], code, sizeof(code));
    return medo_val_int(mcp_reg_add(name, desc, code));
}
static medo_value_t builtin_mcp_toggle(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)ar; if (n < 2) return medo_val_int(-1);
    char name[MCP_TOOL_NAME_LEN]; medo_val_to_string(a[0], name, sizeof(name));
    bool on = (medo_val_truthy(a[1]) != 0);
    return medo_val_int(mcp_reg_set_enabled(name, on));
}
static medo_value_t builtin_mcp_enabled(medo_value_t *a, int n, medo_arena_t *ar) {
    (void)ar; if (n < 1) return medo_val_bool(false);
    char name[MCP_TOOL_NAME_LEN]; medo_val_to_string(a[0], name, sizeof(name));
    return medo_val_bool(mcp_reg_is_enabled(name));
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
    {"str_trim",       builtin_str_trim},
    {"str_upper",      builtin_str_upper},
    {"str_lower",      builtin_str_lower},
    {"str_contains",   builtin_str_contains},
    {"dict_new",       builtin_dict_new},
    {"dict_set",       builtin_dict_set},
    {"dict_get",       builtin_dict_get},
    {"dict_has",       builtin_dict_has},
    {"dict_del",       builtin_dict_del},
    {"dict_keys",      builtin_dict_keys},
    {"dict_len",       builtin_dict_len},
    {"slist_new",      builtin_slist_new},
    {"slist_push",     builtin_slist_push},
    {"slist_get",      builtin_slist_get},
    {"slist_set",      builtin_slist_set},
    {"slist_pop",      builtin_slist_pop},
    {"slist_len",      builtin_slist_len},
    {"slist_join",     builtin_slist_join},
    {"slist_clear",    builtin_slist_clear},
    {"class_new",      builtin_class_new},
    {"obj_new",        builtin_obj_new},
    {"obj_set",        builtin_obj_set},
    {"obj_get",        builtin_obj_get},
    {"obj_has",        builtin_obj_has},
    {"obj_class",      builtin_obj_class},
    {"json_encode",    builtin_json_encode},
    {"json_decode",    builtin_json_decode},
    {"json_get",       builtin_json_get},
    {"url_encode",     builtin_url_encode},
    {"last_error",     builtin_last_error},
    {"clear_error",    builtin_clear_error},
    {"throw_err",      builtin_throw_err},
    {"is_error",       builtin_is_error},
    {"mesh_init",      builtin_mesh_init},
    {"mesh_mode",      builtin_mesh_mode},
    {"mesh_set",       builtin_mesh_set},
    {"mesh_get",       builtin_mesh_get},
    {"mesh_call",      builtin_mesh_call},
    {"mesh_trigger",   builtin_mesh_trigger},
    {"mesh_peers",       builtin_mesh_peers},
    {"mesh_node_id",     builtin_mesh_node_id},
    {"mesh_ram_alloc",   builtin_mesh_ram_alloc},
    {"mesh_ram_write",   builtin_mesh_ram_write},
    {"mesh_ram_read",    builtin_mesh_ram_read},
    {"mesh_ram_free",    builtin_mesh_ram_free},
    {"mesh_job",         builtin_mesh_job},
    {"mesh_best_worker", builtin_mesh_best_worker},
    {"mesh_set_psk",     builtin_mesh_set_psk},
    {"ext_ram_init",     builtin_ext_ram_init},
    {"ext_ram_info",     builtin_ext_ram_info},
    {"ext_ram_write",    builtin_ext_ram_write},
    {"ext_ram_read",     builtin_ext_ram_read},
    {"mcp_tool",         builtin_mcp_tool},
    {"mcp_toggle",       builtin_mcp_toggle},
    {"mcp_enabled",      builtin_mcp_enabled},
    {NULL, NULL}
};

medo_builtin_fn_t medo_builtins_lookup(const char *name) {
    if (!name) return NULL;
    for (int i = 0; builtins[i].name; i++) {
        if (strcmp(builtins[i].name, name) == 0) return builtins[i].func;
    }
    return NULL;
}

void medo_builtins_init(medo_env_t **env, medo_arena_t *arena) {
    /* Zero-allocation: builtins are resolved directly from flash table via medo_builtins_lookup() */
    (void)env;
    (void)arena;
}
