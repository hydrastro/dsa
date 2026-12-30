#include "core/requests.h"
#include "core/reset.h"
#include "core/coordinates.h"
#include "core/spatial_heap.h"
#include <dsa/structures/quadtree.h>
#include <float.h>
#include <string.h>

#define QT_NONE ((size_t)-1)
#define RT_DEPTH_LIMIT 200
#define RT_CELL_WORDS 144

static bool qt_finite(double x) { return x >= -DBL_MAX && x <= DBL_MAX; }

/* Splitting a box with endpoints of opposite signs must not overflow. */
static double rt_half(double lo, double hi) {
  if (lo < 0.0 && hi > 0.0) {
    return (hi + lo) / 2.0;
  }
  return lo + (hi - lo) / 2.0;
}

/* ---- region trees (PR quadtree, octree, bintree)
 * ----------------------------
 */

static double *rt_pt(const ds_regtree_t *t, size_t p) {
  return t->coord + p * t->dim;
}

ds_status_t ds_regtree_init(ds_regtree_t *t, size_t dim,
                            ds_regtree_mode_t mode, const double *lo,
                            const double *hi, size_t bucket, size_t max_depth,
                            ds_context_t *context) {
  size_t a;
  if (t == NULL || lo == NULL || hi == NULL) {
    return DS_ERR_NULL;
  }
  if (dim == 0 || dim > DS_REGTREE_MAX_DIM || bucket == 0 ||
      ((int)mode != DS_REGTREE_ALL_AXES && mode != DS_REGTREE_BINTREE)) {
    return DS_ERR_INVALID;
  }
  for (a = 0; a < dim; a++) {
    if (!qt_finite(lo[a]) || !qt_finite(hi[a]) || !(lo[a] < hi[a])) {
      return DS_ERR_INVALID;
    }
  }
  DS_RESET_OBJECT(ds_regtree_t, *t);
  t->dim = dim;
  t->mode = mode;
  t->fanout = mode == DS_REGTREE_ALL_AXES ? (size_t)1 << dim : 2;
  t->bucket = bucket;
  t->max_depth = max_depth == 0 ? 32 : max_depth;
  if (t->max_depth > RT_DEPTH_LIMIT) {
    t->max_depth = RT_DEPTH_LIMIT;
  }
  for (a = 0; a < dim; a++) {
    t->lo[a] = lo[a];
    t->hi[a] = hi[a];
  }
  t->node_free = QT_NONE;
  t->point_free = QT_NONE;
  t->context = context != NULL ? context : ds_default_context();
  /* node 0: the root leaf */
  t->child = (size_t *)ds_context_alloc(context, 16 * 4 * sizeof(size_t));
  t->depth = (unsigned char *)ds_context_alloc(context, 16);
  if (t->child == NULL || t->depth == NULL) {
    ds_regtree_destroy(t);
    return DS_ERR_ALLOC;
  }
  t->parent = t->child + 16;
  t->count = t->parent + 16;
  t->head = t->count + 16;
  t->node_capacity = 16;
  t->nodes = 1;
  t->child[0] = QT_NONE;
  t->parent[0] = QT_NONE;
  t->count[0] = 0;
  t->head[0] = QT_NONE;
  t->depth[0] = 0;
  return DS_OK;
}

void ds_regtree_destroy(ds_regtree_t *t) {
  if (t == NULL) {
    return;
  }
  ds_context_free(t->context, t->child);
  ds_context_free(t->context, t->depth);
  ds_context_free(t->context, t->coord);
  ds_context_free(t->context, t->value);
  ds_context_free(t->context, t->pnext);
  DS_RESET_OBJECT(ds_regtree_t, *t);
}

size_t ds_regtree_size(const ds_regtree_t *t) {
  return t == NULL ? 0 : t->size;
}

/* A block of `fanout` consecutive leaf nodes. */
static ds_status_t rt_block(ds_regtree_t *t, size_t *out) {
  size_t first;
  size_t cap;
  size_t i;
  if (t->node_free != QT_NONE) {
    first = t->node_free;
    t->node_free = t->child[first];
  } else {
    if (t->nodes + t->fanout > t->node_capacity) {
      size_t *nc;
      unsigned char *nd;
      cap = t->node_capacity;
      while (cap < t->nodes + t->fanout) {
        cap *= 2;
      }
      if (cap > ((size_t)-1) / (4 * sizeof(size_t))) {
        return DS_ERR_OVERFLOW;
      }
      nc = (size_t *)ds_context_alloc_array(
          t->context, cap, 4 * sizeof(size_t));
      nd = (unsigned char *)ds_context_alloc(t->context, cap);
      if (nc == NULL || nd == NULL) {
        ds_context_free(t->context, nc);
        ds_context_free(t->context, nd);
        return DS_ERR_ALLOC;
      }
      memcpy(nc, t->child, t->nodes * sizeof(size_t));
      memcpy(nc + cap, t->parent, t->nodes * sizeof(size_t));
      memcpy(nc + 2 * cap, t->count, t->nodes * sizeof(size_t));
      memcpy(nc + 3 * cap, t->head, t->nodes * sizeof(size_t));
      memcpy(nd, t->depth, t->nodes);
      ds_context_free(t->context, t->child);
      ds_context_free(t->context, t->depth);
      t->child = nc;
      t->parent = nc + cap;
      t->count = nc + 2 * cap;
      t->head = nc + 3 * cap;
      t->depth = nd;
      t->node_capacity = cap;
    }
    first = t->nodes;
    t->nodes += t->fanout;
  }
  for (i = 0; i < t->fanout; i++) {
    t->child[first + i] = QT_NONE;
    t->count[first + i] = 0;
    t->head[first + i] = QT_NONE;
  }
  *out = first;
  return DS_OK;
}

