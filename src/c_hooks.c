#include <nexus.h>

#include "../concordia.h"
#include "./c_internal.h"

void c_hooks_initialize(NexusDataArena *arena, CHooks *hooks) {
  hooks->points = nexus_data_list_create_in_arena(arena, NEXUS_SIZEOF(CHookPoint), 0U);
  hooks->items  = nexus_data_list_create_in_arena(arena, NEXUS_SIZEOF(CHook), 0U);
}

const CHookPoint *c_hooks_point_find(const CHooks *hooks, const char *name) {
  uint_large i;

  for (i = 0U; i < nexus_data_list_length_get(hooks->points); i++) {
    const CHookPoint *point = (const CHookPoint *)nexus_data_list_at_const(hooks->points, i);

    if (nexus_strings_string_equals(point->name, name)) {
      return point;
    }
  }

  return NULL;
}

void c_hooks_point_add(CHooks *hooks, const CHookPoint *point) {
  (void)nexus_data_list_append(hooks->points, point);
}

void c_hooks_add(CHooks *hooks, const CHook *hook) {
  (void)nexus_data_list_append(hooks->items, hook);
}

void c_hooks_link(const CHooks *hooks) {
  ConcordiaFunction *next;
  uint_large         point;
  uint_large         i;

  for (point = 0U; point < nexus_data_list_length_get(hooks->points); point++) {
    const CHookPoint *declared = (const CHookPoint *)nexus_data_list_at_const(hooks->points, point);

    next = declared->original;

    for (i = 0U; i < nexus_data_list_length_get(hooks->items); i++) {
      const CHook *hook = (const CHook *)nexus_data_list_at_const(hooks->items, i);

      if (nexus_strings_string_equals(hook->point, declared->name)) {
        *hook->out_next = next;
        next            = hook->hook;
      }
    }
  }
}

void c_hooks_forget(CHooks *hooks, uint32 entry) {
  uint_large length;

  for (;;) {
    length = nexus_data_list_length_get(hooks->items);

    if (length == 0U || ((const CHook *)nexus_data_list_at_const(hooks->items, length - 1U))->entry < entry) {
      break;
    }

    (void)nexus_data_list_pop(hooks->items, NULL);
  }

  for (;;) {
    length = nexus_data_list_length_get(hooks->points);

    if (length == 0U || ((const CHookPoint *)nexus_data_list_at_const(hooks->points, length - 1U))->entry < entry) {
      break;
    }

    (void)nexus_data_list_pop(hooks->points, NULL);
  }
}

ConcordiaFunction *c_hooks_head_get(const CHooks *hooks, const char *name) {
  const CHookPoint *point = c_hooks_point_find(hooks, name);
  uint_large        i;

  if (point == NULL) {
    return NULL;
  }

  for (i = nexus_data_list_length_get(hooks->items); i > 0U; i--) {
    const CHook *hook = (const CHook *)nexus_data_list_at_const(hooks->items, i - 1U);

    if (nexus_strings_string_equals(hook->point, name)) {
      return hook->hook;
    }
  }

  return point->original;
}
