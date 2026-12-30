#include "core/requests.h"
#include <dsa/structures/bitvector.h>
#include <dsa/core/platform.h>
#include <dsa/structures/wavelet_tree.h>

typedef struct ds_wavelet_node {
  ds_bitvector_t *bv;
  struct ds_wavelet_node *left;
  struct ds_wavelet_node *right;
  size_t lo; /* inclusive low symbol of this node's alphabet range */
  size_t hi; /* inclusive high symbol of this node's alphabet range */
} ds_wavelet_node_t;

struct ds_wavelet_tree {
  ds_wavelet_node_t *root;
  size_t length;         /* sequence length */
  size_t sigma;          /* alphabet size (symbols are in [0, sigma)) */
  ds_context_t *context; /* borrowed allocation owner */
};

static void wavelet_destroy_node(ds_wavelet_tree_t *wt,
                                 ds_wavelet_node_t *node);

/* Both extrema occur in this slice. Splitting at their midpoint makes
 * both children nonempty and at least halves the width (rounded up).
 * Children partition disjoint slices of the same two work buffers. */
static ds_status_t wavelet_build(ds_wavelet_tree_t *wt, const size_t *seq,
                                 size_t *dest, size_t *spare, size_t length,
                                 size_t lo, size_t hi, ds_wavelet_node_t **out) {
  ds_status_t alloc_status;
  ds_wavelet_node_t *node;
  size_t mid = lo + (hi - lo) / 2;
  size_t left_hi = lo, right_lo = hi;
  size_t left = 0, right, i;
  ds_status_t st;
  node = (ds_wavelet_node_t *)ds_request_array(
      &alloc_status, wt->context, sizeof(*node), 1);
  if (alloc_status != DS_OK) {
    return alloc_status;
  }
  node->lo = lo;
  node->hi = hi;
  node->left = NULL;
  node->right = NULL;
  node->bv = NULL;
  if (lo == hi) {
    *out = node;
    return DS_OK;
  }
  st = ds_bitvector_create_context(length, wt->context, &node->bv);
  if (st != DS_OK) {
    ds_context_free(wt->context, node);
    return st;
  }
  for (i = 0; i < length; i++) {
    if (seq[i] <= mid) {
      left++;
      if (seq[i] > left_hi) {
        left_hi = seq[i];
      }
    } else {
      st = ds_bitvector_set(node->bv, i, true);
      if (st != DS_OK) {
        wavelet_destroy_node(wt, node);
        return st;
      }
      if (seq[i] < right_lo) {
        right_lo = seq[i];
      }
    }
  }
  st = ds_bitvector_build(node->bv);
  if (st == DS_OK) {
    /* Finish the stable partition before reusing the input as scratch. */
    right = left;
    left = 0;
    for (i = 0; i < length; i++) {
      if (seq[i] <= mid) {
        dest[left++] = seq[i];
      } else {
        dest[right++] = seq[i];
      }
    }
    st = wavelet_build(wt, dest, spare, dest, left, lo, left_hi, &node->left);
    if (st == DS_OK) {
      st = wavelet_build(wt, dest + left, spare + left, dest + left,
                         length - left, right_lo, hi, &node->right);
    }
  }
  if (st != DS_OK) {
    wavelet_destroy_node(wt, node);
    return st;
  }
  *out = node;
  return DS_OK;
}

ds_wavelet_tree_t *ds_wavelet_tree_create(const size_t *sequence,
                                          size_t length, size_t sigma,
                                          ds_context_t *context) {
  ds_wavelet_tree_t *wt;
  (void)ds_wavelet_tree_create_context(sequence, length, sigma, context, &wt);
  return wt;
}