/* Which child of a node (with cell box lo/hi at depth dep) holds p, and
 * narrow the box to it. */
static size_t rt_which(const ds_regtree_t *t, const double *p, double *lo,
                       double *hi, size_t dep) {
  size_t a;
  size_t c = 0;
  double mid;
  if (t->mode == DS_REGTREE_BINTREE) {
    a = dep % t->dim;
    mid = rt_half(lo[a], hi[a]);
    if (p[a] >= mid) {
      lo[a] = mid;
      return 1;
    }
    hi[a] = mid;
    return 0;
  }
  for (a = 0; a < t->dim; a++) {
    mid = rt_half(lo[a], hi[a]);
    if (p[a] >= mid) {
      c |= (size_t)1 << a;
      lo[a] = mid;
    } else {
      hi[a] = mid;
    }
  }
  return c;
}

/* Box of child c of a node with box lo/hi at depth dep (in place). */
static void rt_child_box(const ds_regtree_t *t, size_t c, double *lo,
                         double *hi, size_t dep) {
  size_t a;
  double mid;
  if (t->mode == DS_REGTREE_BINTREE) {
    a = dep % t->dim;
    mid = rt_half(lo[a], hi[a]);
    if (c) {
      lo[a] = mid;
    } else {
      hi[a] = mid;
    }
    return;
  }
  for (a = 0; a < t->dim; a++) {
    mid = rt_half(lo[a], hi[a]);
    if ((c >> a) & 1u) {
      lo[a] = mid;
    } else {
      hi[a] = mid;
    }
  }
}

static ds_status_t rt_point(ds_regtree_t *t, const double *p, size_t value,
                            size_t *out) {
  ds_status_t alloc_status;
  size_t i;
  size_t cap;
  void *q;
  if (t->point_free != QT_NONE) {
    i = t->point_free;
    t->point_free = t->pnext[i];
  } else {
    if (t->points == t->point_capacity) {
      if (t->point_capacity > (size_t)-1 / 2) {
        return DS_ERR_OVERFLOW;
      }
      cap = t->point_capacity < 16 ? 16 : t->point_capacity * 2;
      if (cap > ((size_t)-1) / (t->dim * sizeof(double))) {
        return DS_ERR_OVERFLOW;
      }
      q = ds_request_resize(
          &alloc_status, t->context, t->coord, t->point_capacity, cap,
          t->dim * sizeof(double));
      if (alloc_status != DS_OK) {
        return alloc_status;
      }
      t->coord = (double *)q;
      q = ds_request_resize(
          &alloc_status, t->context, t->value, t->point_capacity, cap,
          sizeof(size_t));
      if (alloc_status != DS_OK) {
        return alloc_status;
      }
      t->value = (size_t *)q;
      q = ds_request_resize(
          &alloc_status, t->context, t->pnext, t->point_capacity, cap,
          sizeof(size_t));
      if (alloc_status != DS_OK) {
        return alloc_status;
      }
      t->pnext = (size_t *)q;
      t->point_capacity = cap;
    }
    i = t->points++;
  }
  memcpy(rt_pt(t, i), p, t->dim * sizeof(double));
  t->value[i] = value;
  *out = i;
  return DS_OK;
}

