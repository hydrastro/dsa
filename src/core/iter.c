#include "core/callback.h"
#include "core/reset.h"
#include <dsa/core/iter.h>

ds_status_t ds_iter_init(ds_iter_t *it, const void *source, void *user,
                         ds_iter_step_fn step, ds_iter_release_fn release,
                         unsigned traits, size_t length) {
  if (it == NULL || step == NULL) {
    return DS_ERR_NULL;
  }
  if ((traits & ~(DS_ITER_SIZED | DS_ITER_BIDIRECTIONAL | DS_ITER_INDEXED |
                  DS_ITER_MUTABLE)) != 0) {
    return DS_ERR_INVALID;
  }
  if ((traits & DS_ITER_INDEXED) != 0) {
    traits |= DS_ITER_SIZED | DS_ITER_BIDIRECTIONAL;
  }
  DS_RESET_OBJECT(ds_iter_t, *it);
  it->source = source;
  it->step = step;
  it->user = user;
  it->release = release;
  it->traits = traits;
  it->length = length;
  return DS_OK;
}

static ds_status_t iter_array_step(ds_iter_t *it, bool reverse,
                                   ds_iter_item_t *out) {
  size_t offset = out->index * it->cursor.stride;
  (void)reverse;
  out->value = (const unsigned char *)it->source + offset;
  out->value_size = it->cursor.stride;
  if (it->user != NULL) {
    out->writable = (unsigned char *)it->user + offset;
  }
  return DS_OK;
}

ds_status_t ds_iter_array(ds_iter_t *it, const void *base, size_t count,
                          size_t stride) {
  ds_status_t st;
  if (it == NULL || (base == NULL && count != 0)) {
    return DS_ERR_NULL;
  }
  if (stride == 0) {
    return DS_ERR_INVALID;
  }
  if (count > (size_t)-1 / stride) {
    return DS_ERR_OVERFLOW;
  }
  st = ds_iter_init(it, base, NULL, iter_array_step, NULL, DS_ITER_INDEXED,
                    count);
  if (st == DS_OK) {
    it->cursor.stride = stride;
  }
  return st;
}

ds_status_t ds_iter_array_mut(ds_iter_t *it, void *base, size_t count,
                              size_t stride) {
  ds_status_t st = ds_iter_array(it, base, count, stride);
  if (st == DS_OK) {
    it->user = base;
    it->traits |= DS_ITER_MUTABLE;
  }
  return st;
}

static ds_status_t iter_ready(const ds_iter_t *it) {
  if (it == NULL) {
    return DS_ERR_NULL;
  }
  if (it->active || it->step == NULL) {
    return DS_ERR_STATE;
  }
  return it->status < DS_OK ? it->status : DS_OK;
}

static ds_status_t iter_move(ds_iter_t *it, bool reverse) {
  ds_status_t st = iter_ready(it);
  size_t index;
  if (st != DS_OK) {
    return st;
  }
  if (reverse && (it->traits & DS_ITER_BIDIRECTIONAL) == 0) {
    return DS_ERR_UNSUPPORTED;
  }
  DS_RESET_OBJECT(ds_iter_item_t, it->item);
  if (reverse && it->position == 0) {
    return DS_STOP;
  }
  if (!reverse && (it->status == DS_STOP ||
                   ((it->traits & DS_ITER_SIZED) != 0 &&
                    it->position == it->length))) {
    return DS_STOP;
  }
  index = reverse ? it->position - 1 : it->position;
  it->item.index = index;
  it->active = true;
  st = it->step(it, reverse, &it->item);
  it->active = false;
  if (st == DS_STOP && (reverse || (it->traits & DS_ITER_SIZED) != 0)) {
    st = DS_ERR_CALLBACK;
  } else if (st > DS_OK && st != DS_STOP) {
    st = DS_ERR_CALLBACK;
  } else if (st == DS_OK && !reverse && index == (size_t)-1) {
    st = DS_ERR_OVERFLOW;
  }
  it->status = st;
  if (st == DS_OK) {
    it->item.index = index;
    if ((it->traits & DS_ITER_MUTABLE) == 0) {
      it->item.writable = NULL;
    }
    it->position = reverse ? index : index + 1;
  } else {
    DS_RESET_OBJECT(ds_iter_item_t, it->item);
  }
  return st;
}

ds_status_t ds_iter_next(ds_iter_t *it) { return iter_move(it, false); }
ds_status_t ds_iter_prev(ds_iter_t *it) { return iter_move(it, true); }

ds_status_t ds_iter_seek(ds_iter_t *it, size_t index) {
  ds_status_t st = iter_ready(it);
  if (st != DS_OK) {
    return st;
  }
  if ((it->traits & DS_ITER_INDEXED) == 0) {
    return DS_ERR_UNSUPPORTED;
  }
  if (index > it->length) {
    return DS_ERR_RANGE;
  }
  DS_RESET_OBJECT(ds_iter_item_t, it->item);
  it->position = index;
  it->status = DS_OK;
  return DS_OK;
}

