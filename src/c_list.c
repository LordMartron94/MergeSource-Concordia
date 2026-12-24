#include <nexus.h>

#include "../concordia.h"
#include "./c_internal.h"

#define C_LIST_CAPACITY_FIRST 8U

void c_list_append(NexusDataArena *arena, void **items, uint32 *count, uint32 *capacity, const void *element, uint_large element_size) {
  uint32 grown_capacity;
  byte  *grown;

  if (*count == *capacity) {
    /* The outgrown array stays in the arena, so what was handed out stays valid. */
    grown_capacity = *capacity == 0U ? C_LIST_CAPACITY_FIRST : *capacity * 2U;
    grown          = (byte *)nexus_data_arena_allocate(arena, (uint_large)grown_capacity * element_size);

    if (*count > 0U) {
      nexus_memory_bytes_copy(*items, grown, (uint_large)*count * element_size);
    }

    *items    = grown;
    *capacity = grown_capacity;
  }

  nexus_memory_bytes_copy(element, (byte *)*items + (uint_large)*count * element_size, element_size);
  (*count)++;
}