ds_status_t ds_regtree_insert(ds_regtree_t *t, const double *point,
                              size_t value) {
  double lo[DS_REGTREE_MAX_DIM];
  double hi[DS_REGTREE_MAX_DIM];
  size_t v = 0;
  size_t p;
  size_t a;
  size_t blk;
  size_t q;
  size_t nq;
  size_t c;
  double saved[DS_REGTREE_MAX_DIM];
  ds_status_t st;
  if (t == NULL || point == NULL) {
    return DS_ERR_NULL;
  }
  for (a = 0; a < t->dim; a++) {
    if (!(point[a] >= t->lo[a] && point[a] <= t->hi[a])) {
      return DS_ERR_RANGE;
    }
    lo[a] = t->lo[a];
    hi[a] = t->hi[a];
  }
  /* A point borrowed from this tree can move when the pool grows. */
  memcpy(saved, point, t->dim * sizeof(double));
  point = saved;
  st = rt_point(t, point, value, &p);
  if (st != DS_OK) {
    return st;
  }
  while (t->child[v] != QT_NONE) {
    t->count[v]++;
    v = t->child[v] + rt_which(t, point, lo, hi, t->depth[v]);
  }
  t->pnext[p] = t->head[v];
  t->head[v] = p;
  t->count[v]++;
  t->size++;
  /* split while the leaf overflows (only one child can, b + 1 points) */
  while (t->count[v] > t->bucket && t->depth[v] < t->max_depth) {
    st = rt_block(t, &blk);
    if (st != DS_OK) {
      return DS_OK; /* stays an oversized leaf */
    }
    for (c = 0; c < t->fanout; c++) {
      t->parent[blk + c] = v;
      t->depth[blk + c] = (unsigned char)(t->depth[v] + 1);
    }
    for (q = t->head[v]; q != QT_NONE; q = nq) {
      double l2[DS_REGTREE_MAX_DIM];
      double h2[DS_REGTREE_MAX_DIM];
      nq = t->pnext[q];
      memcpy(l2, lo, t->dim * sizeof(double));
      memcpy(h2, hi, t->dim * sizeof(double));
      c = blk + rt_which(t, rt_pt(t, q), l2, h2, t->depth[v]);
      t->pnext[q] = t->head[c];
      t->head[c] = q;
      t->count[c]++;
    }
    t->head[v] = QT_NONE;
    t->child[v] = blk;
    for (c = 0; c < t->fanout && t->count[blk + c] <= t->bucket; c++) {
    }
    if (c == t->fanout) {
      break;
    }
    rt_child_box(t, c, lo, hi, t->depth[v]);
    v = blk + c;
  }
  return DS_OK;
}

ds_status_t ds_regtree_remove(ds_regtree_t *t, const double *point,
                              size_t value) {
  double lo[DS_REGTREE_MAX_DIM];
  double hi[DS_REGTREE_MAX_DIM];
  size_t v = 0;
  size_t a;
  size_t q;
  size_t prev = QT_NONE;
  size_t u;
  if (t == NULL || point == NULL) {
    return DS_ERR_NULL;
  }
  for (a = 0; a < t->dim; a++) {
    if (!(point[a] >= t->lo[a] && point[a] <= t->hi[a])) {
      return DS_NOT_FOUND;
    }
    lo[a] = t->lo[a];
    hi[a] = t->hi[a];
  }
  while (t->child[v] != QT_NONE) {
    v = t->child[v] + rt_which(t, point, lo, hi, t->depth[v]);
  }
  for (q = t->head[v]; q != QT_NONE; prev = q, q = t->pnext[q]) {
    if (t->value[q] == value &&
        ds_coordinates_equal(rt_pt(t, q), point, t->dim)) {
      break;
    }
  }
  if (q == QT_NONE) {
    return DS_NOT_FOUND;
  }
  if (prev == QT_NONE) {
    t->head[v] = t->pnext[q];
  } else {
    t->pnext[prev] = t->pnext[q];
  }
  t->pnext[q] = t->point_free;
  t->point_free = q;
  t->size--;
  for (u = v; u != QT_NONE; u = t->parent[u]) {
    t->count[u]--;
  }
  /* collapse the topmost ancestor that fits in one bucket */
  q = QT_NONE;
  for (u = t->parent[v]; u != QT_NONE; u = t->parent[u]) {
    if (t->count[u] <= t->bucket) {
      q = u;
    }
  }
  if (q == QT_NONE) {
    return DS_OK;
  }
  /* Walk bottom-up. Release each sibling block only after the last
   * child. The parent link is still available when leaving a block. */
  v = q;
  t->head[q] = QT_NONE;
  for (;;) {
    while (t->child[v] != QT_NONE) {
      v = t->child[v];
    }
    while (t->head[v] != QT_NONE) {
      size_t r = t->head[v];
      t->head[v] = t->pnext[r];
      t->pnext[r] = t->head[q];
      t->head[q] = r;
    }
    while (v != q) {
      size_t parent = t->parent[v];
      size_t block = t->child[parent];
      if (v - block + 1 < t->fanout) {
        ++v;
        break;
      }
      t->child[block] = t->node_free;
      t->node_free = block;
      v = parent;
    }
    if (v == q) {
      break;
    }
  }
  t->child[q] = QT_NONE;
  return DS_OK;
}

static bool rt_inside(const ds_regtree_t *t, const double *p,
                      const double *qlo, const double *qhi) {
  size_t a;
  for (a = 0; a < t->dim; a++) {
    if (p[a] < qlo[a] || p[a] > qhi[a]) {
      return false;
    }
  }
  return true;
}

