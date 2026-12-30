#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200112L
#endif
#include "core/requests.h"
#include "core/va_copy.h"
#include "core/str_internal.h"
#include <dsa/structures/str.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

static size_t str_grow_cap(size_t cur, size_t need) {
  size_t cap = cur ? cur : 16u;
  while (cap < need) {
    if (cap > ((size_t)-1) / 2u) {
      cap = need;
      break;
    }
    cap *= 2u;
  }
  return cap;
}

static ds_str_t *str_create_internal(ds_context_t *context) {
  ds_str_t *s;
  s = (ds_str_t *)ds_context_alloc(context, sizeof(*s));
  if (s == NULL) {
    return NULL;
  }
  s->context = context != NULL ? context : ds_default_context();

  s->buf = NULL;
  s->len = 0;
  s->cap = 0;
  return s;
}
ds_str_t *ds_str_create(ds_context_t *context) {
  return str_create_internal(context);
}
ds_status_t ds_str_create_context(ds_context_t *context, ds_str_t **out) {
  if (out == NULL) {
    return DS_ERR_NULL;
  }
  *out = NULL;
  if (ds_context_check_allocator(context) != DS_OK) {
    return DS_ERR_UNSUPPORTED;
  }
  *out = str_create_internal(context != NULL ? context : ds_default_context());
  return *out != NULL ? DS_OK : DS_ERR_ALLOC;
}

ds_str_t *ds_str_with_capacity(size_t cap, ds_context_t *context) {
  ds_str_t *s = ds_str_create(context);
  if (!s) {
    return NULL;
  }
  if (cap == 0) {
    if (!s->buf) {
      char *p = (char *)ds_context_alloc(s->context, 1u);
      if (!p) {
        ds_str_destroy(s);
        return NULL;
      }
      p[0] = '\0';
      s->buf = p;
      s->cap = 0;
    }
    return s;
  }
  if (ds_str_reserve(s, cap) != 0) {
    ds_str_destroy(s);
    return NULL;
  }
  return s;
}

ds_str_t *ds_str_from(const void *data, size_t n, ds_context_t *context) {
  ds_str_t *s;
  if (data == NULL && n != 0) {
    return NULL;
  }
  s = ds_str_with_capacity(n, context);
  if (!s) {
    return NULL;
  }
  if (s->buf == NULL) {
    ds_str_destroy(s);
    return NULL;
  }
  if (n) {
    memcpy(s->buf, data, n);
  }
  s->len = n;
  s->buf[n] = '\0';
  return s;
}

void ds_str_destroy(ds_str_t *s) {
  if (!s) {
    return;
  }
  if (s->buf) {
    ds_context_free(s->context, s->buf);
  }
  ds_context_free(s->context, s);
}

void ds_str_clear(ds_str_t *s) {
  if (!s) {
    return;
  }
  s->len = 0u;
  if (s->buf) {
    s->buf[0] = '\0';
  }
}

void ds_str_delete(ds_str_t *s) { ds_str_clear(s); }

ds_status_t ds_str_reserve_exact(ds_str_t *s, size_t capacity) {
  ds_status_t st;
  char *buffer;
  if (s == NULL) {
    return DS_ERR_NULL;
  }
  if (capacity <= s->cap) {
    return DS_OK;
  }
  buffer = (char *)ds_request_extra(&st, s->context, capacity, 1, 1);
  if (st != DS_OK) {
    return st;
  }
  if (s->len != 0) {
    memcpy(buffer, s->buf, s->len);
  }
  buffer[s->len] = '\0';
  ds_context_free(s->context, s->buf);
  s->buf = buffer;
  s->cap = capacity;
  return DS_OK;
}

ds_status_t ds_str_reserve(ds_str_t *s, size_t need) {
  if (s == NULL) {
    return DS_ERR_NULL;
  }
  if (s->cap >= need) {
    return DS_OK;
  }
  return ds_str_reserve_exact(s, str_grow_cap(s->cap, need));
}

