# MEDO_AI_SPEC — Machine-Readable Language Reference (v6.0.0)

Target audience: LLMs and code-generation agents writing valid **Medo DSL (`.medo`)** and **Medo Max (`.mmx`)**. Follow every rule literally.

---

## 1. Two Languages, One Runtime

| Feature | Medo DSL (`.medo`) | Medo Max (`.mmx`) |
| --- | --- | --- |
| File ext | `.medo` (compiled: `.mas2`) | `.mmx` |
| CLI | `medo <file>` / `medo --build <in> -o <out>` | `medomax <file>` / `medomax --build <in> -o <out>` |
| Print | `tal3(x)` | `print(x)` |
| Condition | `lw (cond) { ... } ghyr { ... }` | `if cond: { ... }` |
| Loops | `l7d (cond) { ... }` | `while cond: { ... }` / `for` |
| Assignment | `x is value` (uses `is`, NOT `=`) | Pass values into `def name(x): { ... }` parameters (no bare `x = ...` assignment node in parser yet) |
| Functions | Builtin-heavy | `def name(a, b): { ... return ... }` |
| Semicolons | Optional | Not used |
| String concat | `+` supported (`"a=" + 42`) | Pass strings directly to `print(x)` (VM `+` is numeric fast-path) |
| Dynamic import | `import("file.medo")` or `import_file("file.medo")` | MUST use `import_file("file.mmx")` (`import` is a reserved keyword `TOK_IMPORT`) |

### Hard Syntax Gotchas
1. In `.medo`, assignment uses **`is`** (`x is 10`, `d is dict_new()`), NOT `=`.
2. In `.medo`, `tal3`, `wait`, `syscall` are **callable builtins** (NOT keywords) — always call with parentheses: `tal3("hi")`, `wait(100)`.
3. In `.mmx`, blocks use colon + curly braces (`def f(x): { ... }`, `if cond: { ... }`), and there is NO `=` assignment node in `medomax_parser.c` — bind handles/values as `def` parameters (e.g. `run(list_new(), dict_new())`).
4. In `.mmx`, NEVER call `import(...)` as a function; use `import_file(...)`.
5. `medomax --build` emits pure native C only for pure functional/expression scripts; scripts using dynamic builtins/interop automatically compile with the embedded VM wrapper.
6. Handle-based stdlib values (`@L<id>`, `@D<id>`, `@C<id>`, `@O<id>`) are plain strings internally — pass them directly between functions.
7. In `.medo`, use `slist_*` for handle-based string/JSON lists (since `list_*` is the native `MEDO_LIST` numeric/value array). In `.mmx`, `list_*` and `slist_*` are aliases for the handle-based list.

---

## 2. Stdlib Builtin Signatures (Shared Across `.medo` & `.mmx`)

### Lists (handles `"@L0"`, `"@L1"`, ...)
- `list_new()` -> handle string (`.medo`: `slist_new()`)
- `list_push(h, val)` -> new length int (`.medo`: `slist_push`)
- `list_get(h, idx)` -> value string; negative index supported (`.medo`: `slist_get`)
- `list_set(h, idx, val)` -> `1` on ok, `0` on error (`.medo`: `slist_set`)
- `list_pop(h)` -> removed value string (`.medo`: `slist_pop`)
- `list_len(h)` -> int (`.medo`: `slist_len`)
- `list_join(h, sep=",")` -> joined string (`.medo`: `slist_join`)
- `list_clear(h)` -> `1` on ok (`.medo`: `slist_clear`)

### Dicts (handles `"@D0"`, `"@D1"`, ...)
- `dict_new()` -> handle string
- `dict_set(h, key, val)` -> `1` on ok, `0` on error
- `dict_get(h, key)` -> value string (`""` if missing)
- `dict_has(h, key)` -> bool
- `dict_del(h, key)` -> `1` if deleted, `0` if absent
- `dict_keys(h)` -> list handle `"@L..."`
- `dict_len(h)` -> int

### Classes & Objects (handles `"@C0"`, `"@O0"`, ...)
- `class_new(name)` -> class handle `"@C..."`
- `obj_new(class_handle)` -> object handle `"@O..."` (inherits defaults from class)
- `obj_set(obj_handle, field, val)` -> `1` on ok
- `obj_get(obj_handle, field)` -> value string (falls back to class default)
- `obj_has(obj_handle, field)` -> bool (checks object + class)
- `obj_class(obj_handle)` -> class name string

