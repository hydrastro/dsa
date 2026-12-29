#include <dsa/structures/aho_corasick.h>
#include <dsa/core/platform.h>
#include <limits.h>
#include <stdlib.h>

typedef ds_aho_corasick_node_t ac_node_t;

struct aho_corasick_node {
  ac_node_t *fail;
  ac_node_t *output;
  union {
    ac_node_t *one;
    ac_node_t **many;
  } child;
  size_t count;
  size_t capacity;
  size_t pattern_length;
  int pattern_id;
  unsigned char label;
};

static ac_node_t *ac_new_node(ds_aho_corasick_t *ac, unsigned char label) {
  ac_node_t *node = (ac_node_t *)ds_context_alloc(ac->context, sizeof(*node));
  if (node == NULL) {
    return NULL;
  }
  node->child.one = NULL;
  node->count = 0;
  node->capacity = 0;
  node->label = label;
  node->fail = NULL;
  node->output = NULL;
  node->pattern_id = -1;
  node->pattern_length = 0;
  ac->num_nodes++;
  return node;
}

/* A path costs one pointer per child link. Branches use sorted vectors.
 * On octet machines a busy branch switches to direct dispatch. */
static size_t ac_position(const ac_node_t *node, unsigned char label) {
  size_t lo = 0, hi = node->count;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    if (node->child.many[mid]->label < label) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return lo;
}

static ac_node_t *ac_lookup(const ac_node_t *node, unsigned char label) {
  size_t i;
  if (node->count <= 1) {
    ac_node_t *one = node->child.one;
    return one != NULL && one->label == label ? one : NULL;
  }
#if DS_NATIVE_OCTETS
  if (node->capacity == 256) {
    return node->child.many[label];
  }
#endif
  i = ac_position(node, label);
  if (i < node->count && node->child.many[i]->label == label) {
    return node->child.many[i];
  }
  return NULL;
}

static size_t ac_slots(const ac_node_t *node) {
#if DS_NATIVE_OCTETS
  if (node->capacity == 256) {
    return 256;
  }
#endif
  return node->count;
}

static ac_node_t *ac_at(const ac_node_t *node, size_t i) {
  return node->count == 1 ? node->child.one : node->child.many[i];
}

/* Attach an absent edge. The new path remains private until any space
 * needed at the branch has been obtained. */
static ds_status_t ac_attach(ds_aho_corasick_t *ac, ac_node_t *node,
                             ac_node_t *child) {
  size_t i, pos;
  ac_node_t **edges;
  if (node->count == 0) {
    node->child.one = child;
    node->count = 1;
    return DS_OK;
  }
#if DS_NATIVE_OCTETS
  if (node->count == 32) {
    edges = (ac_node_t **)ds_context_alloc(ac->context, 256 * sizeof(*edges));
    if (edges == NULL) {
      return DS_ERR_ALLOC;
    }
    for (i = 0; i < 256; i++) {
      edges[i] = NULL;
    }
    for (i = 0; i < node->count; i++) {
      ac_node_t *old = node->child.many[i];
      edges[old->label] = old;
    }
    ds_context_free(ac->context, node->child.many);
    node->child.many = edges;
    node->capacity = 256;
  }
  if (node->capacity == 256) {
    node->child.many[child->label] = child;
    node->count++;
    return DS_OK;
  }
#endif
  if (node->count == 1) {
    edges = (ac_node_t **)ds_context_alloc(ac->context, 4 * sizeof(*edges));
    if (edges == NULL) {
      return DS_ERR_ALLOC;
    }
    edges[0] = node->child.one;
    node->child.many = edges;
    node->capacity = 4;
  } else if (node->count == node->capacity) {
    size_t bytes;
    if (node->capacity > (size_t)-1 / sizeof(*edges) / 2) {
      return DS_ERR_OVERFLOW;
    }
    bytes = node->capacity * sizeof(*edges);
    edges = (ac_node_t **)ds_context_resize(ac->context, node->child.many,
                                            bytes, 2 * bytes);
    if (edges == NULL) {
      return DS_ERR_ALLOC;
    }
    node->child.many = edges;
    node->capacity *= 2;
  }
  pos = ac_position(node, child->label);
  for (i = node->count; i > pos; i--) {
    node->child.many[i] = node->child.many[i - 1];
  }
  node->child.many[pos] = child;
  node->count++;
  return DS_OK;
}

static ds_aho_corasick_t *aho_corasick_create_internal(ds_context_t *context) {
  ds_aho_corasick_t *ac;

  ac = (ds_aho_corasick_t *)ds_context_alloc(context,
                                             sizeof(ds_aho_corasick_t));
  if (ac == NULL) {
    return NULL;
  }
  ac->context = context != NULL ? context : ds_default_context();

  ac->num_patterns = 0;
  ac->num_nodes = 0;
  ac->compiled = false;
  ac->root = ac_new_node(ac, 0);
  if (ac->root == NULL) {
    ds_context_free(context, ac);
    return NULL;
  }
  return ac;
}