ds_status_t ds_str_shrink_to_fit(ds_str_t *s) {
  char *nbuf;
  ds_status_t st;
  if (!s) {
    return DS_ERR_NULL;
  }
  if (s->cap == s->len) {
    return DS_OK;
  }
  if (s->len == ((size_t)-1)) {
    return DS_ERR_OVERFLOW;
  }
  nbuf = (char *)ds_request_extra(&st, s->context, s->len, 1, 1);
  if (st != DS_OK) {
    return st;
  }
  if (s->len) {
    memcpy(nbuf, s->buf, s->len);
  }
  nbuf[s->len] = '\0';
  if (s->buf) {
    ds_context_free(s->context, s->buf);
  }
  s->buf = nbuf;
  s->cap = s->len;
  return DS_OK;
}

/* Grows s like ds_str_reserve, but hands the old buffer to the caller in *old
 * (NULL when the buffer did not move) instead of freeing it, so that data
 * read from the string itself stays valid until the caller releases it
 * with str_release. */
static ds_status_t str_grow_keep(ds_str_t *s, size_t need_cap, char **old) {
  ds_status_t st;
  char *nbuf;
  *old = NULL;
  if (s->cap >= need_cap) {
    return DS_OK;
  }
  need_cap = str_grow_cap(s->cap, need_cap);
  nbuf = (char *)ds_request_extra(&st, s->context, need_cap, 1, 1);
  if (st != DS_OK) {
    return st;
  }
  if (s->len != 0) {
    memcpy(nbuf, s->buf, s->len);
  }
  nbuf[s->len] = '\0';
  *old = s->buf;
  s->buf = nbuf;
  s->cap = need_cap;
  return DS_OK;
}

static void str_release(ds_str_t *s, char *old) {
  if (old) {
    ds_context_free(s->context, old);
  }
}

static void str_reverse(char *p, size_t n) {
  char t;
  size_t i = 0;
  while (n > i + 1u) {
    n--;
    t = p[i];
    p[i] = p[n];
    p[n] = t;
    i++;
  }
}

#define STR_STAGE_BYTES 256u

/* data may be a part of s itself: the old buffer outlives the copy, and in
 * place the bytes written are past the end of the string */
ds_status_t ds_str_append(ds_str_t *s, const void *data, size_t n) {
  size_t need_len;
  char *old;
  ds_status_t st;
  if (!s || (!data && n)) {
    return DS_ERR_NULL;
  }
  if (n == 0u) {
    return DS_OK;
  }
  if (n >= (size_t)-1 - s->len) {
    return DS_ERR_OVERFLOW;
  }
  need_len = s->len + n;
  st = str_grow_keep(s, need_len, &old);
  if (st != DS_OK) {
    return st;
  }
  memmove(s->buf + s->len, data, n);
  s->len = need_len;
  s->buf[s->len] = '\0';
  str_release(s, old);
  return DS_OK;
}

ds_status_t ds_str_append_cstr(ds_str_t *s, const char *cstr) {
  if (cstr == NULL) {
    return DS_ERR_NULL;
  }
  return ds_str_append(s, cstr, strlen(cstr));
}

ds_status_t ds_str_pushc(ds_str_t *s, int c) {
  unsigned char ch = (unsigned char)c;
  return ds_str_append(s, &ch, 1u);
}