ds_status_t ds_wavelet_tree_create_context(const size_t *sequence,
                                           size_t length, size_t sigma,
                                           ds_context_t *context,
                                           ds_wavelet_tree_t **out) {
  ds_status_t alloc_status;
  ds_wavelet_tree_t *wt;
  size_t lo = sigma, hi = 0, i;
  size_t *dest = NULL, *spare = NULL;
  ds_status_t st = DS_OK;
  if (out == NULL) {
    return DS_ERR_NULL;
  }
  *out = NULL;
  if (length > 0 && sequence == NULL) {
    return DS_ERR_NULL;
  }
  if (length > (size_t)-1 / sizeof(size_t)) {
    return DS_ERR_OVERFLOW;
  }
  if (sigma == 0 && length > 0) {
    return DS_ERR_INVALID;
  }
  for (i = 0; i < length; i++) {
    if (sequence[i] >= sigma) {
      return DS_ERR_RANGE;
    }
    if (sequence[i] < lo) {
      lo = sequence[i];
    }
    if (sequence[i] > hi) {
      hi = sequence[i];
    }
  }
  if (ds_context_check_allocator(context) != DS_OK) {
    return DS_ERR_UNSUPPORTED;
  }
  wt = (ds_wavelet_tree_t *)ds_request_array(
      &alloc_status, context, sizeof(*wt), 1);
  if (alloc_status != DS_OK) {
    return alloc_status;
  }
  wt->context = context != NULL ? context : ds_default_context();
  wt->root = NULL;
  wt->length = length;
  wt->sigma = sigma;
  if (lo < hi) {
    dest = (size_t *)ds_context_alloc_array(context, length, sizeof(*dest));
    if (dest != NULL) {
      spare = (size_t *)ds_context_alloc_array(context, length, sizeof(*spare));
    }
    if (spare == NULL) {
      st = DS_ERR_ALLOC;
    }
  }
  if (st == DS_OK && length != 0) {
    st = wavelet_build(wt, sequence, dest, spare, length, lo, hi, &wt->root);
  }
  ds_context_free(context, dest);
  ds_context_free(context, spare);
  if (st != DS_OK) {
    ds_context_free(context, wt);
    return st;
  }
  *out = wt;
  return DS_OK;
}

static size_t wavelet_access_nolock(ds_wavelet_tree_t *wt, size_t index) {
  ds_wavelet_node_t *node = wt->root;
  while (node->lo != node->hi) {
    if (ds_bitvector_get(node->bv, index)) {
      index = ds_bitvector_rank1(node->bv, index);
      node = node->right;
    } else {
      index = ds_bitvector_rank0(node->bv, index);
      node = node->left;
    }
  }
  return node->lo;
}

size_t ds_wavelet_tree_access(ds_wavelet_tree_t *wt, size_t index) {
  size_t result;
  if (index >= wt->length) {
    result = DS_WAVELET_NPOS;
  } else {
    result = wavelet_access_nolock(wt, index);
  }
  return result;
}

size_t ds_wavelet_tree_rank(ds_wavelet_tree_t *wt, size_t symbol,
                            size_t index) {
  ds_wavelet_node_t *node = wt->root;
  if (index > wt->length) {
    return 0;
  }
  while (index != 0 && symbol >= node->lo && symbol <= node->hi) {
    size_t mid = node->lo + (node->hi - node->lo) / 2;
    if (node->lo == node->hi) {
      return index;
    }
    if (symbol > mid) {
      index = ds_bitvector_rank1(node->bv, index);
      node = node->right;
    } else {
      index = ds_bitvector_rank0(node->bv, index);
      node = node->left;
    }
  }
  return 0;
}

size_t ds_wavelet_tree_select(ds_wavelet_tree_t *wt, size_t symbol, size_t k) {
  ds_wavelet_node_t *path[DS_STORAGE_BITS(size_t) + 2];
  size_t depth = 0;
  ds_wavelet_node_t *node;
  size_t result;
  if (symbol >= wt->sigma || k >= wt->length) {
    return DS_WAVELET_NPOS;
  }
  /* descend to the leaf for `symbol`, recording the path */
  node = wt->root;
  while (node->lo != node->hi) {
    size_t mid = node->lo + (node->hi - node->lo) / 2;
    path[depth] = node;
    depth += 1;
    node = (symbol > mid) ? node->right : node->left;
  }
  if (node->lo != symbol) {
    return DS_WAVELET_NPOS;
  }
  /* climb back up, mapping the k-th position down-to-up */
  result = k;
  while (depth > 0) {
    ds_wavelet_node_t *parent;
    size_t mid;
    depth -= 1;
    parent = path[depth];
    mid = parent->lo + (parent->hi - parent->lo) / 2;
    if (symbol > mid) {
      result = ds_bitvector_select1(parent->bv, result);
    } else {
      result = ds_bitvector_select0(parent->bv, result);
    }
    if (result == DS_BITVECTOR_NPOS) {
      break;
    }
  }
  return result == DS_BITVECTOR_NPOS ? DS_WAVELET_NPOS : result;
}

