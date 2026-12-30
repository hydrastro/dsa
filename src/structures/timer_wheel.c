#include <dsa/structures/timer_wheel.h>
#include <limits.h>

#define TW_MASK ((unsigned long)(DS_TIMER_WHEEL_SLOTS - 1))
#define TW_RANGE_BITS (DS_TIMER_WHEEL_BITS * DS_TIMER_WHEEL_LEVELS)
#define TW_MAX_DELTA ((1UL << TW_RANGE_BITS) - 1UL)

static void tw_link(ds_timer_t **head, ds_timer_t *timer) {
  timer->next = *head;
  if (timer->next != NULL) {
    timer->next->pprev = &timer->next;
  }
  *head = timer;
  timer->pprev = head;
}

static void tw_unlink(ds_timer_t *timer) {
  *timer->pprev = timer->next;
  if (timer->next != NULL) {
    timer->next->pprev = timer->pprev;
  }
  timer->next = NULL;
  timer->pprev = NULL;
}

static size_t tw_slot(unsigned long time, unsigned int level) {
  return (size_t)((time >> (level * DS_TIMER_WHEEL_BITS)) & TW_MASK);
}

/* Place a timer relative to the next tick to be processed, wheel->now + 1
 * (wheel->now is the last tick processed: the current time). */
static void tw_place(ds_timer_wheel_t *wheel, ds_timer_t *timer) {
  unsigned long next = wheel->now + 1UL;
  unsigned long delta = timer->expires - next;
  unsigned long when = timer->expires;
  unsigned int level;
  if (delta >= ULONG_MAX / 2) {
    /* Already reached: fire on the next tick processed. */
    tw_link(&wheel->slots[0][tw_slot(next, 0)], timer);
    return;
  }
  if (delta > TW_MAX_DELTA) {
    /* Out of range: park at the far edge and re-cascade later. */
    when = next + TW_MAX_DELTA;
    delta = TW_MAX_DELTA;
  }
  for (level = 0; level + 1 < DS_TIMER_WHEEL_LEVELS; level++) {
    if (delta < (1UL << ((level + 1) * DS_TIMER_WHEEL_BITS))) {
      break;
    }
  }
  tw_link(&wheel->slots[level][tw_slot(when, level)], timer);
}

static void tw_detach(ds_timer_t **head, ds_timer_t **list) {
  *list = *head;
  *head = NULL;
  if (*list != NULL) {
    (*list)->pprev = list;
  }
}

static size_t tw_cascade(ds_timer_wheel_t *wheel, unsigned int level,
                         unsigned long tick) {
  size_t index = tw_slot(tick, level);
  ds_timer_t *list;
  ds_timer_t *timer;
  tw_detach(&wheel->slots[level][index], &list);
  while (list != NULL) {
    timer = list;
    tw_unlink(timer);
    tw_place(wheel, timer);
  }
  return index;
}

/* Processes the tick after wheel->now. The callbacks see that tick as the
 * current time, so a timer restarted from its callback with
 * ds_timer_wheel_start_after(period) keeps its period. */
static size_t tw_tick(ds_timer_wheel_t *wheel) {
  unsigned long tick = wheel->now + 1UL;
  size_t index = tw_slot(tick, 0);
  size_t fired = 0;
  unsigned int level;
  ds_timer_t *list;
  ds_timer_t *timer;
  if (index == 0) {
    for (level = 1; level < DS_TIMER_WHEEL_LEVELS; level++) {
      if (tw_cascade(wheel, level, tick) != 0) {
        break;
      }
    }
  }
  tw_detach(&wheel->slots[0][index], &list);
  wheel->now = tick;
  /* Take timers one at a time from the detached list, so a callback may
   * cancel or restart any timer, including ones still in this list. */
  while (list != NULL) {
    timer = list;
    tw_unlink(timer);
    timer->owner = NULL;
    wheel->pending--;
    fired++;
    if (timer->callback != NULL) {
      timer->callback(timer, timer->user);
    }
  }
  return fired;
}

void ds_timer_wheel_init(ds_timer_wheel_t *wheel, unsigned long now) {
  unsigned int level;
  unsigned int slot;
  for (level = 0; level < DS_TIMER_WHEEL_LEVELS; level++) {
    for (slot = 0; slot < DS_TIMER_WHEEL_SLOTS; slot++) {
      wheel->slots[level][slot] = NULL;
    }
  }
  wheel->now = now;
  wheel->pending = 0;
  wheel->advancing = false;
}