/* data may be a part of s itself (see ds_str_append) */
ds_status_t ds_str_insert(ds_str_t *s, size_t pos, const void *data,
                          size_t n) {
  size_t len;
  char *old;
  ds_status_t st;
  if (!s || (!data && n)) {
    return DS_ERR_NULL;
  }
  len = s->len;
  if (pos > len) {
    return DS_ERR_RANGE;
  }
  if (n == 0u) {
    return DS_OK;
  }
  if (n >= (size_t)-1 - len) {
    return DS_ERR_OVERFLOW;
  }
  st = str_grow_keep(s, len + n, &old);
  if (st != DS_OK) {
    return st;
  }
  if (old || pos == len) {
    /* data is intact: in the old buffer, or before the bytes that move */
    memmove(s->buf + pos + n, s->buf + pos, len - pos);
    memmove(s->buf + pos, data, n);
  } else if (n <= STR_STAGE_BYTES) {
    char stage[STR_STAGE_BYTES];
    memcpy(stage, data, n);
    memmove(s->buf + pos + n, s->buf + pos, len - pos);
    memcpy(s->buf + pos, stage, n);
  } else {
    /* staged past the end, then rotated in front of the tail */
    memmove(s->buf + len, data, n);
    str_reverse(s->buf + pos, len - pos);
    str_reverse(s->buf + len, n);
    str_reverse(s->buf + pos, len - pos + n);
  }
  s->len = len + n;
  s->buf[s->len] = '\0';
  str_release(s, old);
  return DS_OK;
}

ds_status_t ds_str_erase(ds_str_t *s, size_t pos, size_t n) {
  size_t len;
  if (!s) {
    return DS_ERR_NULL;
  }
  len = s->len;
  if (pos > len || n > len - pos) {
    return DS_ERR_RANGE;
  }
  if (n == 0u) {
    return DS_OK;
  }
  memmove(s->buf + pos, s->buf + pos + n, len - pos - n);
  s->len = len - n;
  s->buf[s->len] = '\0';
  return DS_OK;
}

ds_str_t *ds_str_clone(ds_str_t *s) {
  ds_str_t *n;
  if (!s) {
    return NULL;
  }
  n = str_create_internal(s->context);
  if (!n) {
    return NULL;
  }
  if (ds_str_reserve(n, s->len) != 0) {
    ds_str_destroy(n);
    return NULL;
  }
  if (s->len) {
    memcpy(n->buf, s->buf, s->len);
  }
  n->len = s->len;
  if (n->buf) { /* an empty string has no buffer yet, like a new one */
    n->buf[n->len] = '\0';
  }
  return n;
}

ds_str_t *ds_str_clone_cap(ds_str_t *s) {
  ds_str_t *n;
  size_t want;
  if (!s) {
    return NULL;
  }
  n = str_create_internal(s->context);
  if (!n) {
    return NULL;
  }
  want = s->cap ? s->cap : s->len;
  if (want && ds_str_reserve(n, want) != 0) {
    ds_str_destroy(n);
    return NULL;
  }
  if (s->len) {
    memcpy(n->buf, s->buf, s->len);
  }
  n->len = s->len;
  if (n->buf) {
    n->buf[n->len] = '\0';
  }
  return n;
}

int ds_str_cmp(ds_str_t *a, ds_str_t *b) {
  size_t la, lb, lm;
  int r;
  if (a == b) {
    return 0;
  }
  la = a ? a->len : 0u;
  lb = b ? b->len : 0u;
  lm = la < lb ? la : lb;
  r = lm ? memcmp(a ? a->buf : "", b ? b->buf : "", lm) : 0;
  if (r != 0) {
    return r;
  }
  if (la < lb) {
    return -1;
  }
  if (la > lb) {
    return 1;
  }
  return 0;
}

int ds_str_eq(ds_str_t *a, ds_str_t *b) { return ds_str_cmp(a, b) == 0; }