### JSON
- `json_encode(val_or_handle)` -> JSON string (recursively expands `@L`, `@D`, `@O`; emits numbers/bools/`null` unquoted)
- `json_decode(json_str)` -> handle (`@D...` or `@L...`) or scalar string; sets `last_error()` and returns `null` on invalid JSON
- `json_get(json_str, dot_path)` -> scalar/handle string via dot-separated path (e.g. `"user.name"`, `"items.0.title"`)

### Networking & HTTP (requires `curl` in PATH; built into Win10/11, Linux, Termux)
- `url_encode(str)` -> percent-encoded string
- `http_get(url)` -> response body string
- `http_post(url, body, content_type="application/json")` -> response body string
- `http_request(method, url, body="", content_type="application/json")` -> response body string

### Error Handling (`try` / `catch` pattern)
- `try_eval(code_str)` -> evaluates `code_str` safely; clears prior error; on lex/parse error sets `last_error()` and returns `null`
- `is_error()` -> bool (`true` if error flag set)
- `last_error()` -> error message string (`""` if none)
- `clear_error()` -> `null`
- `throw_err(msg)` -> sets `last_error()` to `msg`

### Strings, OS, Interop, Bridge, Hardware
- Strings (`.medo`): `str_trim(s)`, `str_upper(s)`, `str_lower(s)`, `str_contains(hay, needle)`
- OS: `os_exec(cmd)`, `os_env(name)`, `os_cwd()`, `os_chdir(path)`, `os_exists(path)`, `os_mkdir(path)`, `os_remove(path)`, `os_platform()` (`"windows"|"linux"|"android"|"macos"`)
- Python: `py_eval(code)`, `py_run(path[, args])`, `py_use_venv(path)`, `py_which()`, `py_pip_install(pkg)`, `py_call(module, func[, args...])`
- C++: `cpp_eval(body)`, `cpp_run(path[, args])`
- Bridge: `bridge_set(k, v)`, `bridge_get(k)`, `bridge_export(fn, lang, path)`, `bridge_call(fn[, args_csv])`, `bridge_clear()`
- Files: `fs_read(path)`, `fs_write(path, content)`
- Math/DSP: `abs(x)`, `min(a,b)`, `max(a,b)`, `clamp(x,lo,hi)`, `map_range(...)`, `iir_filter(...)`, `pwm_ramp(...)`, `pid_step(...)`
- GPIO: `pin_mode(p, "out"|"in")`, `pin_write(p, v)`, `pin_read(p)`, `pwm(p, duty, freq)`, `wait(ms)`, `millis()`

---

## 3. Canonical Valid Patterns

### Pattern A: Dict + List + JSON round-trip (`.mmx`)
```python
items = list_new()
list_push(items, "alpha")
list_push(items, "beta")
d = dict_new()
dict_set(d, "ok", "true")
dict_set(d, "count", "2")
dict_set(d, "items", items)
j = json_encode(d)
print(j)
print(json_get(j, "items.1"))
```

### Pattern B: Class + Instance (`.medo`)
```medo
User = class_new("User")
obj_set(User, "role", "member")
u = obj_new(User)
obj_set(u, "name", "Medo")
tal3(obj_class(u) + ":" + obj_get(u, "name") + ":" + obj_get(u, "role"))
```

### Pattern C: Safe JSON parse with `try_eval` (`.mmx`)
```python
clear_error()
x = json_decode("{bad json")
if is_error():
    print("handled:" + last_error())
    clear_error()
```

### Pattern D: Limits to Respect When Generating Code
- Static pool limits in `shim/medo_stdlib.c`: `64` lists (`128` items each), `96` dicts/classes/objects (`64` entries each), key `64` bytes, value `512` bytes, error `256` bytes.
- Do not generate Python-style `class Foo:` syntax or `{a: 1}` dict literals directly — always use `class_new`/`obj_new`/`dict_new`/`list_new` (or `slist_new` in `.medo`).
- Do not generate native `try: ... except:` blocks — use `try_eval(...)` + `is_error()` + `last_error()`.