static double rt_mindist2(const ds_regtree_t *t, const double *q,
                          const double *lo, const double *hi) {
  size_t a;
  double s = 0.0;
  double d;
  for (a = 0; a < t->dim; a++) {
    d = q[a] < lo[a] ? lo[a] - q[a] : (q[a] > hi[a] ? q[a] - hi[a] : 0.0);
    s += d * d;
  }
  return s;
}

typedef struct rt_request {
  const double *lo; /* query point for nearest */
  const double *hi;
  ds_spatial_visit_func_t visit;
  void *user;
  size_t count;
  size_t k; /* zero for a window query or count */
  double *dist;
  size_t *ids;
} rt_request_t;

static bool rt_skip(const ds_regtree_t *t, size_t v, const double *cell,
                    rt_request_t *r) {
  const double *hi = cell + t->dim;
  bool covered = true;
  size_t a;
  if (t->count[v] == 0) {
    return true;
  }
  if (r->k != 0) {
    return r->count == r->k &&
           rt_mindist2(t, r->lo, cell, hi) >= r->dist[0];
  }
  for (a = 0; a < t->dim; ++a) {
    if (hi[a] < r->lo[a] || cell[a] > r->hi[a]) {
      return true;
    }
    if (cell[a] < r->lo[a] || hi[a] > r->hi[a]) {
      covered = false;
    }
  }
  if (covered && r->visit == NULL) {
    r->count += t->count[v];
    return true;
  }
  return false;
}

static ds_status_t rt_report(const ds_regtree_t *t, size_t v,
                             rt_request_t *r) {
  size_t p;
  for (p = t->head[v]; p != QT_NONE; p = t->pnext[p]) {
    const double *point = rt_pt(t, p);
    if (r->k != 0) {
      double d2 = 0.0;
      size_t a;
      for (a = 0; a < t->dim; ++a) {
        double delta = point[a] - r->lo[a];
        d2 += delta * delta;
      }
      spatial_offer(r->ids, r->dist, &r->count, r->k, p, d2);
    } else if (rt_inside(t, point, r->lo, r->hi)) {
      ++r->count;
      if (r->visit != NULL && !r->visit(point, t->value[p], r->user)) {
        return DS_STOP;
      }
    }
  }
  return DS_OK;
}

/* A path contains at most 200 child numbers, each in [0,255]. Save
 * complete cells at regular intervals and replay the intervening splits
 * on ascent. With the default 2D depth, every parent cell is cached.
 * Replaying the same midpoint operations preserves rounding at boundaries. */
static ds_status_t rt_walk(const ds_regtree_t *t, rt_request_t *r) {
  double saved[RT_CELL_WORDS];
  double cell[2 * DS_REGTREE_MAX_DIM];
  unsigned char path[RT_DEPTH_LIMIT];
  unsigned char first[RT_DEPTH_LIMIT];
  size_t v = 0;
  size_t d = t->dim;
  size_t width = 2 * d;
  size_t dep = 0;
  size_t next = 0;
  size_t stride;
  size_t axis;
  if (t->nodes == 0 || d == 0 || t->max_depth == 0) {
    return DS_ERR_STATE;
  }
  for (axis = 0; axis < d; ++axis) {
    if (r->k == 0) {
      if (!(r->lo[axis] <= r->hi[axis])) {
        return DS_OK;
      }
    } else if (!qt_finite(r->lo[axis])) {
      return DS_ERR_RANGE;
    }
  }
  stride = 1 + (t->max_depth - 1) / (RT_CELL_WORDS / width);
  memcpy(cell, t->lo, d * sizeof(double));
  memcpy(cell + d, t->hi, d * sizeof(double));
  for (;;) {
    if (next == 0) {
      if (rt_skip(t, v, cell, r)) {
        next = t->fanout;
      } else if (t->child[v] == QT_NONE) {
        ds_status_t st = rt_report(t, v, r);
        if (st != DS_OK) {
          return st;
        }
        next = t->fanout;
      } else {
        if (dep % stride == 0) {
          memcpy(saved + (dep / stride) * width, cell, width * sizeof(double));
        }
        first[dep] = 0;
        if (r->k != 0) {
          double copy[2 * DS_REGTREE_MAX_DIM];
          memcpy(copy, cell, width * sizeof(double));
          first[dep] = (unsigned char)rt_which(t, r->lo, copy, copy + d, dep);
        }
      }
    }
    /* XOR visits the query's own cell first, then each sibling once. */
    while (next < t->fanout &&
           t->count[t->child[v] + (next ^ first[dep])] == 0) {
      ++next;
    }
    if (next < t->fanout) {
      size_t c = next ^ first[dep];
      path[dep] = (unsigned char)c;
      rt_child_box(t, c, cell, cell + d, dep);
      v = t->child[v] + c;
      ++dep;
      next = 0;
    } else {
      size_t i;
      if (dep == 0) {
        return DS_OK;
      }
      v = t->parent[v];
      --dep;
      next = (size_t)(path[dep] ^ first[dep]) + 1;
      if (next < t->fanout) {
        memcpy(cell, saved + (dep / stride) * width, width * sizeof(double));
        for (i = dep - dep % stride; i < dep; ++i) {
          rt_child_box(t, path[i], cell, cell + d, i);
        }
      }
    }
  }
}