ds_status_t ds_str_find_ex(const ds_str_t *s, const void *needle, size_t n,
                           size_t start, size_t *out) {
  const unsigned char *h;
  const unsigned char *nd = (const unsigned char *)needle;
  size_t i;
  if (s == NULL || needle == NULL || out == NULL) {
    return DS_ERR_NULL;
  }
  if (n == 0) {
    return DS_ERR_INVALID;
  }
  if (start > s->len || n > s->len - start) {
    return DS_NOT_FOUND;
  }
  h = (const unsigned char *)s->buf;
#if UCHAR_MAX <= INT_MAX
  if (n == 1) {
    /* Bound pointer subtraction even on a narrow ptrdiff_t. */
    while (start < s->len) {
      size_t chunk = s->len - start;
      const unsigned char *p;
      if (chunk > 32767U) {
        chunk = 32767U;
      }
      p = (const unsigned char *)memchr(h + start, *nd, chunk);
      if (p != NULL) {
        *out = start + (size_t)(p - (h + start));
        return DS_OK;
      }
      start += chunk;
    }
    return DS_NOT_FOUND;
  }
#endif
  for (i = start; i <= s->len - n; ++i) {
    if (h[i] == *nd && memcmp(h + i, nd, n) == 0) {
      *out = i;
      return DS_OK;
    }
  }
  return DS_NOT_FOUND;
}

ds_status_t ds_str_rfind_ex(const ds_str_t *s, const void *needle, size_t n,
                            size_t end, size_t *out) {
  size_t i;
  if (s == NULL || needle == NULL || out == NULL) {
    return DS_ERR_NULL;
  }
  if (n == 0) {
    return DS_ERR_INVALID;
  }
  if (end > s->len) {
    end = s->len;
  }
  if (end < n) {
    return DS_NOT_FOUND;
  }
  for (i = end - n + 1; i > 0;) {
    --i;
    if (memcmp(s->buf + i, needle, n) == 0) {
      *out = i;
      return DS_OK;
    }
  }
  return DS_NOT_FOUND;
}

long ds_str_find(ds_str_t *s, const void *needle, size_t n, size_t start) {
  size_t i;
  if (ds_str_find_ex(s, needle, n, start, &i) != DS_OK || i > LONG_MAX) {
    return -1;
  }
  return (long)i;
}

long ds_str_rfind(ds_str_t *s, const void *needle, size_t n, size_t start) {
  size_t i;
  if (ds_str_rfind_ex(s, needle, n, start, &i) != DS_OK || i > LONG_MAX) {
    return -1;
  }
  return (long)i;
}

void ds_str_to_upper(ds_str_t *s) {
  size_t i, n;
  if (!s) {
    return;
  }
  n = s->len;
  for (i = 0; i < n; ++i) {
    unsigned char c = (unsigned char)s->buf[i];
    if (c >= 'a' && c <= 'z') {
      s->buf[i] = (char)(c - 'a' + 'A');
    }
  }
}

void ds_str_to_lower(ds_str_t *s) {
  size_t i, n;
  if (!s) {
    return;
  }
  n = s->len;
  for (i = 0; i < n; ++i) {
    unsigned char c = (unsigned char)s->buf[i];
    if (c >= 'A' && c <= 'Z') {
      s->buf[i] = (char)(c - 'A' + 'a');
    }
  }
}

ds_status_t ds_str_swap(ds_str_t *a, ds_str_t *b) {
  ds_status_t alloc_status;
  char *abuf, *bbuf, *tmp;
  size_t len, cap;
  bool compatible;
  if (a == NULL || b == NULL) {
    return DS_ERR_NULL;
  }
  if (a == b) {
    return DS_OK;
  }
  compatible = ds_context_compatible(a->context, b->context);
  if (compatible) {
    tmp = a->buf;
    a->buf = b->buf;
    b->buf = tmp;
  } else {
    abuf = NULL;
    bbuf = NULL;
    if (a->cap == (size_t)-1 || b->cap == (size_t)-1) {
      return DS_ERR_OVERFLOW;
    }
    if (b->buf != NULL) {
      abuf = (char *)ds_request_extra(&alloc_status, a->context, b->cap, 1, 1);
      if (alloc_status != DS_OK) {
        return alloc_status;
      }
      memcpy(abuf, b->buf, b->len + 1);
    }
    if (a->buf != NULL) {
      bbuf = (char *)ds_request_extra(&alloc_status, b->context, a->cap, 1, 1);
      if (alloc_status != DS_OK) {
        if (abuf != NULL) {
          ds_context_free(a->context, abuf);
        }
        return alloc_status;
      }
      memcpy(bbuf, a->buf, a->len + 1);
    }
    if (a->buf != NULL) {
      ds_context_free(a->context, a->buf);
    }
    if (b->buf != NULL) {
      ds_context_free(b->context, b->buf);
    }
    a->buf = abuf;
    b->buf = bbuf;
  }
  len = a->len;
  a->len = b->len;
  b->len = len;
  cap = a->cap;
  a->cap = b->cap;
  b->cap = cap;
  return DS_OK;
}