ds_aho_corasick_t *ds_aho_corasick_create(ds_context_t *context) {
  return aho_corasick_create_internal(context);
}

ds_status_t ds_aho_corasick_create_context(ds_context_t *context,
                                           ds_aho_corasick_t **out) {
  if (out == NULL) {
    return DS_ERR_NULL;
  }
  *out = aho_corasick_create_internal(context != NULL ? context
                                                      : ds_default_context());
  return *out != NULL ? DS_OK : DS_ERR_ALLOC;
}

ds_status_t ds_aho_corasick_add_ex(ds_aho_corasick_t *ac, const void *pattern,
                                   size_t length, int *out_id) {
  const unsigned char *bytes = (const unsigned char *)pattern;
  ac_node_t *node, *first = NULL, *tail = NULL;
  size_t i, j;
  ds_status_t st = DS_OK;
  if (ac == NULL || pattern == NULL || out_id == NULL) {
    return DS_ERR_NULL;
  }
  if (length == 0) {
    return DS_ERR_INVALID;
  }
  node = ac->root;
  for (i = 0; i < length; i++) {
    ac_node_t *next = ac_lookup(node, bytes[i]);
    if (next == NULL) {
      break;
    }
    node = next;
  }
  if (i == length && node->pattern_id >= 0) {
    *out_id = node->pattern_id;
    return DS_EXISTS;
  }
  if (ac->num_patterns == (size_t)-1 || ac->num_patterns > (size_t)INT_MAX ||
      length - i > (size_t)-1 - ac->num_nodes) {
    return DS_ERR_OVERFLOW;
  }
  for (j = i; j < length; j++) {
    ac_node_t *fresh = ac_new_node(ac, bytes[j]);
    if (fresh == NULL) {
      st = DS_ERR_ALLOC;
      break;
    }
    if (tail == NULL) {
      first = fresh;
    } else {
      tail->child.one = fresh;
      tail->count = 1;
    }
    tail = fresh;
  }
  if (st == DS_OK && first != NULL) {
    st = ac_attach(ac, node, first);
  }
  if (st != DS_OK) {
    while (first != NULL) {
      ac_node_t *next = first->child.one;
      ds_context_free(ac->context, first);
      ac->num_nodes--;
      first = next;
    }
    return st;
  }
  if (tail != NULL) {
    node = tail;
  }
  node->pattern_id = (int)ac->num_patterns++;
  node->pattern_length = length;
  ac->compiled = false;
  *out_id = node->pattern_id;
  return DS_OK;
}

int ds_aho_corasick_add(ds_aho_corasick_t *ac, const void *pattern,
                        size_t length) {
  int id = -1;
  (void)ds_aho_corasick_add_ex(ac, pattern, length, &id);
  return id;
}

static ac_node_t *aho_corasick_step(ds_aho_corasick_t *ac, ac_node_t *node,
                                    unsigned char label) {
  ac_node_t *child = ac_lookup(node, label);
  while (child == NULL && node != ac->root) {
    node = node->fail;
    child = ac_lookup(node, label);
  }
  return child != NULL ? child : ac->root;
}

ds_status_t ds_aho_corasick_compile_ex(ds_aho_corasick_t *ac) {
  ac_node_t *head, *tail;
  if (ac == NULL) {
    return DS_ERR_NULL;
  }
  if (ac->compiled) {
    return DS_OK;
  }
  head = tail = ac->root;
  head->fail = head;
  head->output = NULL;
  /* While queued, output links nodes in breadth-first order. At removal,
   * the failure target is shallower and its output is already final. */
  while (head != NULL) {
    ac_node_t *node = head;
    size_t i;
    for (i = 0; i < ac_slots(node); i++) {
      ac_node_t *child = ac_at(node, i);
      if (child != NULL) {
        child->fail = node == ac->root
                          ? ac->root
                          : aho_corasick_step(ac, node->fail, child->label);
        child->output = NULL;
        tail->output = child;
        tail = child;
      }
    }
    head = node->output;
    if (node == ac->root) {
      node->output = NULL;
    } else {
      ac_node_t *f = node->fail;
      node->output = f->pattern_id >= 0 ? f : f->output;
    }
  }
  ac->compiled = true;
  return DS_OK;
}

void ds_aho_corasick_compile(ds_aho_corasick_t *ac) {
  (void)ds_aho_corasick_compile_ex(ac);
}