ds_status_t ds_regtree_query(const ds_regtree_t *t, const double *qlo,
                             const double *qhi, ds_spatial_visit_func_t visit,
                             void *user) {
  rt_request_t r = {0};
  if (t == NULL || qlo == NULL || qhi == NULL || visit == NULL) {
    return DS_ERR_NULL;
  }
  r.lo = qlo;
  r.hi = qhi;
  r.visit = visit;
  r.user = user;
  return rt_walk(t, &r);
}

size_t ds_regtree_count(const ds_regtree_t *t, const double *qlo,
                        const double *qhi) {
  rt_request_t r = {0};
  if (t == NULL || qlo == NULL || qhi == NULL) {
    return 0;
  }
  r.lo = qlo;
  r.hi = qhi;
  (void)rt_walk(t, &r);
  return r.count;
}

size_t ds_regtree_leaves(const ds_regtree_t *t) {
  size_t f;
  size_t active;
  if (t == NULL || t->nodes == 0) {
    return 0;
  }
  active = t->nodes;
  for (f = t->node_free; f != QT_NONE; f = t->child[f]) {
    active -= t->fanout;
  }
  /* Every internal node owns one full child block. */
  return active - (active - 1) / t->fanout;
}

ds_status_t ds_regtree_nearest(const ds_regtree_t *t, const double *q, size_t k,
                               double *out_points, size_t *out_values,
                               size_t *out_found) {
  rt_request_t r = {0};
  ds_status_t st;
  size_t i;
  if (t == NULL || q == NULL || out_found == NULL ||
      (k > 0 && (out_points == NULL || out_values == NULL))) {
    return DS_ERR_NULL;
  }
  *out_found = 0;
  if (k == 0 || t->size == 0) {
    return DS_OK;
  }
  r.lo = q;
  r.k = k;
  r.dist = out_points;
  r.ids = out_values;
  st = rt_walk(t, &r);
  if (st != DS_OK) {
    return st;
  }
  /* Each point occupies at least one double. Expanding in reverse keeps
   * the remaining distance heap intact. */
  for (i = r.count; i > 0; --i) {
    size_t p;
    spatial_extract(r.ids, r.dist, i);
    p = r.ids[i - 1];
    memcpy(out_points + (i - 1) * t->dim, rt_pt(t, p), t->dim * sizeof(double));
    out_values[i - 1] = t->value[p];
  }
  *out_found = r.count;
  return DS_OK;
}

/* ---- point quadtree
 * ---------------------------------------------------------- */

ds_status_t ds_point_quadtree_init(ds_point_quadtree_t *t,
                                   ds_context_t *context) {
  if (t == NULL) {
    return DS_ERR_NULL;
  }
  DS_RESET_OBJECT(ds_point_quadtree_t, *t);
  t->root = QT_NONE;
  t->free_list = QT_NONE;
  t->context = context != NULL ? context : ds_default_context();
  return DS_OK;
}

void ds_point_quadtree_destroy(ds_point_quadtree_t *t) {
  if (t == NULL) {
    return;
  }
  ds_context_free(t->context, t->x);
  ds_context_free(t->context, t->y);
  ds_context_free(t->context, t->value);
  ds_context_free(t->context, t->child);
  ds_context_free(t->context, t->parent);
  ds_point_quadtree_init(t, t->context);
}

size_t ds_point_quadtree_size(const ds_point_quadtree_t *t) {
  return t == NULL ? 0 : t->size;
}

static size_t pq_quad(const ds_point_quadtree_t *t, size_t v, double x,
                      double y) {
  bool east = x >= t->x[v];
  bool north = y >= t->y[v];
  return north ? (east ? 0 : 1) : (east ? 3 : 2);
}

/* Link node n (coordinates set) into the tree. */
static void pq_link(ds_point_quadtree_t *t, size_t n) {
  size_t v = t->root;
  size_t c;
  t->child[4 * n] = t->child[4 * n + 1] = t->child[4 * n + 2] =
      t->child[4 * n + 3] = QT_NONE;
  if (v == QT_NONE) {
    t->root = n;
    t->parent[n] = QT_NONE;
    return;
  }
  for (;;) {
    c = pq_quad(t, v, t->x[n], t->y[n]);
    if (t->child[4 * v + c] == QT_NONE) {
      t->child[4 * v + c] = n;
      t->parent[n] = v;
      return;
    }
    v = t->child[4 * v + c];
  }
}

