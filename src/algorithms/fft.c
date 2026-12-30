#include "core/requests.h"
#include <dsa/algorithms/fft.h>
#include <dsa/core/checked.h>
#include <limits.h>
#include <math.h>
#include <string.h>

static const double FT_PI = 3.14159265358979323846;

/* Both arguments are reduced. Advance the phase without ever forming
 * j*k or k*k, which overflow well before a transform fills memory. */
static size_t ft_add(size_t a, size_t b, size_t m) {
  return a >= m - b ? a - (m - b) : a + b;
}

ds_status_t ds_dft(const ds_complex_t *in, ds_complex_t *out, size_t n,
                   bool inverse) {
  size_t j;
  size_t k;
  double ang;
  double s = inverse ? 2.0 : -2.0;
  double re;
  double im;
  if (n > 0 && (in == NULL || out == NULL)) {
    return DS_ERR_NULL;
  }
  if (n > (size_t)-1 / sizeof(*in)) {
    return DS_ERR_OVERFLOW;
  }
  for (k = 0; k < n; k++) {
    size_t phase = 0;
    re = 0.0;
    im = 0.0;
    for (j = 0; j < n; j++) {
      ang = s * FT_PI * (double)phase / (double)n;
      phase = ft_add(phase, k, n);
      re += in[j].re * cos(ang) - in[j].im * sin(ang);
      im += in[j].re * sin(ang) + in[j].im * cos(ang);
    }
    if (inverse) {
      re /= (double)n;
      im /= (double)n;
    }
    out[k].re = re;
    out[k].im = im;
  }
  return DS_OK;
}

static bool ft_pow2(size_t n) { return n != 0 && (n & (n - 1)) == 0; }

/* Radix-2 iterative FFT, no scaling. */
static void ft_radix2(ds_complex_t *a, size_t n, bool inverse) {
  size_t i;
  size_t j = 0;
  size_t bit;
  size_t len;
  size_t k;
  double ang;
  ds_complex_t w;
  ds_complex_t wl;
  ds_complex_t u;
  ds_complex_t v;
  ds_complex_t t;
  for (i = 1; i < n; i++) {
    for (bit = n >> 1; j & bit; bit >>= 1) {
      j ^= bit;
    }
    j ^= bit;
    if (i < j) {
      t = a[i];
      a[i] = a[j];
      a[j] = t;
    }
  }
  for (len = 2; len <= n; len <<= 1) {
    ang = (inverse ? 2.0 : -2.0) * FT_PI / (double)len;
    wl.re = cos(ang);
    wl.im = sin(ang);
    for (i = 0; i < n; i += len) {
      w.re = 1.0;
      w.im = 0.0;
      for (k = 0; k < len / 2; k++) {
        u = a[i + k];
        v.re = a[i + k + len / 2].re * w.re - a[i + k + len / 2].im * w.im;
        v.im = a[i + k + len / 2].re * w.im + a[i + k + len / 2].im * w.re;
        a[i + k].re = u.re + v.re;
        a[i + k].im = u.im + v.im;
        a[i + k + len / 2].re = u.re - v.re;
        a[i + k + len / 2].im = u.im - v.im;
        t.re = w.re * wl.re - w.im * wl.im;
        t.im = w.re * wl.im + w.im * wl.re;
        w = t;
      }
    }
  }
}

/* The chirp has n entries. The two circular convolution vectors
 * each have m entries, the next power of two at least 2n-1. */
ds_status_t ds_fft_workspace_size(size_t n, size_t *out_count) {
  size_t m = 1;
  size_t capacity = (size_t)-1 / sizeof(ds_complex_t);
  if (out_count == NULL) {
    return DS_ERR_NULL;
  }
  if (n > capacity) {
    return DS_ERR_OVERFLOW;
  }
  if (n <= 1 || ft_pow2(n)) {
    *out_count = 0;
    return DS_OK;
  }
  while (m < 2 * n - 1) {
    if (m > (capacity - n) / 4) {
      return DS_ERR_OVERFLOW;
    }
    m *= 2;
  }
  *out_count = n + 2 * m;
  return DS_OK;
}

