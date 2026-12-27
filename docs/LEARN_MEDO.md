# Learn Medo (Medo DSL & Medo Max)

Medo gives you two sister languages sharing the same runtime, standard library, and ESP32/Windows/Linux/Android toolchain:

- **Medo DSL (`.medo`)** — Franco-Arabic keywords (`tal3`, `lw`, `ghyr`, `l7d`), super readable, optional semicolons.
- **Medo Max (`.mmx`)** — Pythonic syntax (`def`, `if`, `while`, `print`), runs on a fast threaded bytecode VM or compiles straight to native C (`--build`).

---

## 1. Installing & Running

After installing from the release package:

```bash
medo                       # Interactive Medo DSL REPL
medomax                    # Interactive Medo Max REPL
medo examples/hello.medo   # Run a .medo script
medomax examples/hello.mmx # Run a .mmx script
```

Compile any script to a standalone native binary:

```bash
medo --build script.medo -o app.exe
medomax --build script.mmx -o app.exe
```

---

## 2. Hello World & Basics

**Medo DSL (`hello.medo`):**
```medo
name = "Medo"
age = 17
tal3("Salam " + name + "! age=" + age)

lw (age >= 18) {
    tal3("adult")
} ghyr {
    tal3("young builder")
}
```

**Medo Max (`hello.mmx`):**
```python
def add(a, b):
    return a + b

print("Hello from Medo Max!")
print(add(20, 22))
```

---

## 3. Lists & Dicts

Both languages share handle-based data structures that work cleanly with JSON and classes.

- In **Medo Max**, use `list_new`, `list_push`, `list_get`, `list_set`, `list_pop`, `list_len`, `list_join`, `list_clear`.
- In **Medo DSL**, `list_*` works for fast numeric/value lists, and `slist_*` works for handle-based string/JSON lists.

**Example (`.mmx`):**
```python
items = list_new()
list_push(items, "esp32")
list_push(items, "medo")
print(list_get(items, 0))
print(list_join(items, ", "))

user = dict_new()
dict_set(user, "name", "Medo")
dict_set(user, "role", "creator")
dict_set(user, "tools", items)
print(dict_get(user, "name"))
print(dict_has(user, "role"))
```

---

## 4. Classes & Objects

Create classes with default fields, then instantiate objects that inherit from them:

```python
Device = class_new("Device")
obj_set(Device, "board", "ESP32")
obj_set(Device, "baud", "115200")

sensor = obj_new(Device)
obj_set(sensor, "name", "DHT22")
print(obj_class(sensor))      # Device
print(obj_get(sensor, "board")) # ESP32 (inherited default)
print(obj_get(sensor, "name"))  # DHT22
```

---

## 5. JSON

Serialize any dict, list, or object to JSON, decode JSON back into handles, or pull a nested field directly with a dot path:

```python
payload = json_encode(user)
print(payload)

decoded = json_decode(payload)
print(dict_get(decoded, "name"))
print(json_get(payload, "tools.1")) # medo
```

---

## 6. HTTP & Networking

Uses `curl` under the hood (built into Windows 10/11, Linux, and Android Termux):

```python
q = url_encode("hello world")
print(q)  # hello%20world

body = http_get("https://httpbin.org/get")
print(json_get(body, "url"))

resp = http_post("https://httpbin.org/post", json_encode(user), "application/json")
print(json_get(resp, "json.name"))
```

For custom HTTP methods (`PUT`, `DELETE`, `PATCH`), use:

```python
http_request("PUT", "https://httpbin.org/put", "{\"ok\":true}", "application/json")
```

---

## 7. Error Handling (`try_eval` / `last_error`)

Wrap risky code in `try_eval(...)` and inspect `is_error()` / `last_error()`:

```python
res = try_eval("1 +")
if is_error():
    print("Caught error: " + last_error())
    clear_error()

throw_err("something went wrong")
if is_error():
    print(last_error())
    clear_error()
```

---

## 8. Python, C++ & OS Interop

```python
print(os_platform())
print(os_cwd())
print(py_eval("2 ** 10"))
print(cpp_eval("std::cout << (6 * 7);"))
```

Share state between languages with **MedoBridge**:

```python
bridge_set("x", "42")
print(bridge_get("x"))
```

Use a Python virtualenv and install packages directly:

```python
py_use_venv("path/to/venv")
py_pip_install("requests")
print(py_call("math", "sqrt", 144))
```

---

## 9. Hardware Builtins (ESP32 / MedOS v6)

- `pin_mode(pin, "out"|"in")`, `pin_write(pin, 0|1)`, `pin_read(pin)`
- `pwm(pin, duty, freq)`, `wait(ms)`, `millis()`
- `iir_filter(...)`, `pwm_ramp(...)`, `pid_step(...)`, `gpio_burst(...)`
- `fs_read(path)`, `fs_write(path, text)`