ds_status_t ds_point_quadtree_insert(ds_point_quadtree_t *t, double x,
                                     double y, size_t value) {
  ds_status_t alloc_status;
  size_t n;
  size_t cap;
  void *p;
  if (t == NULL) {
    return DS_ERR_NULL;
  }
  if (!qt_finite(x) || !qt_finite(y)) {
    return DS_ERR_RANGE;
  }
  if (t->free_list != QT_NONE) {
    n = t->free_list;
    t->free_list = t->child[4 * n];
  } else {
    if (t->nodes == t->capacity) {
      cap = t->capacity < 16 ? 16 : t->capacity * 2;
      if (cap > ((size_t)-1) / (4 * sizeof(size_t))) {
        return DS_ERR_OVERFLOW;
      }
      p = ds_request_resize(
          &alloc_status, t->context, t->x, t->capacity, cap, sizeof(double));
      if (alloc_status != DS_OK) {
        return alloc_status;
      }
      t->x = (double *)p;
      p = ds_request_resize(
          &alloc_status, t->context, t->y, t->capacity, cap, sizeof(double));
      if (alloc_status != DS_OK) {
        return alloc_status;
      }
      t->y = (double *)p;
      p = ds_request_resize(
          &alloc_status, t->context, t->value, t->capacity, cap,
          sizeof(size_t));
      if (alloc_status != DS_OK) {
        return alloc_status;
      }
      t->value = (size_t *)p;
      p = ds_request_resize(
          &alloc_status, t->context, t->parent, t->capacity, cap,
          sizeof(size_t));
      if (alloc_status != DS_OK) {
        return alloc_status;
      }
      t->parent = (size_t *)p;
      p = ds_request_resize(
          &alloc_status, t->context, t->child,
          4 * t->capacity * sizeof(size_t), 4 * cap * sizeof(size_t), 1);
      if (alloc_status != DS_OK) {
        return alloc_status;
      }
      t->child = (size_t *)p;
      t->capacity = cap;
    }
    n = t->nodes++;
  }
  t->x[n] = x;
  t->y[n] = y;
  t->value[n] = value;
  pq_link(t, n);
  t->size++;
  return DS_OK;
}

static bool pq_same(double a, double b) { return a <= b && a >= b; }

ds_status_t ds_point_quadtree_find(const ds_point_quadtree_t *t, double x,
                                   double y, size_t *out_value) {
  size_t v;
  if (t == NULL) {
    return DS_ERR_NULL;
  }
  for (v = t->root; v != QT_NONE; v = t->child[4 * v + pq_quad(t, v, x, y)]) {
    if (pq_same(t->x[v], x) && pq_same(t->y[v], y)) {
      if (out_value != NULL) {
        *out_value = t->value[v];
      }
      return DS_OK;
    }
  }
  return DS_NOT_FOUND;
}

ds_status_t ds_point_quadtree_remove(ds_point_quadtree_t *t, double x,
                                     double y, size_t value) {
  size_t v;
  size_t top = QT_NONE;
  size_t count = 0;
  size_t *slot;
  size_t w;
  size_t c;
  if (t == NULL) {
    return DS_ERR_NULL;
  }
  for (v = t->root; v != QT_NONE; v = t->child[4 * v + pq_quad(t, v, x, y)]) {
    if (pq_same(t->x[v], x) && pq_same(t->y[v], y) && t->value[v] == value) {
      break;
    }
  }
  if (v == QT_NONE) {
    return DS_NOT_FOUND;
  }
  if (t->parent[v] == QT_NONE) {
    slot = &t->root;
  } else {
    size_t parent = t->parent[v];
    slot = &t->child[4 * parent + pq_quad(t, parent, x, y)];
  }
  /* Detached nodes can lend us their parent links as a work list. */
  for (c = 0; c < 4; ++c) {
    size_t child = t->child[4 * v + c];
    if (child != QT_NONE) {
      t->parent[child] = top;
      top = child;
      ++count;
    }
  }
  *slot = QT_NONE;
  if (count == 1) {
    /* The whole branch still belongs in the same quadrant. This also
     * avoids rebuilding long chains of equal points on each removal. */
    *slot = top;
    t->parent[top] = t->parent[v];
  } else {
    while (top != QT_NONE) {
      w = top;
      top = t->parent[w];
      for (c = 0; c < 4; ++c) {
        size_t child = t->child[4 * w + c];
        if (child != QT_NONE) {
          t->parent[child] = top;
          top = child;
        }
      }
      pq_link(t, w);
    }
  }
  t->child[4 * v] = t->free_list;
  t->free_list = v;
  t->size--;
  return DS_OK;
}

/* Return from a child by recovering its quadrant from its coordinates.
 * This holds for duplicates as well, which always go northeast. */