size_t ds_wavelet_tree_quantile(ds_wavelet_tree_t *wt, size_t left,
                                size_t right, size_t k) {
  ds_wavelet_node_t *node;
  if (left >= right || right > wt->length || k >= right - left) {
    return DS_WAVELET_NPOS;
  }
  node = wt->root;
  while (node->lo != node->hi) {
    size_t zeros_left = ds_bitvector_rank0(node->bv, left);
    size_t zeros_right = ds_bitvector_rank0(node->bv, right);
    size_t zeros = zeros_right - zeros_left;
    if (k < zeros) {
      left = zeros_left;
      right = zeros_right;
      node = node->left;
    } else {
      /* rank1(i) is i - rank0(i) at both endpoints. */
      k -= zeros;
      left -= zeros_left;
      right -= zeros_right;
      node = node->right;
    }
  }
  return node->lo;
}

size_t ds_wavelet_tree_length(ds_wavelet_tree_t *wt) {
  size_t result;
  result = wt->length;
  return result;
}

static void wavelet_destroy_node(ds_wavelet_tree_t *wt,
                                 ds_wavelet_node_t *node) {
  if (node == NULL) {
    return;
  }
  wavelet_destroy_node(wt, node->left);
  wavelet_destroy_node(wt, node->right);
  if (node->bv != NULL) {
    ds_bitvector_destroy(node->bv);
  }
  ds_context_free(wt->context, node);
}

void ds_wavelet_tree_destroy(ds_wavelet_tree_t *wt) {
  if (wt == NULL) {
    return;
  }
  wavelet_destroy_node(wt, wt->root);
  ds_context_free(wt->context, wt);
}

ds_status_t ds_wavelet_tree_access_ex(ds_wavelet_tree_t *tree, size_t index,
                                      size_t *out) {
  if (tree == NULL || out == NULL) {
    return DS_ERR_NULL;
  }
  if (index >= tree->length) {
    return DS_ERR_RANGE;
  }
  *out = ds_wavelet_tree_access(tree, index);
  return DS_OK;
}
ds_status_t ds_wavelet_tree_rank_ex(ds_wavelet_tree_t *tree, size_t symbol,
                                    size_t count, size_t *out) {
  if (tree == NULL || out == NULL) {
    return DS_ERR_NULL;
  }
  if (count > tree->length || symbol >= tree->sigma) {
    return DS_ERR_RANGE;
  }
  *out = ds_wavelet_tree_rank(tree, symbol, count);
  return DS_OK;
}
ds_status_t ds_wavelet_tree_select_ex(ds_wavelet_tree_t *tree, size_t symbol,
                                      size_t ordinal, size_t *out) {
  size_t position;
  if (tree == NULL || out == NULL) {
    return DS_ERR_NULL;
  }
  if (symbol >= tree->sigma) {
    return DS_ERR_RANGE;
  }
  position = ds_wavelet_tree_select(tree, symbol, ordinal);
  if (position == DS_WAVELET_NPOS) {
    return DS_NOT_FOUND;
  }
  *out = position;
  return DS_OK;
}
ds_status_t ds_wavelet_tree_quantile_ex(ds_wavelet_tree_t *tree, size_t left,
                                        size_t right, size_t ordinal,
                                        size_t *out) {
  if (tree == NULL || out == NULL) {
    return DS_ERR_NULL;
  }
  if (left > right || right > tree->length || ordinal >= right - left) {
    return DS_ERR_RANGE;
  }
  *out = ds_wavelet_tree_quantile(tree, left, right, ordinal);
  return DS_OK;
}