ds_status_t ds_aho_corasick_search_with(ds_aho_corasick_t *ac,
                                        const void *haystack, size_t length,
                                        ds_aho_corasick_visit_fn callback,
                                        void *user, size_t *out_count) {
  const unsigned char *bytes = (const unsigned char *)haystack;
  ds_aho_corasick_node_t *node;
  size_t count = 0;
  size_t i;
  ds_status_t st;
  if (ac == NULL || out_count == NULL || (haystack == NULL && length != 0)) {
    return DS_ERR_NULL;
  }
  if (!ac->compiled) {
    st = ds_aho_corasick_compile_ex(ac);
    if (st != DS_OK) {
      return st;
    }
  }
  node = ac->root;
  for (i = 0; i < length; i++) {
    ds_aho_corasick_node_t *out;
    node = aho_corasick_step(ac, node, bytes[i]);
    if (node->pattern_id >= 0) {
      ds_aho_corasick_match_t match;
      match.pattern_id = node->pattern_id;
      match.end = i + 1;
      match.start = i + 1 - node->pattern_length;
      if (count == (size_t)-1) {
        *out_count = count;
        return DS_ERR_OVERFLOW;
      }
      count += 1;
      if (callback != NULL) {
        st = callback(&match, user);
        if (st != DS_OK) {
          *out_count = count;
          return st;
        }
      }
    }
    for (out = node->output; out != NULL; out = out->output) {
      ds_aho_corasick_match_t match;
      match.pattern_id = out->pattern_id;
      match.end = i + 1;
      match.start = i + 1 - out->pattern_length;
      if (count == (size_t)-1) {
        *out_count = count;
        return DS_ERR_OVERFLOW;
      }
      count += 1;
      if (callback != NULL) {
        st = callback(&match, user);
        if (st != DS_OK) {
          *out_count = count;
          return st;
        }
      }
    }
  }
  *out_count = count;
  return DS_OK;
}

typedef struct aho_direct_visit {
  void (*callback)(const ds_aho_corasick_match_t *, void *);
  void *user;
} aho_direct_visit_t;
static ds_status_t aho_visit_direct(const ds_aho_corasick_match_t *match,
                                    void *user) {
  aho_direct_visit_t *policy = (aho_direct_visit_t *)user;
  policy->callback(match, policy->user);
  return DS_OK;
}
ds_status_t ds_aho_corasick_search_ex(
    ds_aho_corasick_t *ac, const void *haystack, size_t length,
    void (*callback)(const ds_aho_corasick_match_t *, void *), void *user,
    size_t *out_count) {
  aho_direct_visit_t policy;
  ds_status_t st;
  size_t count;
  if (out_count == NULL) {
    return DS_ERR_NULL;
  }
  policy.callback = callback;
  policy.user = user;
  st = ds_aho_corasick_search_with(ac, haystack, length,
                                   callback != NULL ? aho_visit_direct : NULL,
                                   &policy, &count);
  if (st == DS_OK) {
    *out_count = count;
  }
  return st;
}

size_t ds_aho_corasick_search(
    ds_aho_corasick_t *ac, const void *haystack, size_t length,
    void (*callback)(const ds_aho_corasick_match_t *, void *), void *user) {
  size_t count = 0;
  (void)ds_aho_corasick_search_ex(ac, haystack, length, callback, user,
                                  &count);
  return count;
}

ds_status_t ds_aho_corasick_contains_any_ex(ds_aho_corasick_t *ac,
                                            const void *haystack,
                                            size_t length, bool *out) {
  const unsigned char *bytes = (const unsigned char *)haystack;
  ds_aho_corasick_node_t *node;
  bool found = false;
  size_t i;
  ds_status_t st;
  if (ac == NULL || out == NULL || (haystack == NULL && length != 0)) {
    return DS_ERR_NULL;
  }
  if (!ac->compiled) {
    st = ds_aho_corasick_compile_ex(ac);
    if (st != DS_OK) {
      return st;
    }
  }
  node = ac->root;
  for (i = 0; i < length; i++) {
    node = aho_corasick_step(ac, node, bytes[i]);
    if (node->pattern_id >= 0 || node->output != NULL) {
      found = true;
      break;
    }
  }
  *out = found;
  return DS_OK;
}

bool ds_aho_corasick_contains_any(ds_aho_corasick_t *ac, const void *haystack,
                                  size_t length) {
  bool found = false;
  (void)ds_aho_corasick_contains_any_ex(ac, haystack, length, &found);
  return found;
}

size_t ds_aho_corasick_pattern_count(ds_aho_corasick_t *ac) {
  size_t result;
  result = ac->num_patterns;
  return result;
}

/* Destruction needs no memory and no recursion (the trie is as deep as
 * the longest pattern): nodes waiting to be freed form a list linked
 * through their failure links, which nothing reads any more. */
void ds_aho_corasick_destroy(ds_aho_corasick_t *ac) {
  ac_node_t *list;
  if (ac == NULL) {
    return;
  }
  list = ac->root;
  if (list != NULL) {
    list->fail = NULL;
  }
  while (list != NULL) {
    ac_node_t *node = list;
    size_t i;
    list = node->fail;
    for (i = 0; i < ac_slots(node); i++) {
      ac_node_t *child = ac_at(node, i);
      if (child != NULL) {
        child->fail = list;
        list = child;
      }
    }
    if (node->count > 1) {
      ds_context_free(ac->context, node->child.many);
    }
    ds_context_free(ac->context, node);
  }
  ds_context_free(ac->context, ac);
}