ds_status_t ds_point_quadtree_query(const ds_point_quadtree_t *t, double xlo,
                                    double ylo, double xhi, double yhi,
                                    ds_spatial_visit_func_t visit,
                                    void *user) {
  size_t next = 0;
  size_t v;
  if (t == NULL || visit == NULL) {
    return DS_ERR_NULL;
  }
  v = t->root;
  while (v != QT_NONE) {
    double x = t->x[v];
    double y = t->y[v];
    if (next == 0 && x >= xlo && x <= xhi && y >= ylo && y <= yhi) {
      double point[2];
      point[0] = x;
      point[1] = y;
      if (!visit(point, t->value[v], user)) {
        return DS_STOP;
      }
    }
    if (next < 4) {
      size_t c = 3 - next++;
      size_t child = t->child[4 * v + c];
      if (child != QT_NONE && ((c == 0 || c == 3) ? xhi >= x : xlo < x) &&
          (c < 2 ? yhi >= y : ylo < y)) {
        v = child;
        next = 0;
      }
    } else {
      v = t->parent[v];
      if (v != QT_NONE) {
        next = 4 - pq_quad(t, v, x, y);
      }
    }
  }
  return DS_OK;
}

ds_status_t ds_point_quadtree_nearest(const ds_point_quadtree_t *t, double x,
                                      double y, double *out_x, double *out_y,
                                      size_t *out_value) {
  size_t v;
  size_t next = 0;
  size_t best = QT_NONE;
  double bd = DBL_MAX;
  if (t == NULL || out_x == NULL || out_y == NULL || out_value == NULL) {
    return DS_ERR_NULL;
  }
  if (!qt_finite(x) || !qt_finite(y)) {
    return DS_ERR_RANGE;
  }
  v = t->root;
  if (v == QT_NONE) {
    return DS_EMPTY;
  }
  while (v != QT_NONE) {
    double dx = x - t->x[v];
    double dy = y - t->y[v];
    if (next == 0) {
      double d2 = dx * dx + dy * dy;
      if (best == QT_NONE || d2 < bd) {
        bd = d2;
        best = v;
        if (bd <= 0.0) {
          break;
        }
      }
    }
    if (next < 4) {
      size_t c = next++ ^ pq_quad(t, v, x, y);
      size_t child = t->child[4 * v + c];
      if (child == QT_NONE) {
        continue;
      }
      /* The quadrant alone gives a lower bound. Visit the quadrant
       * containing the query first and prune against the current best. */
      if ((c == 0 || c == 3) ? dx >= 0.0 : dx <= 0.0) {
        dx = 0.0;
      }
      if (c < 2 ? dy >= 0.0 : dy <= 0.0) {
        dy = 0.0;
      }
      if (dx * dx + dy * dy < bd) {
        v = child;
        next = 0;
      }
    } else {
      size_t child = v;
      v = t->parent[v];
      if (v != QT_NONE) {
        size_t c = pq_quad(t, v, t->x[child], t->y[child]);
        next = (c ^ pq_quad(t, v, x, y)) + 1;
      }
    }
  }
  *out_x = t->x[best];
  *out_y = t->y[best];
  *out_value = t->value[best];
  return DS_OK;
}

/* ---- linear quadtree
 * --------------------------------------------------------- */

static unsigned long lq_spread(unsigned v) {
  unsigned long x = (unsigned long)(v & 0xFFFFu);
  x = (x | (x << 8)) & 0x00FF00FFUL;
  x = (x | (x << 4)) & 0x0F0F0F0FUL;
  x = (x | (x << 2)) & 0x33333333UL;
  x = (x | (x << 1)) & 0x55555555UL;
  return x;
}

static unsigned lq_gather(unsigned long x) {
  x &= 0x55555555UL;
  x = (x | (x >> 1)) & 0x33333333UL;
  x = (x | (x >> 2)) & 0x0F0F0F0FUL;
  x = (x | (x >> 4)) & 0x00FF00FFUL;
  x = (x | (x >> 8)) & 0x0000FFFFUL;
  return (unsigned)x;
}

static unsigned long lq_code(unsigned x, unsigned y) {
  return lq_spread(x) | (lq_spread(y) << 1);
}

ds_status_t ds_linear_quadtree_init(ds_linear_quadtree_t *t,
                                    ds_context_t *context) {
  if (t == NULL) {
    return DS_ERR_NULL;
  }
  DS_RESET_OBJECT(ds_linear_quadtree_t, *t);
  t->context = context != NULL ? context : ds_default_context();
  return DS_OK;
}

void ds_linear_quadtree_destroy(ds_linear_quadtree_t *t) {
  if (t == NULL) {
    return;
  }
  ds_context_free(t->context, t->code);
  ds_context_free(t->context, t->value);
  t->code = NULL;
  t->value = NULL;
  t->size = t->capacity = 0;
}

size_t ds_linear_quadtree_size(const ds_linear_quadtree_t *t) {
  return t == NULL ? 0 : t->size;
}