ds_status_t ds_str_clear_freebuf(ds_str_t *s) {
  if (!s) {
    return DS_ERR_NULL;
  }
  if (s->buf) {
    ds_context_free(s->context, s->buf);
  }
  s->buf = NULL;
  s->len = 0;
  s->cap = 0;
  return DS_OK;
}

ds_status_t ds_str_append_vfmt(ds_str_t *s, const char *fmt, va_list ap) {
  va_list ap2;
  int need;
  if (!s || !fmt) {
    return DS_ERR_NULL;
  }

  DS_VA_COPY(ap2, ap);
  need = vsnprintf(NULL, 0, fmt, ap2);
  va_end(ap2);
  if (need < 0) {
    return DS_ERR_INVALID;
  }
  if ((int)(size_t)need != need ||
      (size_t)need >= (size_t)-1 - s->len) {
    return DS_ERR_OVERFLOW;
  }

  /* formatted apart, then appended: an argument may point into s */
  if ((size_t)need < STR_STAGE_BYTES) {
    char stage[STR_STAGE_BYTES];
    if (vsnprintf(stage, sizeof(stage), fmt, ap) != need) {
      return DS_ERR_INVALID;
    }
    return ds_str_append(s, stage, (size_t)need);
  } else {
    ds_status_t r;
    char *tmp = (char *)ds_request_extra(&r, s->context, (size_t)need, 1, 1);
    if (r != DS_OK) {
      return r;
    }
    r = vsnprintf(tmp, (size_t)need + 1u, fmt, ap) == need
            ? ds_str_append(s, tmp, (size_t)need)
            : DS_ERR_INVALID;
    ds_context_free(s->context, tmp);
    return r;
  }
}

ds_status_t ds_str_append_fmt(ds_str_t *s, const char *fmt, ...) {
  va_list ap;
  ds_status_t r;
  va_start(ap, fmt);
  r = ds_str_append_vfmt(s, fmt, ap);
  va_end(ap);
  return r;
}

ds_status_t ds_str_assign(ds_str_t *s, const void *data, size_t n) {
  ds_status_t r;
  char *old;
  if (!s) {
    return DS_ERR_NULL;
  }
  if (!data && n) {
    return DS_ERR_NULL;
  }
  r = str_grow_keep(s, n, &old);
  if (r != DS_OK) {
    return r;
  }
  if (n) { /* data may be a part of s itself */
    memmove(s->buf, data, n);
  }
  s->len = n;
  if (s->buf) { /* assigning "" to a string that never had a buffer */
    s->buf[s->len] = '\0';
  }
  str_release(s, old);
  return DS_OK;
}

ds_status_t ds_str_pop(ds_str_t *s, int *out_ch) {
  unsigned char c;
  if (s == NULL || out_ch == NULL) {
    return DS_ERR_NULL;
  }
  if (s->len == 0u) {
    return DS_EMPTY;
  }
  c = (unsigned char)s->buf[s->len - 1u];
#if UCHAR_MAX > INT_MAX
  if (c > INT_MAX) {
    return DS_ERR_RANGE;
  }
#endif
  s->len -= 1u;
  s->buf[s->len] = '\0';
  *out_ch = (int)c;
  return DS_OK;
}

