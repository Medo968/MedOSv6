#ifndef MEDO_STDLIB_H
#define MEDO_STDLIB_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ── Error handling (try / catch support) ── */
void medo_err_clear(void);
void medo_err_set(const char *msg);
const char *medo_err_get(void);
int medo_err_has(void);

/* ── Lists (handle format: "@L<id>") ── */
int medo_slist_new(char *out, size_t out_len);
int medo_slist_push(const char *handle, const char *val);
int medo_slist_get(const char *handle, int idx, char *out, size_t out_len);
int medo_slist_set(const char *handle, int idx, const char *val);
int medo_slist_pop(const char *handle, char *out, size_t out_len);
int medo_slist_len(const char *handle);
int medo_slist_join(const char *handle, const char *sep, char *out, size_t out_len);
int medo_slist_clear(const char *handle);

/* ── Dicts (handle format: "@D<id>") ── */
int medo_dict_new(char *out, size_t out_len);
int medo_dict_set(const char *handle, const char *key, const char *val);
int medo_dict_get(const char *handle, const char *key, char *out, size_t out_len);
int medo_dict_has(const char *handle, const char *key);
int medo_dict_del(const char *handle, const char *key);
int medo_dict_keys(const char *handle, char *list_handle_out, size_t out_len);
int medo_dict_len(const char *handle);

/* ── Classes & Objects (handles: "@C<id>", "@O<id>") ── */
int medo_class_new(const char *name, char *out, size_t out_len);
int medo_obj_new(const char *class_handle, char *out, size_t out_len);
int medo_obj_set(const char *handle, const char *field, const char *val);
int medo_obj_get(const char *handle, const char *field, char *out, size_t out_len);
int medo_obj_has(const char *handle, const char *field);
int medo_obj_class(const char *handle, char *out, size_t out_len);

/* ── JSON (recursive serializer/parser + dot-path lookup) ── */
int medo_json_encode(const char *val_or_handle, char *out, size_t out_len);
int medo_json_decode(const char *json_str, char *out, size_t out_len);
int medo_json_get(const char *json_str, const char *dot_path, char *out, size_t out_len);

/* ── Networking & HTTP ── */
int medo_url_encode(const char *src, char *out, size_t out_len);
int medo_http_request(const char *method, const char *url,
                      const char *body, const char *content_type,
                      char *out, size_t out_len);
int medo_http_get(const char *url, char *out, size_t out_len);
int medo_http_post(const char *url, const char *body,
                   const char *content_type, char *out, size_t out_len);

#ifdef __cplusplus
}
#endif

#endif /* MEDO_STDLIB_H */
