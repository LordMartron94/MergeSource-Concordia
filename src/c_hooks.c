#include <nexus.h>

#include "../concordia.h"
#include "./c_internal.h"

const CHookPoint *c_hooks_point_find(const CHooks *hooks, const char *name) {
  uint32 i;

  for (i = 0U; i < hooks->point_count; i++) {
    if (nexus_strings_string_equals(hooks->points[i].name, name)) {
      return &hooks->points[i];
    }
  }

  return NULL;
}

void c_hooks_point_add(NexusDataArena *arena, CHooks *hooks, const CHookPoint *point) {
  hooks->points =
      (CHookPoint *)nexus_data_arena_array_append(arena, hooks->points, &hooks->point_count, &hooks->point_capacity, point, NEXUS_SIZEOF(*point));
}

void c_hooks_add(NexusDataArena *arena, CHooks *hooks, const CHook *hook) {
  hooks->items = (CHook *)nexus_data_arena_array_append(arena, hooks->items, &hooks->count, &hooks->capacity, hook, NEXUS_SIZEOF(*hook));
}

void c_hooks_link(const CHooks *hooks) {
  ConcordiaFunction *next;
  uint32             point;
  uint32             i;

  for (point = 0U; point < hooks->point_count; point++) {
    next = hooks->points[point].original;

    for (i = 0U; i < hooks->count; i++) {
      if (nexus_strings_string_equals(hooks->items[i].point, hooks->points[point].name)) {
        *hooks->items[i].out_next = next;
        next                      = hooks->items[i].hook;
      }
    }
  }
}

void c_hooks_forget(CHooks *hooks, uint32 entry) {
  for (;;) {
    if (hooks->count == 0U || hooks->items[hooks->count - 1U].entry < entry) {
      break;
    }

    hooks->count--;
  }

  for (;;) {
    if (hooks->point_count == 0U || hooks->points[hooks->point_count - 1U].entry < entry) {
      break;
    }

    hooks->point_count--;
  }
}

ConcordiaFunction *c_hooks_head_get(const CHooks *hooks, const char *name) {
  const CHookPoint *point = c_hooks_point_find(hooks, name);
  uint32            i;

  if (point == NULL) {
    return NULL;
  }

  for (i = hooks->count; i > 0U; i--) {
    if (nexus_strings_string_equals(hooks->items[i - 1U].point, name)) {
      return hooks->items[i - 1U].hook;
    }
  }

  return point->original;
}