ds_str_t *ds_str_slice(ds_str_t *s, size_t pos, size_t n) {
  ds_str_t *out;
  size_t len, start, take;
  if (!s) {
    return NULL;
  }
  len = s->len;
  start = pos > len ? len : pos;
  take = (n > len - start) ? (len - start) : n;
  out = str_create_internal(s->context);
  if (!out) {
    return NULL;
  }

  if (ds_str_assign(out, take != 0 ? s->buf + start : NULL, take) != 0) {
    ds_str_destroy(out);
    return NULL;
  }
  return out;
}

char *ds_str_detach(ds_str_t *s, size_t *len_out, size_t *cap_out) {
  char *p;
  if (!s) {
    return NULL;
  }
  p = s->buf;
  if (len_out) {
    *len_out = s->len;
  }
  if (cap_out) {
    *cap_out = s->cap;
  }
  s->buf = NULL;
  s->len = 0u;
  s->cap = 0u;
  return p;
}

ds_status_t ds_str_adopt(ds_str_t *s, char *buf, size_t len, size_t cap) {
  if (!s) {
    return DS_ERR_NULL;
  }
  if (!buf && (len != 0u || cap != 0u)) {
    return DS_ERR_NULL;
  }
  if (buf && cap < len) {
    return DS_ERR_RANGE;
  }
  if (cap == (size_t)-1) {
    return DS_ERR_OVERFLOW;
  }
  if (buf == s->buf && cap > s->cap) {
    return DS_ERR_RANGE;
  }
  if (s->buf && s->buf != buf) {
    ds_context_free(s->context, s->buf);
  }
  s->buf = buf;
  s->len = len;
  s->cap = cap;
  if (s->buf) {
    s->buf[s->len] = '\0';
  }
  return DS_OK;
}

void ds_str_free_external(ds_str_t *owner, void *p) {
  if (!owner || !p) {
    return;
  }
  ds_context_free(owner->context, p);
}

ds_status_t ds_str_adopt_safe(ds_str_t *s, char *buf, size_t len, size_t cap,
                              int has_room_for_nul) {
  if (s == NULL || (buf == NULL && (len != 0 || cap != 0))) {
    return DS_ERR_NULL;
  }
  if (cap < len) {
    return DS_ERR_RANGE;
  }
  if (buf != NULL && !has_room_for_nul && len == cap) {
    /* Copy. The caller retains the external buffer. */
    return ds_str_assign(s, buf, len);
  }
  return ds_str_adopt(s, buf, len, cap);
}

ds_status_t ds_str_clone_with(const ds_str_t *s, bool keep_capacity,
                              ds_context_t *context, ds_str_t **out) {
  ds_str_t *copy;
  ds_status_t st;
  if (out == NULL) {
    return DS_ERR_NULL;
  }
  *out = NULL;
  if (s == NULL) {
    return DS_ERR_NULL;
  }
  st = ds_str_create_context(context != NULL ? context : s->context, &copy);
  if (st != DS_OK) {
    return st;
  }
  st = ds_str_reserve(copy, keep_capacity ? s->cap : s->len);
  if (st == DS_OK) {
    st = ds_str_assign(copy, s->buf, s->len);
  }
  if (st != DS_OK) {
    ds_str_destroy(copy);
    return st;
  }
  *out = copy;
  return DS_OK;
}

size_t ds_str_len(const ds_str_t *s) { return s != NULL ? s->len : 0; }

size_t ds_str_cap(const ds_str_t *s) { return s != NULL ? s->cap : 0; }

const char *ds_str_cstr(const ds_str_t *s) {
  return s != NULL && s->buf != NULL ? s->buf : "";
}

char *ds_str_data(ds_str_t *s) { return s != NULL ? s->buf : NULL; }