ds_status_t ds_timer_wheel_clear(ds_timer_wheel_t *wheel) {
  unsigned int level;
  unsigned int slot;
  if (wheel == NULL) {
    return DS_ERR_NULL;
  }
  if (wheel->advancing) {
    return DS_ERR_STATE;
  }
  for (level = 0; level < DS_TIMER_WHEEL_LEVELS; ++level) {
    for (slot = 0; slot < DS_TIMER_WHEEL_SLOTS; ++slot) {
      ds_timer_t **head = &wheel->slots[level][slot];
      while (*head != NULL) {
        ds_timer_t *timer = *head;
        tw_unlink(timer);
        timer->owner = NULL;
      }
    }
  }
  wheel->pending = 0;
  return DS_OK;
}

void ds_timer_init(ds_timer_t *timer, ds_timer_callback_func_t callback,
                   void *user) {
  timer->next = NULL;
  timer->pprev = NULL;
  timer->owner = NULL;
  timer->expires = 0;
  timer->callback = callback;
  timer->user = user;
}

ds_status_t ds_timer_wheel_start(ds_timer_wheel_t *wheel, ds_timer_t *timer,
                                 unsigned long expires) {
  if (wheel == NULL || timer == NULL) {
    return DS_ERR_NULL;
  }
  if (timer->owner != NULL) {
    if (timer->owner != wheel) {
      return DS_ERR_STATE;
    }
    tw_unlink(timer);
  } else {
    if (wheel->pending == (size_t)-1) {
      return DS_ERR_OVERFLOW;
    }
    timer->owner = wheel;
    wheel->pending++;
  }
  timer->expires = expires;
  tw_place(wheel, timer);
  return DS_OK;
}

ds_status_t ds_timer_wheel_start_after(ds_timer_wheel_t *wheel,
                                       ds_timer_t *timer,
                                       unsigned long delay) {
  if (wheel == NULL || timer == NULL) {
    return DS_ERR_NULL;
  }
  if (delay > ULONG_MAX / 2) {
    return DS_ERR_RANGE;
  }
  return ds_timer_wheel_start(wheel, timer, wheel->now + delay);
}

bool ds_timer_wheel_cancel(ds_timer_wheel_t *wheel, ds_timer_t *timer) {
  if (wheel == NULL || timer == NULL || timer->owner != wheel) {
    return false;
  }
  tw_unlink(timer);
  timer->owner = NULL;
  wheel->pending--;
  return true;
}

bool ds_timer_is_pending(const ds_timer_t *timer) {
  return timer != NULL && timer->owner != NULL;
}

ds_status_t ds_timer_wheel_advance(ds_timer_wheel_t *wheel, unsigned long ticks,
                                   size_t *out_fired) {
  ds_status_t st = DS_OK;
  size_t fired = 0;
  if (wheel == NULL) {
    return DS_ERR_NULL;
  }
  if (wheel->advancing) {
    return DS_ERR_STATE;
  }
  wheel->advancing = true;
  while (ticks > 0) {
    size_t count;
    if (wheel->pending == 0) {
      wheel->now += ticks;
      break;
    }
    count = tw_tick(wheel);
    if (out_fired != NULL) {
      if (count > (size_t)-1 - fired) {
        fired = (size_t)-1;
        st = DS_ERR_OVERFLOW;
      } else {
        fired += count;
      }
    }
    --ticks;
  }
  wheel->advancing = false;
  if (out_fired != NULL) {
    *out_fired = fired;
  }
  return st;
}

ds_status_t ds_timer_wheel_advance_to(ds_timer_wheel_t *wheel,
                                      unsigned long time, size_t *out_fired) {
  unsigned long ticks;
  if (wheel == NULL) {
    return DS_ERR_NULL;
  }
  if (wheel->advancing) {
    return DS_ERR_STATE;
  }
  ticks = time - wheel->now;
  if (ticks > ULONG_MAX / 2) {
    return DS_ERR_RANGE;
  }
  return ds_timer_wheel_advance(wheel, ticks, out_fired);
}

unsigned long ds_timer_wheel_now(const ds_timer_wheel_t *wheel) {
  return wheel == NULL ? 0 : wheel->now;
}

size_t ds_timer_wheel_pending(const ds_timer_wheel_t *wheel) {
  return wheel == NULL ? 0 : wheel->pending;
}