static void ft_bluestein(ds_complex_t *a, size_t n, bool inverse,
                         ds_complex_t *w, size_t m) {
  size_t i;
  size_t phase = 0;
  ds_complex_t *x = w + n;
  ds_complex_t *y = x + m;
  double ang;
  double s = inverse ? 1.0 : -1.0;
  ds_complex_t t;
  /* chirp w_k = e^(s i pi k^2 / n), k^2 reduced mod 2n for accuracy */
  for (i = 0; i < n; i++) {
    ang = s * FT_PI * (double)phase / (double)n;
    phase = ft_add(phase, 2 * i + 1, 2 * n);
    w[i].re = cos(ang);
    w[i].im = sin(ang);
  }
  for (i = n; i < m; i++) {
    x[i].re = x[i].im = 0.0;
  }
  for (i = n; i <= m - n; i++) {
    y[i].re = y[i].im = 0.0;
  }
  for (i = 0; i < n; i++) {
    x[i].re = a[i].re * w[i].re - a[i].im * w[i].im;
    x[i].im = a[i].re * w[i].im + a[i].im * w[i].re;
  }
  y[0].re = w[0].re;
  y[0].im = -w[0].im;
  for (i = 1; i < n; i++) {
    y[i].re = y[m - i].re = w[i].re;
    y[i].im = y[m - i].im = -w[i].im;
  }
  ft_radix2(x, m, false);
  ft_radix2(y, m, false);
  for (i = 0; i < m; i++) {
    t.re = x[i].re * y[i].re - x[i].im * y[i].im;
    t.im = x[i].re * y[i].im + x[i].im * y[i].re;
    x[i] = t;
  }
  ft_radix2(x, m, true);
  for (i = 0; i < n; i++) {
    t.re = (x[i].re * w[i].re - x[i].im * w[i].im) / (double)m;
    t.im = (x[i].re * w[i].im + x[i].im * w[i].re) / (double)m;
    a[i] = t;
  }
}

static void ft_run(ds_complex_t *a, size_t n, bool inverse,
                   ds_complex_t *workspace, size_t count) {
  size_t i;
  if (n <= 1) {
    return;
  }
  if (count == 0) {
    ft_radix2(a, n, inverse);
  } else {
    ft_bluestein(a, n, inverse, workspace, (count - n) / 2);
  }
  if (inverse) {
    for (i = 0; i < n; i++) {
      a[i].re /= (double)n;
      a[i].im /= (double)n;
    }
  }
}

ds_status_t ds_fft_with_workspace(ds_complex_t *a, size_t n, bool inverse,
                                  ds_complex_t *workspace, size_t capacity) {
  size_t count;
  ds_status_t st;
  if (n > 0 && a == NULL) {
    return DS_ERR_NULL;
  }
  st = ds_fft_workspace_size(n, &count);
  if (st != DS_OK) {
    return st;
  }
  if (capacity < count) {
    return DS_ERR_RANGE;
  }
  if (count != 0 && workspace == NULL) {
    return DS_ERR_NULL;
  }
  ft_run(a, n, inverse, workspace, count);
  return DS_OK;
}

ds_status_t ds_fft(ds_complex_t *a, size_t n, bool inverse,
                   ds_context_t *context) {
  ds_status_t alloc_status;
  ds_complex_t *workspace = NULL;
  size_t count;
  ds_status_t st;
  if (n > 0 && a == NULL) {
    return DS_ERR_NULL;
  }
  st = ds_fft_workspace_size(n, &count);
  if (st != DS_OK) {
    return st;
  }
  if (count != 0) {
    workspace = (ds_complex_t *)ds_request_array(
        &alloc_status, context, count, sizeof(*workspace));
    if (alloc_status != DS_OK) {
      return alloc_status;
    }
  }
  ft_run(a, n, inverse, workspace, count);
  ds_context_free(context, workspace);
  return DS_OK;
}

/* Two vectors of n elements must fit in one allocation. */
static ds_status_t ft_convolution_size(size_t need, size_t width, size_t *out) {
  size_t n = 1;
  size_t capacity = (size_t)-1 / width / 2;
  while (n < need) {
    if (n > capacity / 2) {
      return DS_ERR_OVERFLOW;
    }
    n *= 2;
  }
  if (n > capacity) {
    return DS_ERR_OVERFLOW;
  }
  *out = n;
  return DS_OK;
}

ds_status_t ds_fft_convolve(const double *a, size_t na, const double *b,
                            size_t nb, double *out, ds_context_t *context) {
  ds_status_t alloc_status;
  size_t n;
  size_t need;
  ds_status_t st;
  size_t i;
  ds_complex_t *fa;
  ds_complex_t *fb;
  ds_complex_t t;
  if ((na > 0 && a == NULL) || (nb > 0 && b == NULL) ||
      (na > 0 && nb > 0 && out == NULL)) {
    return DS_ERR_NULL;
  }
  if (na == 0 || nb == 0) {
    return DS_OK;
  }
  if (!ds_size_add(na, nb - 1, &need)) {
    return DS_ERR_OVERFLOW;
  }
  st = ft_convolution_size(need, sizeof(*fa), &n);
  if (st != DS_OK) {
    return st;
  }
  fa = (ds_complex_t *)ds_request_array(
      &alloc_status, context, n, 2 * sizeof(*fa));
  if (alloc_status != DS_OK) {
    return alloc_status;
  }
  fb = fa + n;
  for (i = 0; i < n; i++) {
    fa[i].re = i < na ? a[i] : 0.0;
    fb[i].re = i < nb ? b[i] : 0.0;
    fa[i].im = fb[i].im = 0.0;
  }
  ft_radix2(fa, n, false);
  ft_radix2(fb, n, false);
  for (i = 0; i < n; i++) {
    t.re = fa[i].re * fb[i].re - fa[i].im * fb[i].im;
    t.im = fa[i].re * fb[i].im + fa[i].im * fb[i].re;
    fa[i] = t;
  }
  ft_radix2(fa, n, true);
  for (i = 0; i < need; i++) {
    out[i] = fa[i].re / (double)n;
  }
  ds_context_free(context, fa);
  return DS_OK;
}