ds_status_t ds_iter_destroy(ds_iter_t *it) {
  if (it == NULL) {
    return DS_OK;
  }
  if (it->active) {
    return DS_ERR_STATE;
  }
  it->active = true;
  if (it->release != NULL) {
    it->release(it->user);
  }
  DS_RESET_OBJECT(ds_iter_t, *it);
  return DS_OK;
}

ds_status_t ds_iter_find(ds_iter_t *it, ds_iter_predicate_fn match, void *user) {
  ds_status_t st;
  if (match == NULL) {
    return DS_ERR_NULL;
  }
  while ((st = ds_iter_next(it)) == DS_OK) {
    bool keep = false;
    it->active = true;
    st = ds_callback_status(match(&it->item, &keep, user));
    it->active = false;
    if (st != DS_OK || keep) {
      return st;
    }
  }
  return st == DS_STOP ? DS_NOT_FOUND : st;
}

ds_status_t ds_iter_for_each(ds_iter_t *it, ds_iter_visit_fn visit, void *user) {
  ds_status_t st;
  if (visit == NULL) {
    return DS_ERR_NULL;
  }
  while ((st = ds_iter_next(it)) == DS_OK) {
    it->active = true;
    st = visit(&it->item, user);
    it->active = false;
    if (st != DS_OK) {
      return st == DS_STOP ? st : ds_callback_status(st);
    }
  }
  return st == DS_STOP ? DS_OK : st;
}

static ds_status_t iter_stream_step(ds_iter_t *it, bool reverse,
                                    ds_iter_item_t *out) {
  ds_iter_t *in = it->cursor.stream.input;
  ds_status_t st;
  (void)reverse;
  if (it->cursor.stream.predicate != NULL) {
    st = ds_iter_find(in, it->cursor.stream.predicate, it->user);
    if (st == DS_NOT_FOUND) {
      return DS_STOP;
    }
  } else {
    st = ds_iter_next(in);
    if (st == DS_STOP && it->cursor.stream.second != NULL) {
      in = it->cursor.stream.second;
      it->cursor.stream.input = in;
      it->cursor.stream.second = NULL;
      st = ds_iter_next(in);
    }
  }
  if (st != DS_OK) {
    return st;
  }
  if (it->cursor.stream.transform == NULL) {
    *out = in->item;
    return DS_OK;
  }
  in->active = true;
  st = ds_callback_status(it->cursor.stream.transform(&in->item, out, it->user));
  in->active = false;
  return st;
}

static ds_status_t iter_stream(ds_iter_t *out, ds_iter_t *input,
                               ds_iter_t *other, ds_iter_predicate_fn keep,
                               ds_iter_transform_fn transform, void *user) {
  ds_status_t st = iter_ready(input);
  unsigned traits;
  size_t length = 0;
  if (st != DS_OK) {
    return st;
  }
  if (out == NULL) {
    return DS_ERR_NULL;
  }
  if (out == input || out == other || input == other) {
    return DS_ERR_INVALID;
  }
  traits = input->traits;
  if (other != NULL) {
    st = iter_ready(other);
    if (st != DS_OK) {
      return st;
    }
    traits &= other->traits;
  }
  traits &= DS_ITER_MUTABLE | DS_ITER_SIZED;
  if (transform != NULL) {
    traits &= ~DS_ITER_MUTABLE;
  }
  if (keep != NULL) {
    traits &= ~DS_ITER_SIZED;
  }
  if ((traits & DS_ITER_SIZED) != 0) {
    length = input->length - input->position;
    if (other != NULL) {
      size_t rest = other->length - other->position;
      if (rest > (size_t)-1 - length) {
        return DS_ERR_OVERFLOW;
      }
      length += rest;
    }
  }
  st = ds_iter_init(out, NULL, user, iter_stream_step, NULL, traits, length);
  if (st == DS_OK) {
    out->cursor.stream.input = input;
    out->cursor.stream.second = other;
    out->cursor.stream.predicate = keep;
    out->cursor.stream.transform = transform;
  }
  return st;
}

ds_status_t ds_iter_filter(ds_iter_t *out, ds_iter_t *input,
                           ds_iter_predicate_fn keep, void *user) {
  if (keep == NULL) {
    return DS_ERR_NULL;
  }
  return iter_stream(out, input, NULL, keep, NULL, user);
}

ds_status_t ds_iter_map(ds_iter_t *out, ds_iter_t *input,
                        ds_iter_transform_fn transform, void *user) {
  if (transform == NULL) {
    return DS_ERR_NULL;
  }
  return iter_stream(out, input, NULL, NULL, transform, user);
}

ds_status_t ds_iter_chain(ds_iter_t *out, ds_iter_t *first, ds_iter_t *second) {
  if (second == NULL) {
    return DS_ERR_NULL;
  }
  return iter_stream(out, first, second, NULL, NULL, NULL);
}