/* First index with code >= k. */
static size_t lq_lower(const ds_linear_quadtree_t *t, unsigned long k) {
  size_t lo = 0;
  size_t hi = t->size;
  size_t mid;
  while (lo < hi) {
    mid = lo + (hi - lo) / 2;
    if (t->code[mid] < k) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return lo;
}

ds_status_t ds_linear_quadtree_insert(ds_linear_quadtree_t *t, unsigned x,
                                      unsigned y, size_t value) {
  ds_status_t alloc_status;
  unsigned long k;
  size_t i;
  size_t cap;
  void *p;
  if (t == NULL) {
    return DS_ERR_NULL;
  }
  if (x > 0xFFFFu || y > 0xFFFFu) {
    return DS_ERR_RANGE;
  }
  if (t->size == t->capacity) {
    cap = t->capacity < 16 ? 16 : t->capacity * 2;
    if (cap > ((size_t)-1) / sizeof(unsigned long)) {
      return DS_ERR_OVERFLOW;
    }
    p = ds_request_resize(
        &alloc_status, t->context, t->code, t->capacity, cap,
        sizeof(unsigned long));
    if (alloc_status != DS_OK) {
      return alloc_status;
    }
    t->code = (unsigned long *)p;
    p = ds_request_resize(
        &alloc_status, t->context, t->value, t->capacity, cap, sizeof(size_t));
    if (alloc_status != DS_OK) {
      return alloc_status;
    }
    t->value = (size_t *)p;
    t->capacity = cap;
  }
  k = lq_code(x, y);
  i = lq_lower(t, k + 1); /* after equal codes */
  memmove(t->code + i + 1, t->code + i, (t->size - i) * sizeof(unsigned long));
  memmove(t->value + i + 1, t->value + i, (t->size - i) * sizeof(size_t));
  t->code[i] = k;
  t->value[i] = value;
  t->size++;
  return DS_OK;
}

ds_status_t ds_linear_quadtree_remove(ds_linear_quadtree_t *t, unsigned x,
                                      unsigned y, size_t value) {
  unsigned long k;
  size_t i;
  if (t == NULL) {
    return DS_ERR_NULL;
  }
  if (x > 0xFFFFu || y > 0xFFFFu) {
    return DS_NOT_FOUND;
  }
  k = lq_code(x, y);
  for (i = lq_lower(t, k); i < t->size && t->code[i] == k; i++) {
    if (t->value[i] == value) {
      memmove(t->code + i, t->code + i + 1,
              (t->size - i - 1) * sizeof(unsigned long));
      memmove(t->value + i, t->value + i + 1,
              (t->size - i - 1) * sizeof(size_t));
      t->size--;
      return DS_OK;
    }
  }
  return DS_NOT_FOUND;
}

ds_status_t ds_linear_quadtree_query(const ds_linear_quadtree_t *t,
                                     unsigned xlo, unsigned ylo, unsigned xhi,
                                     unsigned yhi,
                                     bool (*visit)(unsigned x, unsigned y,
                                                   size_t value, void *user),
                                     void *user) {
  /* frames: cell origin and level (side 2^level) */
  unsigned long sx[3 * 64];
  size_t top = 0;
  if (t == NULL || visit == NULL) {
    return DS_ERR_NULL;
  }
  if (xlo > xhi || ylo > yhi || t->size == 0) {
    return DS_OK;
  }
  sx[0] = 0;
  sx[1] = 0;
  sx[2] = 16;
  top = 1;
  while (top > 0) {
    unsigned long cx;
    unsigned long cy;
    unsigned long lvl;
    unsigned long side;
    top--;
    cx = sx[3 * top];
    cy = sx[3 * top + 1];
    lvl = sx[3 * top + 2];
    side = 1UL << lvl;
    if (cx > xhi || cy > yhi || cx + side - 1 < xlo || cy + side - 1 < ylo) {
      continue;
    }
    if (cx >= xlo && cy >= ylo && cx + side - 1 <= xhi &&
        cy + side - 1 <= yhi) {
      /* the cell is a contiguous code interval */
      unsigned long k0 = lq_code((unsigned)cx, (unsigned)cy);
      unsigned long k1 = k0 + (lvl == 16 ? 0xFFFFFFFFUL : (side * side - 1));
      size_t i;
      for (i = lq_lower(t, k0); i < t->size && t->code[i] <= k1; i++) {
        if (!visit(lq_gather(t->code[i]), lq_gather(t->code[i] >> 1),
                   t->value[i], user)) {
          return DS_STOP;
        }
        if (t->code[i] == 0xFFFFFFFFUL) {
          break;
        }
      }
      continue;
    }
    /* four children, pushed in reverse Z order */
    {
      unsigned long h = side / 2;
      unsigned long q;
      for (q = 4; q-- > 0;) {
        sx[3 * top] = cx + ((q & 1UL) ? h : 0);
        sx[3 * top + 1] = cy + ((q & 2UL) ? h : 0);
        sx[3 * top + 2] = lvl - 1;
        top++;
      }
    }
  }
  return DS_OK;
}