/* ---- number-theoretic transform ------------------------------------------
 */

/* Inputs are already reduced. Use a single product when it fits. */
static unsigned long nt_mul(unsigned long a, unsigned long b) {
#if ULONG_MAX / DS_NTT_MOD >= DS_NTT_MOD
  return (a * b) % DS_NTT_MOD;
#else
  unsigned long r = 0;
  const unsigned long m = DS_NTT_MOD;
  while (b != 0) {
    if (b & 1UL) {
      r += a;
      if (r >= m) {
        r -= m;
      }
    }
    a += a;
    if (a >= m) {
      a -= m;
    }
    b >>= 1;
  }
  return r;
#endif
}

/* n is positive. Each individual shift is valid even for 16-bit size_t. */
static bool nt_too_large(size_t n) {
  return (((n - 1) >> 8) >> 8) >> 7 != 0;
}

static unsigned long nt_pow(unsigned long a, unsigned long e) {
  unsigned long r = 1;
  while (e != 0) {
    if (e & 1UL) {
      r = nt_mul(r, a);
    }
    a = nt_mul(a, a);
    e >>= 1;
  }
  return r;
}

ds_status_t ds_ntt(unsigned long *a, size_t n, bool inverse) {
  size_t i;
  size_t j = 0;
  size_t bit;
  size_t len;
  size_t k;
  unsigned long w;
  unsigned long wl;
  unsigned long u;
  unsigned long v;
  unsigned long t;
  const unsigned long m = DS_NTT_MOD;
  if (n > 0 && a == NULL) {
    return DS_ERR_NULL;
  }
  if (n == 0) {
    return DS_OK;
  }
  if (!ft_pow2(n) || nt_too_large(n)) {
    return DS_ERR_INVALID;
  }
  if (n > (size_t)-1 / sizeof(*a)) {
    return DS_ERR_OVERFLOW;
  }
  for (i = 0; i < n; i++) {
    a[i] %= m;
  }
  for (i = 1; i < n; i++) {
    for (bit = n >> 1; j & bit; bit >>= 1) {
      j ^= bit;
    }
    j ^= bit;
    if (i < j) {
      t = a[i];
      a[i] = a[j];
      a[j] = t;
    }
  }
  for (len = 2; len <= n; len <<= 1) {
    /* 3 is a primitive root of 998244353 */
    wl = nt_pow(3UL, (m - 1) / (unsigned long)len);
    if (inverse) {
      wl = nt_pow(wl, m - 2);
    }
    for (i = 0; i < n; i += len) {
      w = 1;
      for (k = 0; k < len / 2; k++) {
        u = a[i + k];
        v = nt_mul(a[i + k + len / 2], w);
        a[i + k] = u + v >= m ? u + v - m : u + v;
        a[i + k + len / 2] = u >= v ? u - v : u + m - v;
        w = nt_mul(w, wl);
      }
    }
    if (len == n) {
      break;
    }
  }
  if (inverse) {
    t = nt_pow((unsigned long)n % m, m - 2);
    for (i = 0; i < n; i++) {
      a[i] = nt_mul(a[i], t);
    }
  }
  return DS_OK;
}

ds_status_t ds_ntt_convolve(const unsigned long *a, size_t na,
                            const unsigned long *b, size_t nb,
                            unsigned long *out, ds_context_t *context) {
  ds_status_t alloc_status;
  size_t n;
  size_t need;
  ds_status_t st;
  size_t i;
  unsigned long *fa;
  unsigned long *fb;
  if ((na > 0 && a == NULL) || (nb > 0 && b == NULL) ||
      (na > 0 && nb > 0 && out == NULL)) {
    return DS_ERR_NULL;
  }
  if (na == 0 || nb == 0) {
    return DS_OK;
  }
  if (!ds_size_add(na, nb - 1, &need)) {
    return DS_ERR_OVERFLOW;
  }
  if (nt_too_large(need)) {
    return DS_ERR_INVALID;
  }
  st = ft_convolution_size(need, sizeof(*fa), &n);
  if (st != DS_OK) {
    return st;
  }
  fa = (unsigned long *)ds_request_zeroed(
      &alloc_status, context, 2 * n, sizeof(unsigned long));
  if (alloc_status != DS_OK) {
    return alloc_status;
  }
  fb = fa + n;
  for (i = 0; i < na; i++) {
    fa[i] = a[i] % DS_NTT_MOD;
  }
  for (i = 0; i < nb; i++) {
    fb[i] = b[i] % DS_NTT_MOD;
  }
  (void)ds_ntt(fa, n, false);
  (void)ds_ntt(fb, n, false);
  for (i = 0; i < n; i++) {
    fa[i] = nt_mul(fa[i], fb[i]);
  }
  (void)ds_ntt(fa, n, true);
  memcpy(out, fa, need * sizeof(unsigned long));
  ds_context_free(context, fa);
  return DS_OK;
}
